#pragma once

#include <LovyanGFX.hpp>
#include "board.h"

class WaveshareCO5300 : public lgfx::Panel_CO5300 {
public:
    const uint8_t *getInitCommands(uint8_t listno) const override {
        // The stock CO5300 profile is for a different panel geometry.
        static constexpr uint8_t commands[] = {
            0xFE, 1, 0x20,
            0x19, 1, 0x10,
            0x1C, 1, 0xA0,
            0xFE, 1, 0x00,
            0xC4, 1, 0x80,
            0x3A, 1, 0x55,
            0x35, 1, 0x00,
            0x53, 1, 0x20,
            0x51, 1, 0xFF,
            0x63, 1, 0xFF,
            0x2A, 4, 0x00, 0x06, 0x01, 0xD7,
            0x2B, 4, 0x00, 0x00, 0x01, 0xD1,
            0xFF, 0xFF
        };
        return listno == 0 ? commands : nullptr;
    }

    bool init(bool use_reset) override {
        if (use_reset) {
            // Use Waveshare's Arduino reset timing instead of LGFX's 8/64 ms.
            init_cs();
            init_rst();
            delay(10);
            rst_control(false);
            delay(200);
            rst_control(true);
            delay(200);
        }
        // The reset above must not be replaced by LGFX's shorter pulse.
        if (!lgfx::Panel_CO5300::init(false))
            return false;

        // Match the BSP's 600 ms settling delays (LGFX's encoded delay max is 500 ms).
        delay(600);
        static constexpr uint8_t sleep_out[] = {0x11, 0, 0xFF, 0xFF};
        command_list(sleep_out);
        delay(600);
        static constexpr uint8_t display_on[] = {0x29, 0, 0xFF, 0xFF};
        command_list(display_on);
        return true;
    }
};

class LGFX : public lgfx::LGFX_Device {
    lgfx::Bus_SPI bus_;
    WaveshareCO5300 panel_;

public:
    LGFX() {
        auto bus = bus_.config();
        bus.spi_host = SPI2_HOST;
        bus.spi_mode = 0;
        bus.freq_write = board::LCD_FREQUENCY;
        bus.freq_read = 16000000;
        bus.spi_3wire = false;
        bus.use_lock = true;
        bus.dma_channel = SPI_DMA_CH_AUTO;
        bus.pin_sclk = board::LCD_SCLK;
        bus.pin_mosi = -1;
        bus.pin_miso = -1;
        bus.pin_dc = -1;
        bus.pin_io0 = board::LCD_SDIO0;
        bus.pin_io1 = board::LCD_SDIO1;
        bus.pin_io2 = board::LCD_SDIO2;
        bus.pin_io3 = board::LCD_SDIO3;
        bus_.config(bus);
        panel_.setBus(&bus_);

        auto panel = panel_.config();
        panel.pin_cs = board::LCD_CS;
        panel.pin_rst = board::LCD_RESET;
        panel.pin_busy = -1;
        panel.memory_width = 480;
        panel.memory_height = 480;
        panel.panel_width = board::LCD_WIDTH;
        panel.panel_height = board::LCD_HEIGHT;
        panel.offset_x = board::LCD_X_OFFSET;
        panel.offset_y = 0;
        panel.offset_rotation = 0;
        panel.readable = false;
        panel.invert = false;
        panel.rgb_order = false;
        panel.bus_shared = false;
        panel_.config(panel);
        setPanel(&panel_);
    }
};
