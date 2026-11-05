# Hardware

This page lists the hardware Cloakshrike runs on and every pin the firmware touches. Facts marked "repo" come from this repository (`sdkconfig.defaults`, `partitions.csv`, source code). Facts marked "Vicharak" come from Vicharak's official Shrike documentation:

- Hardware overview: <https://vicharak-in.github.io/shrike/hardware_overview.html>
- Pin outs: <https://vicharak-in.github.io/shrike/shrike_pinouts.html>
- Shrike-Fi schematic, v1 r0.3: <https://github.com/vicharak-in/shrike/blob/main/hardware/shrike-fi/kicad/v1_r0.3/shrike-fi_schematics.pdf>
- Shrike-Fi flashing guide: <https://github.com/vicharak-in/shrike/blob/main/docs/shrike_fi.md>

## Board summary

| Item | Value | Source |
| --- | --- | --- |
| Board | Vicharak Shrike-Fi | repo, Vicharak |
| MCU | ESP32-S3, dual-core Xtensa, run at 240 MHz. The v1 r0.3 schematic shows an ESP32-S3FN8 | repo (`CONFIG_IDF_TARGET="esp32s3"`, `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y`), Vicharak schematic |
| Chip revision used during development | v0.2 | repo |
| SRAM | 512 KB internal | repo |
| Flash | Built for 4 MB, DIO, 80 MHz. See [Flash size](#flash-size) | repo (`sdkconfig.defaults`), Vicharak |
| PSRAM | Not fitted on the base board (marked DNP on the schematic). Vicharak lists an optional 8 MB PSRAM, part LY68L6400SLIT at U10. The firmware does not use PSRAM. | Vicharak |
| FPGA | Renesas ForgeFPGA, 1120 5-input LUTs. Not used by this firmware. | Vicharak |
| Radio | 2.4 GHz 802.11 b/g/n (Wi-Fi 4), on-chip. Bluetooth LE is on the chip but not used. | Vicharak, repo |
| USB | Two USB Type-C connectors for power and programming | Vicharak |
| Supply | 5 V on USB-C or the 5 V header, never both at once. All I/O is 3.3 V. | Vicharak |
| PMOD | 3.3 V. Do not connect 5 V peripherals. | Vicharak |

### Flash size

The firmware is built for **4 MB** of flash (`CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y`). Vicharak's own sources disagree about the size, so the smaller one was chosen.

| Source | What it says |
| --- | --- |
| [Hardware overview](https://vicharak-in.github.io/shrike/hardware_overview.html), Shrike-fi section, "FLASH" | "32Mb/4MB QSPI based Flash memory which is connected to ESP32S3. The part number for which is W25Q32JV" |
| [Flashing guide](https://github.com/vicharak-in/shrike/blob/main/docs/shrike_fi.md) | Flashes with `esptool ... write_flash --flash_mode dio --flash_size 4MB --flash_freq 80m` |
| [Schematic v1 r0.3](https://github.com/vicharak-in/shrike/blob/main/hardware/shrike-fi/kicad/v1_r0.3/shrike-fi_schematics.pdf), ESP32-S3 sheet | The MCU is labelled ESP32-S3FN8, a part with 8 MB of flash inside the package. No separate flash chip is drawn on that sheet |

Why 4 MB is the safe choice:

- An image built for 4 MB boots on a chip with 4 MB or more. The bootloader reads the size from the image header and only uses that much.
- An image built for 8 MB on a 4 MB chip would declare flash that does not exist. Anything placed past 4 MB would fail to write or read back wrong.
- The firmware does not need more than 4 MB. The partition table ends at `0x310000` (3.06 MB) and the app is about 0.9 MB in a 3 MB slot, so nothing is lost on an 8 MB part except the unused space.

To check your own board, connect it and run:

```sh
python -m esptool --chip esp32s3 flash_id
```

`Detected flash size` is the real size. If it reports 8 MB and you want to use the space, set `CONFIG_ESPTOOLPY_FLASHSIZE_8MB` in `idf.py menuconfig` before building; the partition table works unchanged. See [Building and flashing](build-and-flash.md#flash-size).

## Pins used by the firmware

| Function | GPIO | Direction and setup | Where in the code |
| --- | --- | --- | --- |
| MCU status LED | 21 | Output, active high | `main/app_main.c` (`led_task`), forced low before deep sleep in `main/http_ui.c` |
| BOOT button | 0 | Input, internal pull-up, active low | `main/app_main.c` (`button_task`), deep-sleep wake source in `main/http_ui.c` |
| Qwiic I2C SCL | 6 | I2C0, internal pull-up, 400 kHz | `main/oled_status.c` |
| Qwiic I2C SDA | 7 | I2C0, internal pull-up | `main/oled_status.c` |
| Console | 19 / 20 (USB D-/D+) | USB Serial/JTAG | `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y` |

Vicharak documents GPIO21 as the ESP32-S3 user LED, active high.

## Pins left alone

The FPGA link is not touched. These GPIOs are never configured by Cloakshrike:

| FPGA signal | ESP32-S3 GPIO |
| --- | --- |
| EN | 9 |
| PWR | 8 |
| SPI SCLK | 12 |
| SPI SS | 10 |
| SPI MOSI | 11 |
| SPI MISO / CONFIG | 13 |

Mapping from Vicharak's Shrike-Fi pin out page. If you add your own code, do not drive these pins unless you mean to talk to the FPGA.

UART0 (GPIO43 TX, GPIO44 RX) is not the console in this build. The console and the flashing port is the native USB Serial/JTAG interface, which enumerates as USB VID `303A`, PID `1001`.

## Status LED

The LED task in `main/app_main.c` reads the shared status every cycle and picks one pattern:

| Pattern | Timing | Meaning |
| --- | --- | --- |
| Short flash, long off | 80 ms on, 900 ms off | Station not associated (or no uplink saved yet) |
| Fast blink | 120 ms on, 120 ms off | Associated to the uplink, no IP address yet |
| Solid on | on, re-checked every 1000 ms | Station has an IPv4 address |
| Double blink, then pause | 70 on, 70 off, 70 on, 700 off | WireGuard peer is up |

The tunnel pattern takes priority over the others.

## BOOT button

- During the first 2 seconds after boot the button is ignored, so a press that was only used to enter the ROM download mode does not wipe the settings.
- After that, holding BOOT low for 50 consecutive 100 ms samples (about 5 seconds) erases the NVS namespace `shrike` and restarts. Releasing earlier resets the counter.
- When the board is in deep sleep, pulling GPIO0 low (pressing BOOT) wakes it (`ext0` wake source).

## Optional SSD1306 OLED

Any SSD1306 128x64 module on the Qwiic connector works. At boot, `oled_start()` creates an I2C master bus on I2C0 (SCL GPIO6, SDA GPIO7, internal pull-ups, glitch filter 7) and probes address `0x3C`, then `0x3D`, with a 40 ms timeout each. If neither answers, the bus is released, the log says `no SSD1306 on Qwiic, display disabled`, `oled` in the status JSON is `false`, and no display task is created. Nothing else changes.

If a panel answers, it is initialised with a standard SSD1306 command sequence (charge pump on, horizontal addressing, segment remap, COM scan reversed) and an `oled` task (stack 3072, priority 2) redraws it once a second from a 1024-byte framebuffer using the 8x8 font. Each line holds 16 characters. Characters above ASCII 127 are drawn as `?`.

| Row (y) | Content |
| --- | --- |
| 0 | Hotspot name, first 16 characters |
| 8 | `192.168.4.1` |
| 16 | `STA setup` (no uplink saved), `STA <ip>` (uplink has an address), or `STA joining` |
| 24 | `VPN up`, `VPN down` (enabled but not up), or `VPN off` |
| 32 | `cli <clients> blk <blocked DNS count>` |
| 40 | `heap <free heap bytes>` |
| 48 | `NAT on` or `NAT off` |

## Power

Power the board from USB-C (or the 5 V header, not both). Wi-Fi in AP+STA with power save off draws peaks that a weak USB port or a long thin cable may not supply. A brownout reset in the log points at the supply, not the firmware. The firmware disables Wi-Fi power save (`WIFI_PS_NONE`) for the whole time it is routing, so clients see a stable access point.

Deep sleep stops Wi-Fi and turns the LED off. See [Usage](usage.md#power-reboot-sleep-and-factory-reset).

## Running on another ESP32-S3 board

The firmware only depends on the ESP32-S3 itself plus three board pins. To port it:

1. Set the flash size to your chip in `menuconfig` (the partition table needs at least 4 MB).
2. Change the LED pin (`GPIO_NUM_21`) in `main/app_main.c` and `main/http_ui.c`.
3. Change the button pin (`GPIO_NUM_0`) in `main/app_main.c` and `main/http_ui.c`. Keep it an RTC-capable GPIO if you want deep-sleep wake.
4. Change `OLED_SCL` and `OLED_SDA` in `main/oled_status.c`.
5. Change the console in `sdkconfig.defaults` if your board has no native USB.

On other boards the FPGA GPIOs are free for anything else.
