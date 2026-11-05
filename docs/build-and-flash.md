# Building and flashing

## Requirements

| Item | Version | Notes |
| --- | --- | --- |
| ESP-IDF | v5.5.1 (any 5.5.x satisfies `idf: ">=5.5"` in `main/idf_component.yml`) | `dependencies.lock` records 5.5.1 |
| Target toolchain | `esp32s3` | Installed by `install.sh esp32s3` / `install.ps1 esp32s3` |
| CMake | 3.16 or newer | `CMakeLists.txt`. `install.sh` does not always fetch it; `python tools/idf_tools.py install cmake ninja` in the ESP-IDF directory does |
| C compiler for the host tests | any C11 compiler (`cc`, `gcc`, `clang`) | Only for [Host unit tests](#host-unit-tests) |
| Python | 3.12 on Windows. On Linux, the 1.2.0 build used Python 3.13.5 | See below |
| Git | any | The component manager clones `esp_wireguard` |
| USB-C data cable | | To the board's native USB port |

### Python on Windows

ESP-IDF 5.5 needs the `windows-curses` package for `menuconfig`, and that wheel is published for Python 3.12. ESP-IDF's `export` script runs whatever `python` is first on `PATH`. If that is a newer Python without a matching wheel, `idf.py` fails inside `esp-idf-kconfig` before compiling anything. Install Python 3.12 and either put it first on `PATH` or use `scripts/flash.ps1`, which does that for you when `C:\Python312\python.exe` exists.

## Getting ESP-IDF

```sh
mkdir -p ~/esp && cd ~/esp
git clone -b v5.5.1 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf
./install.sh esp32s3        # install.ps1 esp32s3 on Windows
. ./export.sh               # . .\export.ps1 on Windows
```

## Building

From the repository root, in a shell where ESP-IDF is exported:

```sh
idf.py set-target esp32s3
idf.py build
```

`set-target` is needed once per clone. It generates `sdkconfig` from `sdkconfig.defaults`. `sdkconfig` is machine-local and gitignored. To change an option permanently for everyone, edit `sdkconfig.defaults` and run `idf.py fullclean` (or delete `sdkconfig`) before the next build.

The first build runs the component manager, which clones `esp_wireguard` at the commit in `dependencies.lock` into `managed_components/`. That directory is gitignored. Keep `dependencies.lock` committed so every build uses the same WireGuard code.

The output is `build/shrike_vpn_router.bin`. The 1.2.0 build with ESP-IDF v5.5.1 is `0xdc630` bytes (902,704 bytes) against the `0x300000` (3,145,728 byte) factory partition, leaving `0x2239d0` bytes (71%) free. The build compiles with no warnings in this repository's code; the only two compiler warnings come from the `esp_wireguard` component's own sources. The size changes with the blocklist and the pages.

### Build-time configuration that matters

`sdkconfig.defaults` is the supported configuration. Every option is listed in [Configuration](configuration.md#build-configuration-sdkconfigdefaults). The important ones:

- 240 MHz CPU, `-O2` performance optimisation.
- Console on USB Serial/JTAG.
- 4 MB DIO flash at 80 MHz, custom partition table `partitions.csv`. Why 4 MB: [Hardware: Flash size](hardware.md#flash-size).
- lwIP IPv4 forwarding and NAPT on, IPv6 off.
- Reduced TCP window and socket counts, reduced Wi-Fi buffers, IRAM optimisations on.

If a link ever fails because IRAM is full, do not start by turning off `CONFIG_LWIP_IRAM_OPTIMIZATION` or the Wi-Fi IRAM options. They are there for NAT and radio throughput, and the 1.2.0 build links with them on.

### The lwIP hooks

`main/CMakeLists.txt` adds a compile definition and an include directory to the lwIP library target:

```cmake
idf_component_get_property(lwip_lib lwip COMPONENT_LIB)
target_compile_definitions(${lwip_lib} PRIVATE "ESP_IDF_LWIP_HOOK_FILENAME=\"shrike_hooks.h\"")
target_include_directories(${lwip_lib} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
```

This is how lwIP picks up `LWIP_HOOK_IP4_CANFORWARD` (kill switch and DNS bypass filter) and `LWIP_HOOK_IP4_INPUT` (inbound filter) from `main/shrike_hooks.h`. Both call into `main/net_hooks.c`. If you move `shrike_hooks.h`, update the include directory. If you remove the `shrike_filter_keep()` call from `app_main`, the linker may drop `net_hooks.c` and the link fails with `undefined reference to shrike_can_forward`.

To confirm a build really contains the hooks:

```sh
xtensa-esp32s3-elf-objdump -r build/esp-idf/lwip/CMakeFiles/__idf_lwip.dir/lwip/src/core/ipv4/ip4.c.obj | grep shrike_
```

Both `shrike_ip4_input` and `shrike_can_forward` should be listed.

### The esp_wireguard private header

`main/CMakeLists.txt` also adds the `esp_wireguard` component's `src` directory to the include path of `main`:

```cmake
idf_component_get_property(wg_dir esp_wireguard COMPONENT_DIR)
target_include_directories(${COMPONENT_LIB} PRIVATE "${wg_dir}/src")
```

The component has no public call for the time of the last handshake, so `main/wg_link.c` reads the peer's timestamps from `wireguard.h`. If an update to the component renames those fields, the build fails in `wg_link.c` rather than silently losing the check.

## Host unit tests

The parts of the firmware that do not touch hardware are plain C and are tested on the build machine:

| Test | Covers |
| --- | --- |
| `test/host/test_form.c` | Form decoding: `+` and `%XX`, split before decode, a password containing `&`, `=`, `+`, `%`, spaces and multi-byte UTF-8, a pasted WireGuard config, malformed `%`, `%00`, too-long values, duplicate and value-less fields |
| `test/host/test_pkt_filter.c` | Kill switch drops, DNS bypass rules, inbound drops to `192.168.4.0/24`, port 80 and 53, and that NAT replies and WireGuard traffic to the uplink address pass |
| `test/host/test_auth_core.c` | Constant-time compare, lockout after 5 failures, doubling and the 15 minute cap, reset on success, forgetting quiet clients, the router-wide limit, and that locked clients are not evicted |
| `test/host/test_wg_health.c` | Last-sign-of-life age, the timeout threshold, the keepalive floor on the timeout, and timer wrap-around |
| `test/host/test_json_escape.c` | Hostile SSIDs and names (quotes, `</script>`, control bytes, UTF-8) survive cJSON output and parse back unchanged. Needs `IDF_PATH` for cJSON, skipped otherwise |

Run them with:

```sh
test/host/run.sh
```

The script builds each test with `-Wall -Wextra -Werror` and AddressSanitizer plus UndefinedBehaviorSanitizer, and print one line per test file with its check and failure counts. A non-zero exit means a failure. The 1.2.0 run reported 49, 25, 22, 14 and 202 checks with 0 failures.

## Flashing

Connect the board's native USB-C port. It enumerates as USB Serial/JTAG (VID `303A`, PID `1001`): a COM port on Windows, `/dev/ttyACM*` on Linux, `/dev/cu.usbmodem*` on macOS.

```sh
idf.py -p PORT flash
idf.py -p PORT monitor        # Ctrl+] to exit
```

or both at once with `idf.py -p PORT flash monitor`. The USB Serial/JTAG interface puts the chip into download mode by itself; you do not need to hold BOOT. If the port does not appear at all (for example after firmware that disabled USB), hold BOOT, tap reset, release BOOT, and flash again.

`idf.py flash` writes the bootloader, the partition table and the app. NVS is not erased, so saved settings survive a reflash. To start from factory settings, either use the dashboard's factory reset, hold BOOT for 5 seconds while running, or run `idf.py -p PORT erase-flash` before flashing.

### Windows helper

`scripts/flash.ps1`:

```powershell
pwsh -File scripts\flash.ps1 -BuildOnly        # build only
pwsh -File scripts\flash.ps1 -Port COM5        # build if needed, then flash
```

| Parameter | Default | Effect |
| --- | --- | --- |
| `-Port` | `COM5` | Serial port passed to `idf.py -p` |
| `-BuildOnly` | off | Run `idf.py build` and stop |

What the script does:

1. Stops on any error (`$ErrorActionPreference = "Stop"`).
2. If `C:\Python312\python.exe` exists, puts `C:\Python312` and `C:\Python312\Scripts` first on `PATH`.
3. Expects ESP-IDF at `%USERPROFILE%\esp\esp-idf`. If `export.ps1` is not there, it stops with `ESP-IDF v5.5.1 is not at ...`.
4. Dot-sources `export.ps1`.
5. Changes to the repository root.
6. Runs `idf.py build` (with `-BuildOnly`) or `idf.py -p <Port> flash`, and exits with its exit code.

`COM5` was the development machine's port. Check Device Manager for yours. On Linux and macOS use `idf.py` directly.

## Partition table

`partitions.csv`:

| Name | Type | SubType | Offset | Size |
| --- | --- | --- | --- | --- |
| `nvs` | data | nvs | `0x9000` | `0x6000` (24 KB) |
| `phy_init` | data | phy | `0xf000` | `0x1000` (4 KB) |
| `factory` | app | factory | `0x10000` | `0x300000` (3 MB) |

The bootloader and the partition table itself sit below `0x9000`, where ESP-IDF always places them. There is no OTA partition. Updating means flashing over USB. A failed flash is fixed by flashing again.

## Flash size

The build declares 4 MB, the size Vicharak's hardware overview and flashing guide give for the Shrike-Fi. The schematic shows an ESP32-S3FN8 (8 MB), so the smaller size is used; the reasons are in [Hardware: Flash size](hardware.md#flash-size). The partition table ends at `0x310000`, so it fits either. To check your chip:

```sh
esptool.py -p PORT flash_id
```

If it reports 4 MB, nothing needs changing. If it reports 8 MB, the 4 MB image still boots and works; you only gain unused space by setting **Serial flasher config > Flash size** to 8 MB in `idf.py menuconfig`. If it reports less than 4 MB, the image does not fit; this firmware needs at least `0x310000` bytes. Do not guess the size.

## A healthy boot

On `idf.py monitor`, a good boot includes these lines. They are shown here without the ESP-IDF level and timestamp prefix (`I (1234) `), and the order of some may vary:

```
config: AP "ShrikeFi" upstream "(not set)" wg off block on
router: AP "ShrikeFi" max 4 clients, upstream "(setup)"
router: AP up, dashboard http://192.168.4.1/
auth: no admin password yet, first-run setup required
dns: listening on 192.168.4.1:53
dns: upstream DNS source uplink
http: dashboard on http://192.168.4.1/ (hotspot clients only)
oled: no SSD1306 on Qwiic, display disabled
shrike: ShrikeFi VPN router ready
shrike: Join "ShrikeFi" and open http://192.168.4.1/
```

On a factory-fresh board, `config: no saved config, using defaults` appears instead of the `config: AP ...` line. The `auth:` line appears only until the admin password has been set; after that there is no `auth:` line at boot. After an uplink is saved and the board reconnects:

```
router: upstream channel 11 rssi -52
router: upstream IP 192.168.1.37 gateway 192.168.1.1
router: NAPT on
```

and with a tunnel:

```
wg: clock synced
wg: tunnel up via vpn.example.com:51820
dns: upstream DNS source tunnel
```

If the VPN server stops answering, after the handshake timeout:

```
W wg: peer silent for 183s (limit 180s), tunnel down
```

followed by a reconnect attempt 8 seconds later. A wrong admin password logs `W auth: failed login from 192.168.4.2`.

`NAPT on` can appear more than once when several events re-evaluate the decision. That is logging, not a second NAT table.

A panic, a Guru Meditation error or a brownout reset is not normal. A brownout means the USB port or cable cannot supply the radio; use a short cable on a port that can deliver enough current.
