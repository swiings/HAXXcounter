#pragma once
#include <Arduino.h>

void ui_init();
void ui_set_count(uint32_t count);
void ui_set_footer(const char *text);

/** Brief centred overlay: threshold on a far↔close bar, auto-hides 2 s. */
void ui_show_rssi_overlay(int dbm);

/** Move the left-edge threshold gauge LED (top = far / low dBm). */
void ui_update_rssi_indicator(int dbm);

/** Called with the new threshold when the user releases a drag of the
 *  threshold LED (tap-and-hold, then slide along the arc). */
void ui_on_threshold_set(void (*cb)(int dbm));

/** True from the moment a finger lands on the threshold LED until it lifts —
 *  used to keep the brightness long-press from firing at the same time. */
bool ui_threshold_touch_active();

/** Move the right-edge battery gauge LED (0–100 %).
 *  Pass charging=true to show the ⚡ bolt. */
void ui_update_battery_indicator(int pct, bool charging = false);

/** Start a 3-second screen flash (orange overlay, 200 ms period). */
void ui_trigger_flash();

/** Manage the ongoing flash animation.  Call once per loop. */
void ui_flash_tick();

/** Brief centred overlay showing the current alert mode.  Auto-hides 2 s. */
void ui_show_alert_overlay(const char *text, uint32_t duration_ms = 2000);
