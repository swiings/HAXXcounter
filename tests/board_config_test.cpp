#include "board.h"

#include <cstdio>

static_assert(board::I2C_SDA == 15 && board::I2C_SCL == 14);
static_assert(board::I2C_FREQUENCY == 400000);
static_assert(board::LCD_CS == 12 && board::LCD_SCLK == 38);
static_assert(board::LCD_SDIO0 == 4 && board::LCD_SDIO1 == 5);
static_assert(board::LCD_SDIO2 == 6 && board::LCD_SDIO3 == 7);
static_assert(board::LCD_RESET == 1);
static_assert(board::LCD_WIDTH == 466 && board::LCD_HEIGHT == 466);
static_assert(board::LCD_WIDTH % 2 == 0 && board::LCD_HEIGHT % 2 == 0);
static_assert(board::LCD_X_OFFSET == 6);
static_assert(board::LCD_X_OFFSET + board::LCD_WIDTH <= 480);
static_assert(board::LCD_FREQUENCY == 40000000);
static_assert(board::TOUCH_RESET == 2 && board::TOUCH_INTERRUPT == 11);
static_assert(board::TOUCH_ADDRESS == 0x5A);
static_assert(board::I2C_SDA != board::TOUCH_RESET);
static_assert(board::I2C_SCL != board::TOUCH_RESET);
static_assert(board::LCD_SCLK != board::TOUCH_INTERRUPT);
static_assert(board::I2S_MCLK == 16 && board::I2S_BCLK == 9);
static_assert(board::I2S_WS == 45 && board::I2S_DOUT == 8);
static_assert(board::PA_ENABLE == 46 && board::BOOT_BUTTON == 0);

int main() {
    std::puts("board_config_test: ok");
}
