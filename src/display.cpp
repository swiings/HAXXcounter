#include "display.h"
#include "lgfx_board.h"
#include <TouchDrvCSTXXX.hpp>
#include <esp_heap_caps.h>
#include <lvgl.h>

#define SWIPE_MIN_DIST    60   /* px — minimum travel to count as a swipe */

/* -------------------------------------------------------------------------
   Statics
   ------------------------------------------------------------------------- */
static LGFX g_gfx;
static TouchDrvCST92xx g_touch;
static volatile bool g_touch_irq = false;
static bool g_touch_pressed = false;
static int16_t g_touch_x = 0;
static int16_t g_touch_y = 0;

static lv_color_t        *g_buf0 = nullptr;
static lv_color_t        *g_buf1 = nullptr;
static lv_disp_draw_buf_t g_draw_buf;
static lv_disp_drv_t      g_disp_drv;
static lv_indev_drv_t     g_indev_drv;

/* Touch gesture state */
static volatile TouchGesture g_pending_gesture = GESTURE_NONE;
static int16_t  g_touch_start_y  = -1;
static int16_t  g_touch_start_x  = -1;
static int16_t  g_touch_last_y   = -1;
static bool     g_was_touched    = false;
static bool     g_touch_enabled  = true;

/* Long-press detection */
#define HOLD_THRESHOLD_MS  500
#define HOLD_DEADZONE_PX    12
static uint32_t g_hold_start_ms = 0;
static bool     g_in_long_press = false;

/* Brightness levels — cycles dim→bright, wraps */
static const uint8_t k_brightness[]  = {0, 40, 80, 120, 160, 200, 255};
static const int     k_num_levels    = 7;
static int           g_bright_idx    = 3;    /* start at 120 */
static int           g_bright_dir    = -1;   /* -1 = dimming, +1 = brightening */

/* -------------------------------------------------------------------------
   CST9217 interrupt
   ------------------------------------------------------------------------- */
static void ARDUINO_ISR_ATTR touch_interrupt() {
    g_touch_irq = true;
}

/* -------------------------------------------------------------------------
   LVGL display flush
   ------------------------------------------------------------------------- */
/* The CO5300 requires flush windows to start on an even pixel and
 * span an even width/height.  LVGL may hand us odd-aligned partial areas, which
 * the controller mis-tracks, producing diagonal shearing.
 * Snap x1/y1 down to even and x2/y2 up to odd (matches Waveshare's BSP). */
static void disp_rounder_cb(lv_disp_drv_t * /*drv*/, lv_area_t *area) {
    area->x1 &= ~1;
    area->y1 &= ~1;
    area->x2 |=  1;
    area->y2 |=  1;
}

static void disp_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area,
                          lv_color_t *color_p) {
    g_gfx.startWrite();
    // LGFX's swap flag expects native-endian input; LVGL's flag means already swapped.
    g_gfx.setSwapBytes(LV_COLOR_16_SWAP == 0);
    // Synchronous writes let LGFX stage PSRAM pixels without retaining LVGL's buffer.
    g_gfx.pushImage(area->x1, area->y1,
                    area->x2 - area->x1 + 1, area->y2 - area->y1 + 1,
                    reinterpret_cast<const uint16_t *>(color_p));
    g_gfx.waitDMA();
    g_gfx.endWrite();
#if HAXXCOUNTER_DISPLAY_SELF_TEST
    static bool first_flush = true;
    if (first_flush) {
        first_flush = false;
        Serial.printf("%06lu %-11s D7  first LVGL flush submitted: (%d,%d)-(%d,%d)\n",
                      millis() / 10, "[display]",
                      area->x1, area->y1, area->x2, area->y2);
    }
#endif
    lv_disp_flush_ready(drv);
}

/* -------------------------------------------------------------------------
   CST9217 touch read callback (called by LVGL every LV_INDEV_DEF_READ_PERIOD)
   ------------------------------------------------------------------------- */
static void touch_read_cb(lv_indev_drv_t * /*drv*/, lv_indev_data_t *data) {
    if (g_touch_irq) {
        g_touch_irq = false;
        int16_t x[5] = {};
        int16_t y[5] = {};
        g_touch_pressed = g_touch.getPoint(x, y, g_touch.getSupportTouchPoint()) != 0;
        if (g_touch_pressed) {
            g_touch_x = constrain(x[0], 0, DISPLAY_WIDTH - 1);
            g_touch_y = constrain(y[0], 0, DISPLAY_HEIGHT - 1);
        }
    }

    if (!g_touch_enabled) {
        g_pending_gesture = GESTURE_NONE;
        g_was_touched = false;
        g_in_long_press = false;
        g_hold_start_ms = 0;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    if (!g_touch_pressed) {
        /* Lift — check for software swipe only when not a long-press */
        if (g_was_touched && !g_in_long_press
            && g_pending_gesture == GESTURE_NONE && g_touch_start_y >= 0) {
            int16_t dy = g_touch_last_y - g_touch_start_y;
            if      (dy < -SWIPE_MIN_DIST) g_pending_gesture = GESTURE_SWIPE_UP;
            else if (dy >  SWIPE_MIN_DIST) g_pending_gesture = GESTURE_SWIPE_DOWN;
        }
        g_was_touched   = false;
        g_in_long_press = false;
        g_hold_start_ms = 0;
        g_touch_start_y = -1;
        g_touch_start_x = -1;
        data->state     = LV_INDEV_STATE_RELEASED;
        return;
    }

    int16_t x = g_touch_x;
    int16_t y = g_touch_y;

    if (!g_was_touched) {
        g_touch_start_y = y;
        g_touch_start_x = x;
        g_hold_start_ms = millis();
        g_in_long_press = false;
        g_was_touched   = true;
    } else if (!g_in_long_press) {
        /* Invalidate long-press if finger drifted outside deadzone */
        if (abs(x - g_touch_start_x) > HOLD_DEADZONE_PX ||
            abs(y - g_touch_start_y) > HOLD_DEADZONE_PX) {
            g_hold_start_ms = 0;
        } else if (g_hold_start_ms &&
                   (millis() - g_hold_start_ms) >= HOLD_THRESHOLD_MS) {
            g_in_long_press = true;
        }
    }

    g_touch_last_y  = y;
    data->point.x   = x;
    data->point.y   = y;
    data->state     = LV_INDEV_STATE_PRESSED;
}

/* -------------------------------------------------------------------------
   Public API
   ------------------------------------------------------------------------- */
bool display_init() {
    if (!psramFound()) {
        Serial.printf("%06lu %-11s D3  PSRAM unavailable\n", millis() / 10, "[display]");
        return false;
    }
    Serial.printf("%06lu %-11s D8  CO5300 vendor reset timing, init brightness=255\n",
                  millis() / 10, "[display]");
    if (!g_gfx.init()) {
        Serial.printf("%06lu %-11s D2  panel init() failed\n", millis() / 10, "[display]");
        return false;
    }
    g_gfx.setColorDepth(16);
    g_gfx.setRotation(0);
#if HAXXCOUNTER_DISPLAY_SELF_TEST
    const lgfx::rgb888_t colors[] = {
        lgfx::rgb888_t(255, 0, 0),
        lgfx::rgb888_t(0, 255, 0),
        lgfx::rgb888_t(0, 0, 255)
    };
    const char *names[] = {"red", "green", "blue"};
    g_gfx.setBrightness(255);
    for (size_t i = 0; i < 3; ++i) {
        Serial.printf("%06lu %-11s D6  panel-only test: %s, brightness=255\n",
                      millis() / 10, "[display]", names[i]);
        g_gfx.fillScreen(colors[i]);
        g_gfx.waitDMA();
        delay(1000);
    }
    g_gfx.setBrightness(k_brightness[g_bright_idx]);
#endif
    g_gfx.fillScreen(0x0000);

    g_touch.setPins(board::TOUCH_RESET, board::TOUCH_INTERRUPT);
    if (!g_touch.begin(Wire, board::TOUCH_ADDRESS, -1, -1)) {
        Serial.printf("%06lu %-11s D1  CST9217 init failed at 0x%02X\n",
                      millis() / 10, "[display]", board::TOUCH_ADDRESS);
        return false;
    }
    g_touch.setMaxCoordinates(DISPLAY_WIDTH, DISPLAY_HEIGHT);
    g_touch.setMirrorXY(true, true);
    attachInterrupt(digitalPinToInterrupt(board::TOUCH_INTERRUPT), touch_interrupt, FALLING);

    /* LVGL */
    lv_init();
    const size_t buf_px    = (size_t)DISPLAY_WIDTH * 48;
    const size_t buf_bytes = buf_px * sizeof(lv_color_t);
    g_buf0 = static_cast<lv_color_t *>(heap_caps_malloc(buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    g_buf1 = static_cast<lv_color_t *>(heap_caps_malloc(buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!g_buf0 || !g_buf1) {
        Serial.printf("%06lu %-11s D3  PSRAM display buffer allocation failed\n", millis() / 10, "[display]");
        if (g_buf0) heap_caps_free(g_buf0);
        if (g_buf1) heap_caps_free(g_buf1);
        g_buf0 = nullptr;
        g_buf1 = nullptr;
        return false;
    }
    lv_disp_draw_buf_init(&g_draw_buf, g_buf0, g_buf1, buf_px);

    lv_disp_drv_init(&g_disp_drv);
    g_disp_drv.hor_res  = DISPLAY_WIDTH;
    g_disp_drv.ver_res  = DISPLAY_HEIGHT;
    g_disp_drv.flush_cb   = disp_flush_cb;
    g_disp_drv.rounder_cb = disp_rounder_cb;
    g_disp_drv.draw_buf   = &g_draw_buf;
    if (!lv_disp_drv_register(&g_disp_drv)) {
        Serial.printf("%06lu %-11s D2  LVGL display registration failed\n", millis() / 10, "[display]");
        return false;
    }

    lv_indev_drv_init(&g_indev_drv);
    g_indev_drv.type    = LV_INDEV_TYPE_POINTER;
    g_indev_drv.read_cb = touch_read_cb;
    if (!lv_indev_drv_register(&g_indev_drv)) {
        Serial.printf("%06lu %-11s D1  LVGL touch registration failed\n", millis() / 10, "[display]");
        return false;
    }

    g_gfx.setBrightness(k_brightness[g_bright_idx]);
    Serial.printf("%06lu %-11s D4  %dx%d AMOLED ready, LVGL %d.%d.%d\n",
                millis() / 10, "[display]",
                  DISPLAY_WIDTH, DISPLAY_HEIGHT,
                  LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH);
    return true;
}

TouchGesture display_pop_gesture() {
    TouchGesture g    = g_pending_gesture;
    g_pending_gesture = GESTURE_NONE;
    return g;
}

bool display_long_press_active() {
    return g_in_long_press;
}

void display_set_touch_enabled(bool enabled) {
    g_touch_enabled = enabled;
    g_pending_gesture = GESTURE_NONE;
    g_in_long_press = false;
    g_hold_start_ms = 0;
}

void display_step_brightness() {
    g_bright_idx += g_bright_dir;
    if (g_bright_idx >= k_num_levels - 1) { g_bright_idx = k_num_levels - 1; g_bright_dir = -1; }
    else if (g_bright_idx <= 0)           { g_bright_idx = 0;                g_bright_dir = +1; }
    uint8_t level = k_brightness[g_bright_idx];
    g_gfx.setBrightness(level);
    Serial.printf("%06lu %-11s D5  brightness → %u\n", millis() / 10, "[display]", level);
}
