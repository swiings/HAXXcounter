# HAXXcounter

<img width="768" height="1024" alt="437A1B17-C389-4947-9CC7-85FDB370E0C0_1_105_c" src="https://github.com/user-attachments/assets/1f36220a-08e6-448f-bf8a-0c639025c490" />


HAXXcounter is a handheld nearby-device counter targeting the Waveshare ESP32-S3-Touch-AMOLED-1.75C. It passively observes Bluetooth Low Energy (BLE) advertisements and Wi-Fi management traffic, shows a deduplicated count on the AMOLED display, and can alert when the count changes.

This is an experimental proximity signal counter. It also includes an experimental **people estimate** that groups devices which appear to travel together, but it is not a reliable people-counting system. A device may represent one person, several devices may belong to one person, and some nearby devices will not advertise or probe while they are idle.

## Features

- Counts nearby Wi-Fi and BLE devices in a rolling 60-second window.
- Deduplicates repeated sightings and mitigates BLE private-address rotation using manufacturer data where available.
- Classifies BLE devices (phone, watch, earbuds, tracker, laptop, and others) from Apple, Samsung, Google/Fast Pair, Microsoft, Garmin, and Tile advertisement data.
- Supports **All devices**, **Personal devices**, **Phones**, and **Estimated people** modes.
- Estimates people by grouping BLE devices whose signal strength rises and falls together over time.
- Lets you adjust the RSSI threshold from -100 dBm (farther signals) to -50 dBm (closer signals).
- Uses Wi-Fi channel hopping plus periodic active scans to find nearby access points.
- Includes visual and audible count-change alerts.
- Displays battery state, current mode, and range threshold on the built-in AMOLED screen.
- Provides serial diagnostics at 115200 baud, including timestamped device-table dumps for field notes.

## Hardware

The firmware is configured for:

- Waveshare ESP32-S3-Touch-AMOLED-1.75C
- ESP32-S3R8 at 240 MHz
- 32 MB DIO flash at 40 MHz and 8 MB Octal PSRAM (`dio_opi`)
- CO5300 466 x 466 round AMOLED display over 4-bit QSPI using LovyanGFX
- CST9217 touch controller at I2C address `0x5A`
- AXP2101 power-management IC
- ES8311 audio codec

The default PlatformIO board definition is `esp32-s3-devkitc-1`, with the board-specific memory settings supplied in [platformio.ini](platformio.ini).

The pin map in [src/board.h](src/board.h) follows the Waveshare 1.75C schematic and ESP-IDF BSP:

| Interface | GPIOs |
| --- | --- |
| Shared I2C (AXP2101, touch, audio) | SDA 15, SCL 14 |
| Display QSPI | CLK 38, CS 12, IO0/1/2/3 4/5/6/7 |
| Display reset | 1 |
| Touch reset / interrupt | 2 / 11 |
| Audio | MCLK 16, BCLK 9, WS 45, DOUT 8, amplifier enable 46 |

GPIO2 is touch reset, not I2C SCL. `opi_opi` selects Octal flash as well as
Octal PSRAM and is not the DIO-flash configuration used here. The project-owned [partitions_32MB.csv](partitions_32MB.csv) retains two OTA application slots.

Boot initializes I2C and the AXP2101 first, before serial startup or any display
access. The schematic connects display and touch power to DC1's 3.3 V rail;
firmware explicitly enables and verifies that rail without changing unrelated
PMIC outputs. Boot then checks for 32 MB flash and 8 MB PSRAM. Both LVGL display
buffers are allocated exclusively with `MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT`;
LGFX flushes synchronously before releasing a buffer back to LVGL.

The CO5300 profile uses the reset timing from Waveshare's
[Arduino driver](https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-1.75C/blob/main/examples/arduino/libraries/GFX_Library_for_Arduino/src/display/Arduino_CO5300.cpp):
10 ms high, 200 ms low, and 200 ms recovery. Its initialization brightness is
255, matching the [1.75C BSP](https://github.com/waveshareteam/Waveshare-ESP32-components/blob/010c5fb39ea7f0e996efd1f8e162cc70e569e57f/bsp/esp32_s3_touch_amoled_1_75c/esp32_s3_touch_amoled_1_75c.c).
After configuration, it waits 600 ms, sends sleep-out (`0x11`), waits another
600 ms, and sends display-on (`0x29`). Normal UI brightness is then set to
120/255. `D8` identifies this startup profile; it does not confirm panel response.

Power, memory, panel, touch, allocation, or LVGL registration failures halt boot
with a serial diagnostic rather than continuing into UI initialization.
The original UI layouts, fonts, counter, and alert logic are unchanged.
The round screen may clip existing UI elements; adapting the layout is deferred.

## How It Works

HAXXcounter maintains an in-memory table of recently observed device identities. An identity remains live for 60 seconds after its last sighting. Wi-Fi observations use a MAC address; BLE observations use manufacturer data when available to reduce duplicate counts from devices that rotate their random MAC address. The BLE scanner reports every advertisement (not just the first per scan), so each device's RSSI is sampled continuously.

The count shown depends on the selected mode:

- **All devices**: every unique device identity in the active window.
- **Personal devices**: identities classified as likely personal devices (phone, watch, earbuds, tracker, laptop, or generic personal).
- **Phones**: identities classified as phones.
- **Est. people**: the experimental people estimate described below.

Signals below the selected RSSI threshold are ignored. RSSI is an approximate radio-strength measurement: walls, orientation, and radio activity can significantly affect it.

### Apple device classification

Apple devices each send more than one kind of advertisement, often from different random addresses:

- **Nearby Info** (`0x10`): its payload length was observed to separate device types — 5 bytes Apple Watch, 6 bytes MacBook, 7 bytes iPhone. This is based on a small set of devices and may vary by OS version; other lengths are classed as generic personal.
- **Find My** (`0x12`): classed as a tracker. iPhones, Watches, and Macs send a short 2-byte Find My advertisement alongside Nearby Info, so one Apple device usually appears as two table entries. A 25-byte Find My payload indicates a device separated from its owner.

### People estimate

The estimate follows [Docs/person-counting-design.md](Docs/person-counting-design.md). Weights and thresholds are initial values and have not been calibrated against labeled data.

1. **Sampling:** each personal BLE device's RSSI is averaged into 5-second windows, keeping 2 minutes of history.
2. **Pair scoring:** device pairs with at least 6 shared windows are scored from co-occurrence (30%), RSSI trajectory correlation (30%), device-class compatibility (20%), ecosystem match (15%), and first/last-heard overlap (5%).
3. **Movement required:** if either device's RSSI barely changes, trajectory evidence is treated as unknown and the pair cannot associate. Stationary devices near each other are left separate rather than guessed together.
4. **Association:** a pair associates after scoring at least 0.80 on 3 consecutive evaluations, stays associated while above 0.60, and separates below that. Scores in between are reported as unresolved.
5. **Grouping:** devices join a group only if every member is associated with every other member (maximum 4 devices), so A~B and B~C does not imply A~C. Groups are rebuilt every window, so associations are reversible.
6. **Address rotation:** when a new address appears as another goes silent (within ±2 windows, same vendor, compatible class, RSSI within 8 dB) and the match is unique, the new address inherits the old one's history and associations.
7. **Counting:** a device silent for 15 seconds stops counting. Only groups containing a phone, watch, or generic personal device count as a person; trackers, laptops, and earbuds count only when grouped with one.

In practice, a person sitting still with a phone and a watch reads as 2 people, and drops to 1 after walking around for a minute or two.

## Controls

| Input | Action |
| --- | --- |
| Swipe up | Tighten the range by increasing the RSSI threshold. |
| Swipe down | Loosen the range by decreasing the RSSI threshold. |
| Touch and hold | Cycle AMOLED brightness presets. |
| Boot button, short press | Cycle modes: All devices, Personal, Phones, Est. people. |
| Boot button, hold for 2 seconds | Lock or unlock touchscreen input. |
| Power button, short press | Cycle alerts: Off, Visual, Sound Low, Sound High. |
| Power button, hold | Print the device table to the serial monitor and show its log timestamp on screen for 4 seconds. |

## Build and Upload

### Prerequisites

- [PlatformIO Core](https://docs.platformio.org/en/latest/core/installation/index.html) or the PlatformIO IDE extension for VS Code
- A USB data cable connected to the ESP32-S3 board
- A project path without spaces (ESP-IDF rejects paths containing whitespace)

PlatformIO automatically installs the project dependencies:

- LovyanGFX 1.2.32
- SensorLib 0.3.3 (CST9217 touch, matching the supplied Waveshare examples)
- LVGL 8
- NimBLE-Arduino
- XPowersLib

### Commands

From the repository root:

```sh
platformio run --environment haxxcounter
platformio run --target upload --environment haxxcounter
platformio device monitor --baud 115200
```

Each build automatically increments the local firmware build number through `scripts/bump_build_number.py`.

The platform is pinned to pioarduino 53.03.13, Arduino-ESP32 3.1.3 and ESP-IDF
5.3.2. Arduino is built as an ESP-IDF component to retain the existing `setup()`,
`loop()` and `ESP_I2S` APIs. [sdkconfig.defaults](sdkconfig.defaults) configures
the source-built bootloader and SDK for DIO flash at 40 MHz and Octal PSRAM
at 80 MHz.

An Arduino-only build is insufficient for the strict 40 MHz flash requirement:
its precompiled SDK can restore an 80 MHz flash clock during PSRAM
initialization even when the image header specifies 40 MHz. This project builds
the SDK from source instead and rejects incompatible memory settings at compile
time.

Toolchain packages are isolated in `.pio/packages` so source-SDK customization
does not affect other ESP32 projects. Unused Arduino cloud, speech, and Zigbee
components are excluded; the ESP-I2S decoder dependency is pinned in
[dependencies.lock](dependencies.lock). The first build downloads the SDK and
tools and takes longer than subsequent builds.

The generated `sdkconfig.haxxcounter` is local and ignored by Git. After changing
[sdkconfig.defaults](sdkconfig.defaults), regenerate that local configuration
with `platformio run --target clean --environment haxxcounter`, remove the
generated `sdkconfig.haxxcounter`, and build again.

### Hardware Bring-up

After upload, use the serial monitor to verify:

1. The bootloader reports DIO, 40 MHz, and 32 MB flash.
2. `P1` reports AXP2101 ready, DC1 at 3300 mV, SDA 15 and SCL 14.
3. `S1` reports `flash=33554432 bytes PSRAM=8388608 bytes`.
4. `D4` reports `466x466 AMOLED ready`, followed by `S2` ready.
5. Colors, touch coordinates, swipe direction, touch lock, and hold-to-adjust
   brightness work correctly. The UI has not been redesigned for the round panel.
6. USB-powered and battery-powered cold starts both work, including repeated
   power cycles. Check for shearing or corrupted pixels while scanning.

Compilation and host tests cannot verify physical panel, PMIC, or touch behavior;
these checks require the actual 1.75C board.

For dark-screen diagnosis, `HAXXCOUNTER_DISPLAY_SELF_TEST=1` is temporarily
enabled in [platformio.ini](platformio.ini). Before touch, LVGL, or radio
initialization, it draws full-screen red, green, and blue for one second each
at maximum brightness, then clears to black and restores the normal brightness.
`D6` logs each requested color; `D7` logs the first submitted LVGL flush.
Neither log is an acknowledgement from the panel.

If the color test stays dark, investigate panel power, reset, QSPI communication,
and controller initialization rather than LVGL. If the colors appear but the
UI does not, use `D7` to check whether LVGL submits pixels. Set the flag to `0`
and rebuild to remove the test, its three-second boot delay, and diagnostic logs.

### Host Tests

The classifier and people estimator have no hardware dependencies and can be tested on the host:

```sh
c++ -std=c++17 -Isrc tests/ble_classify_test.cpp src/ble_classify.cpp -o /tmp/ble_test && /tmp/ble_test
c++ -std=c++17 -Isrc tests/person_estimator_test.cpp src/person_estimator.cpp -o /tmp/pe_test && /tmp/pe_test
c++ -std=c++17 -Isrc tests/board_config_test.cpp -o /tmp/board_test && /tmp/board_test
```

## Serial Diagnostics

The serial monitor runs at `115200` baud. Every line starts with a timestamp in hundredths of a second since boot (`millis()/10`). Useful lines:

| Code | Meaning |
| --- | --- |
| `S3` | Status every 15 s: count, new/live Wi-Fi and BLE, phones, `people~N/M` (people / personal devices), mode, channel, battery. |
| `B1` | New BLE device with class, confidence, evidence bits, RSSI, and raw Apple manufacturer bytes (`apple=`). |
| `C8` / `C9` | Device table dump (power-button hold). The dump's ID is its timestamp, shown on screen as `DUMP nnnnnn`; each row includes `dev=` (session device ID) and `person=` (group ID). |
| `P1` | People estimate changed: devices, people, associated pairs, unresolved pairs. |
| `P2 obs` | Per-window average RSSI for each personal device (`dev:rssi`), usable for offline replay and tuning. |
| `P2 associate` / `separate` / `rotate` | Pair association events with score, and address-rotation handovers. |

Per-advertisement BLE duplicate lines are disabled by `SHOW_BLE_DUPS` in [src/counter.h](src/counter.h) because continuous scanning makes them very noisy.

## Privacy and Responsible Use

HAXXcounter is designed to show an aggregate count on-device. Nearby wireless identifiers can be personal data in some jurisdictions. Use it only where you have permission, avoid recording or sharing identifiers, and comply with local laws and venue policies.

Do not use this project for safety-critical occupancy measurement, security decisions, or individual tracking. The people estimate groups anonymous device records; it does not identify anyone.

## Project Layout

```text
src/
  main.cpp              Application loop, battery state, and physical controls
  counter.cpp           Wi-Fi/BLE discovery, deduplication, and counting
  ble_classify.cpp      BLE advertisement parsing and device classification
  person_estimator.cpp  Experimental people estimate (device grouping)
  display.cpp           AMOLED display and touch driver
  board.h               1.75C hardware pin map and panel dimensions
  lgfx_board.h          CO5300 QSPI configuration and panel initialization
  ui.cpp                LVGL user interface
  alert.cpp             Visual and audio alert behavior
  audio.cpp             ES8311 audio output
tests/                  Host-side unit tests
Docs/                   Design notes, including person-counting-design.md
include/
  lv_conf.h             LVGL configuration
scripts/                PlatformIO build helpers
sdkconfig.defaults      Source-SDK flash, PSRAM, Arduino and radio configuration
partitions_32MB.csv     32 MB flash partition map
dependencies.lock       ESP-IDF managed component version lock
```

## License

No license is currently declared for this repository. Add a license file before distributing or accepting external contributions.
