#pragma once
#include <Arduino.h>
#include "board.h"

/* Physical panel dimensions for Waveshare ESP32-S3-Touch-AMOLED-1.75C */
constexpr int16_t DISPLAY_WIDTH  = board::LCD_WIDTH;
constexpr int16_t DISPLAY_HEIGHT = board::LCD_HEIGHT;

/** Swipe direction reported by the touch controller. */
enum TouchGesture {
    GESTURE_NONE,
    GESTURE_SWIPE_UP,
    GESTURE_SWIPE_DOWN
};

/**
 * Initialise the CO5300 AMOLED over QSPI with LGFX, then configure LVGL
 * with PSRAM-backed draw buffers and register the display + touch drivers.
 * Requires powered hardware and an initialised I2C bus.
 * Returns false on failure; must succeed before any lv_* UI calls.
 */
bool display_init();

/** Returns and clears the most recent swipe gesture. */
TouchGesture display_pop_gesture();

/** True while a finger has been held stationary for > 500 ms.
 *  Clears automatically on lift. */
bool display_long_press_active();

/** Enable or disable all touchscreen input. */
void display_set_touch_enabled(bool enabled);

/** Advance to the next preset brightness level (cycles dim → bright → dim). */
void display_step_brightness();
