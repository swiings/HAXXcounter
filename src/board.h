#pragma once

#include <stdint.h>

namespace board {
constexpr int I2C_SDA = 15;
constexpr int I2C_SCL = 14;
constexpr uint32_t I2C_FREQUENCY = 400000;

constexpr int LCD_CS = 12;
constexpr int LCD_SCLK = 38;
constexpr int LCD_SDIO0 = 4;
constexpr int LCD_SDIO1 = 5;
constexpr int LCD_SDIO2 = 6;
constexpr int LCD_SDIO3 = 7;
constexpr int LCD_RESET = 1;
constexpr int16_t LCD_WIDTH = 466;
constexpr int16_t LCD_HEIGHT = 466;
constexpr int16_t LCD_X_OFFSET = 6;
constexpr uint32_t LCD_FREQUENCY = 40000000;

constexpr int TOUCH_RESET = 2;
constexpr int TOUCH_INTERRUPT = 11;
constexpr uint8_t TOUCH_ADDRESS = 0x5A;

constexpr int I2S_MCLK = 16;
constexpr int I2S_BCLK = 9;
constexpr int I2S_WS = 45;
constexpr int I2S_DOUT = 8;
constexpr int PA_ENABLE = 46;
constexpr int BOOT_BUTTON = 0;
}
