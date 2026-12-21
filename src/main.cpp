#include <Arduino.h>
#include <Wire.h>
#include <lvgl.h>
#include <XPowersLib.h>
#include <esp_log.h>
#include <sdkconfig.h>

#if !CONFIG_ESPTOOLPY_FLASHMODE_DIO || !CONFIG_ESPTOOLPY_FLASHFREQ_40M || !CONFIG_ESPTOOLPY_FLASHSIZE_32MB
#error "The 1.75C requires a source-built SDK with 32 MB DIO flash at 40 MHz"
#endif
#if !CONFIG_SPIRAM || !CONFIG_SPIRAM_MODE_OCT
#error "The 1.75C requires Octal PSRAM"
#endif

#include "display.h"
#include "ui.h"
#include "counter.h"
#include "audio.h"
#include "alert.h"
#include "board.h"

/* =========================================================================
   AXP2101 battery (PMIC on same I2C bus, address 0x34)
   ========================================================================= */
static XPowersAXP2101 PMU;
static bool g_pmu_ok = false;

static int g_bat_pct = -1; /* cached — refreshed every 30 s to avoid I2C contention */
static bool g_bat_charging = false;

static int loop_delay = 500;     /* main loop delay in milliseconds */
static int status_delay = 15000; /* status log interval in milliseconds (15 seconds) */

static bool board_power_init()
{
    if (!Wire.begin(board::I2C_SDA, board::I2C_SCL, board::I2C_FREQUENCY))
        return false;
    g_pmu_ok = PMU.begin(Wire, AXP2101_SLAVE_ADDRESS, -1, -1);
    if (!g_pmu_ok)
        return false;

    // The 1.75C schematic powers the AMOLED and touch from DC1's VCC3V3 rail.
    if (!PMU.setDC1Voltage(3300) || !PMU.enableDC1())
        return false;
    delay(20);
    return PMU.isEnableDC1() && PMU.getDC1Voltage() == 3300;
}

static void boot_halt(const char *reason)
{
    Serial.printf("%06lu %-11s S0  BOOT HALTED: %s\n", millis() / 10, "[status]", reason);
    Serial.flush();
    while (true)
        delay(1000);
}

static void battery_refresh()
{
    if (!g_pmu_ok)
        return;
    g_bat_pct = PMU.getBatteryPercent();
    g_bat_charging = PMU.isCharging();
}

static int battery_percent() { return g_bat_pct; }
static bool battery_charging() { return g_bat_charging; }

/* =========================================================================
   Boot button — GPIO0, active-low
   ========================================================================= */
#define PIN_BOOT_BTN board::BOOT_BUTTON
#define BOOT_LONG_PRESS_MS 2000

static int g_btn_last = HIGH;
static uint32_t g_btn_time_ms = 0;
static bool g_screen_locked = false;

static void button_poll()
{
    int btn = digitalRead(PIN_BOOT_BTN);
    if (btn == LOW && g_btn_last == HIGH)
    {
        g_btn_time_ms = millis();
    }
    else if (btn == HIGH && g_btn_last == LOW)
    {
        if ((millis() - g_btn_time_ms) >= BOOT_LONG_PRESS_MS)
        {
            g_screen_locked = !g_screen_locked;
            display_set_touch_enabled(!g_screen_locked);
            ui_show_alert_overlay(g_screen_locked ? "SCREEN LOCKED" : "SCREEN UNLOCKED");
            Serial.printf("%06lu %-11s B3  screen touch %s\n", millis() / 10,
                          "[button]", g_screen_locked ? "locked" : "unlocked");
        }
        else
        {
            CURRENT_SCAN_MODE = static_cast<ScanMode>(
                (static_cast<uint8_t>(CURRENT_SCAN_MODE) + 1) % static_cast<uint8_t>(ScanMode::BUCKET_COUNT));
            ui_set_footer(counter_mode_label());
            Serial.printf("%06lu %-11s B2  scan mode set to %s\n", millis() / 10,
                          "[button]", counter_mode_label());
        }
    }
    g_btn_last = btn;
}

/* =========================================================================
   PWR button — AXP2101 PKEY (not a GPIO; read via PMU IRQ registers)
   Short press → cycle alert mode (OFF → VISUAL → SOUND LOW → SOUND HIGH → OFF)
   Press-and-hold (2 s) → dump MAC table to serial log
   Really long press (10 s) → native power off
   ========================================================================= */
static void pwr_button_poll()
{
    if (!g_pmu_ok)
        return;

    PMU.getIrqStatus();
    const bool short_irq = PMU.isPekeyShortPressIrq();
    const bool long_irq = PMU.isPekeyLongPressIrq();
    PMU.clearIrqStatus();

    if (long_irq)
    {
        char text[24];
        snprintf(text, sizeof(text), "DUMP %06lu", (unsigned long)counter_dump_table());
        ui_show_alert_overlay(text, 4000);
    }
    else if (short_irq)
    {
        alert_cycle_mode();
        ui_show_alert_overlay(alert_mode_label());
    }
}

/* Swipe-to-set threshold — disabled in favour of dragging the gauge LED.
 * Set to 1 to bring it back (directions: up = farther, down = closer). */
#define ENABLE_SWIPE_THRESHOLD 0

/* =========================================================================
   Touch gesture — swipe up = loosen (farther), swipe down = tighten (closer)
   ========================================================================= */
#if ENABLE_SWIPE_THRESHOLD
static void gesture_poll()
{
    TouchGesture g = display_pop_gesture();
    if (g == GESTURE_NONE)
        return;

    int cur = counter_get_rssi();
    int next = (g == GESTURE_SWIPE_UP)
                   ? max(RSSI_MIN, cur - RSSI_STEP)  /* looser  → farther */
                   : min(RSSI_MAX, cur + RSSI_STEP); /* tighter → closer  */

    if (next != cur)
    {
        counter_set_rssi(next);
        ui_show_rssi_overlay(next);
        ui_update_rssi_indicator(next);
        ui_set_footer(counter_mode_label()); /* footer text embeds the dBm threshold */
    }
}
#endif

/* Threshold LED released after a drag — commit the new value */
static void on_threshold_set(int dbm)
{
    if (dbm != counter_get_rssi())
    {
        counter_set_rssi(dbm);
        ui_set_footer(counter_mode_label()); /* footer text embeds the dBm threshold */
    }
    ui_update_rssi_indicator(counter_get_rssi());
    ui_show_rssi_overlay(counter_get_rssi());
}

/* =========================================================================
   Arduino entry points
   ========================================================================= */
void setup()
{
    const bool power_ready = board_power_init();
    Serial.begin(115200);
    delay(200);
    esp_log_level_set("i2c.master", ESP_LOG_NONE);
    esp_log_level_set("esp32-hal-i2c-ng.c", ESP_LOG_NONE);
    esp_log_level_set("Wire.cpp", ESP_LOG_NONE);
    Serial.printf("\n%06lu %-11s S1  HAXXcounter %s booting\n", millis() / 10, "[status]", HAXXCOUNTER_VERSION);

    if (!power_ready)
        boot_halt("AXP2101/I2C or VCC3V3 power rail initialization failed");
    Serial.printf("%06lu %-11s P1  AXP2101 ready, DC1=3300 mV, I2C SDA=%d SCL=%d\n",
                  millis() / 10, "[battery]", board::I2C_SDA, board::I2C_SCL);
    Serial.printf("%06lu %-11s S1  flash=%u bytes PSRAM=%u bytes\n",
                  millis() / 10, "[status]", ESP.getFlashChipSize(), ESP.getPsramSize());
    if (ESP.getFlashChipSize() != 32u * 1024u * 1024u)
        boot_halt("Expected 32 MB flash");
    if (!psramFound() || ESP.getPsramSize() != 8u * 1024u * 1024u)
        boot_halt("Expected 8 MB Octal PSRAM");

    pinMode(PIN_BOOT_BTN, INPUT_PULLUP);
    if (!display_init())
        boot_halt("Display/touch initialization failed");
    ui_init();
    counter_init();

    audio_init();
    alert_init();

    /* Enable AXP2101 PKEY IRQs: short press cycles alert mode, 2 s hold dumps
     * the MAC table. Push power-off threshold to 10 s so accidental holds
     * don't shut down. */
    if (g_pmu_ok)
    {
        PMU.setPowerKeyPressOnTime(XPOWERS_POWERON_2S);
        PMU.setPowerKeyPressOffTime(XPOWERS_POWEROFF_10S);
        PMU.enableIRQ(XPOWERS_AXP2101_PKEY_SHORT_IRQ | XPOWERS_AXP2101_PKEY_LONG_IRQ);
    }

    battery_refresh();
    ui_set_footer(counter_mode_label());
    ui_update_rssi_indicator(counter_get_rssi());
    ui_on_threshold_set(on_threshold_set);
    ui_update_battery_indicator(battery_percent(), battery_charging());

    Serial.printf("%06lu %-11s S2  HAXXcounter %s ready  RSSI: %d dBm  battery: %d%%\n",
                  millis() / 10, "[status]", HAXXCOUNTER_VERSION, counter_get_rssi(), battery_percent());
}

static uint32_t g_last_battery_ms = 0;
static uint32_t g_last_status_ms = 0;
static uint32_t g_brightness_ms = 0;
static bool g_was_long_press = false;

void loop()
{
    lv_timer_handler();
    counter_tick();
    button_poll();
    pwr_button_poll();
#if ENABLE_SWIPE_THRESHOLD
    gesture_poll();
#endif
    const uint32_t cur_count = counter_get(static_cast<uint8_t>(CURRENT_SCAN_MODE));
    ui_set_count(cur_count);
    alert_tick(cur_count);
    ui_flash_tick();

    uint32_t now = millis();

    /* Brightness — step every 400 ms while finger held stationary
     * (not while the hold is on the threshold LED) */
    bool lp = display_long_press_active() && !ui_threshold_touch_active();
    if (lp)
    {
        if (!g_was_long_press || (now - g_brightness_ms) >= 300)
        {
            g_brightness_ms = now;
            display_step_brightness();
        }
    }
    g_was_long_press = lp;

    /* Serial status line every 15 s */
    if (now - g_last_status_ms >= status_delay)
    {
        g_last_status_ms = now;
        CounterStats cs = counter_pop_stats();
        const PersonEstimate pe = counter_get_people();
        Serial.printf(
            "%06lu %-11s S3  count=%u +wifi=%u/%u +ble=%u/%u phones=%u people~%u/%u evicted=%u ignored=%u"
            " mode=%s ch=%u bat=%d%% %s\n",
            now / 10, "[status]", counter_get(static_cast<uint8_t>(CURRENT_SCAN_MODE)),
            cs.new_wifi, cs.live_wifi, cs.new_ble, cs.live_ble, cs.live_phones,
            pe.people, pe.devices, cs.evicted,
            cs.filtered_wifi + cs.filtered_ble,
            counter_mode_label(), cs.channel, battery_percent(),
            alert_mode_label());
    }

    /* Refresh battery every 30 s — single I2C read, cached for status line */
    if (now - g_last_battery_ms >= 30'000)
    {
        g_last_battery_ms = now;
        battery_refresh();
        ui_update_battery_indicator(battery_percent(), battery_charging());
    }

    /* Keep LVGL — and with it the touch read — serviced while idling, so
     * touches and drags get sampled every ~30 ms instead of once per loop_delay. */
    const uint32_t idle_until = millis() + loop_delay;
    while ((int32_t)(idle_until - millis()) > 0)
    {
        lv_timer_handler();
#if ENABLE_SWIPE_THRESHOLD
        gesture_poll();
#endif
        delay(10);
    }
}
