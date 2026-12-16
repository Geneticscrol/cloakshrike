# Cloakshrike

Cloakshrike is firmware that turns a [Vicharak Shrike-Fi](https://vicharak-in.github.io/shrike/hardware_overview.html) board into a pocket Wi-Fi router with privacy features. Your phone joins the board's own Wi-Fi network. The board joins an ordinary 2.4 GHz network (hotel, cafe, home, or a phone hotspot), hides your devices behind NAT, answers every DNS question itself, blocks ad and tracker domains, stops devices from going around that filter with hardcoded or encrypted DNS, and can send all client traffic through a WireGuard tunnel to your own VPS or to a Proton VPN WireGuard server. A kill switch drops every forwarded client packet while a configured tunnel is down, a health check notices a dead VPN server and reconnects, nothing on the uplink can reach your devices or the dashboard, and the dashboard is protected by an admin password chosen on first boot.

- Firmware version: **1.2.0** (reported as `version` by `GET /api/status`)
- Platform: ESP-IDF 5.5.1, target `esp32s3`
- License: Apache-2.0 (see [License](#license))

![Where a packet lives](docs/images/architecture.svg)

## Features

| Feature | Summary | Details |
| --- | --- | --- |
| Travel router | One radio runs a SoftAP for your devices and a station uplink at the same time (`WIFI_MODE_APSTA`). Up to 4 clients. | [Architecture](docs/architecture.md) |
| NAT | Client traffic is translated to the uplink address (or to the tunnel address when WireGuard is up) with lwIP NAPT. | [Architecture](docs/architecture.md#nat-and-forwarding) |
| DNS sinkhole | The router is the only resolver offered over DHCP. Ad and tracker names get `0.0.0.0` / `::`. 243 distinct compiled suffixes plus 16 custom block and 16 custom allow entries. | [Privacy features](docs/privacy-features.md#dns-sinkhole) |
| DNS bypass blocking | Forwarded packets to any port 53, and to port 443/853 on 18 well-known public resolver addresses, are dropped at the IP layer. DoH hostnames are also on the blocklist. | [Privacy features](docs/privacy-features.md#blocking-dns-bypass-doh-dot-and-hardcoded-resolvers) |
| WireGuard client | Paste a standard `wg-quick` client file. When the peer is up, the tunnel becomes the default route and DNS is sent from inside the tunnel. | [WireGuard](docs/wireguard.md) |
| Kill switch | On by default. With a complete tunnel config, an lwIP forward hook drops every forwarded client packet and NAT stays off until the WireGuard peer is up. Toggle live from the dashboard. | [Privacy features](docs/privacy-features.md#kill-switch) |
| Dead server detection | Every 5 seconds the router checks when the VPN server was last heard from. After the handshake timeout (180 s by default) the tunnel is marked down, the kill switch applies, and the router reconnects. | [Privacy features](docs/privacy-features.md#dead-server-detection) |
| Inbound filter | An lwIP input hook drops anything from the uplink or tunnel addressed to the client subnet, and the dashboard and DNS ports on the uplink. NAT replies still work. | [Privacy features](docs/privacy-features.md#inbound-filter-nothing-upstream-reaches-the-clients) |
| Admin login | Admin password chosen on first boot, stored as a salted PBKDF2 hash. Session cookie or HTTP Basic on every API route, constant-time checks, lockouts after failed attempts, CSRF and framing protections. Factory reset clears it. | [Security](docs/security.md#login), [HTTP API](docs/http-api.md#authentication) |
| No IPv6 | IPv6 is compiled out of lwIP so no client traffic can route around the IPv4 tunnel. | [Privacy features](docs/privacy-features.md#ipv6-is-compiled-out) |
| Captive setup portal | Until an uplink is saved, every DNS A answer points at the router and OS connectivity probes are redirected to the dashboard. | [Usage](docs/usage.md#first-boot) |
| Phone dashboard | `http://192.168.4.1/`, embedded in the firmware, with a JSON and form API. Only reachable from the hotspot. | [Usage](docs/usage.md), [HTTP API](docs/http-api.md) |
| Status LED | GPIO21 blink patterns show uplink and tunnel state. | [Usage](docs/usage.md#reading-the-led) |
| Optional OLED | SSD1306 128x64 on the Qwiic connector, detected at boot. | [Hardware](docs/hardware.md#optional-ssd1306-oled) |
| Deep sleep and reset | Deep sleep from the dashboard, wake on BOOT. Factory reset by holding BOOT for about 5 seconds or from the dashboard. | [Usage](docs/usage.md#power-reboot-sleep-and-factory-reset) |

## Quick start

1. Install ESP-IDF v5.5.1 with the `esp32s3` toolchain.
2. Build and flash from the repository root:

   ```sh
   idf.py set-target esp32s3
   idf.py build
   idf.py -p PORT flash monitor
   ```

   On Windows you can use `pwsh -File scripts\flash.ps1 -Port COM5` instead. See [Building and flashing](docs/build-and-flash.md).
3. Join the Wi-Fi network `ShrikeFi` with the password `shrikevpn`.
4. Open `http://192.168.4.1/` (most phones open it on their own as a sign-in page).
5. On the **First-run setup** page, choose an admin password (8 to 64 characters). There is no default, so do this right away; the first visitor sets it.
6. Under **Upstream Wi-Fi**, enter the 2.4 GHz network you want to use and save. The board reboots and connects. Ad blocking is already on. Log in again with the admin password after the reboot.
7. Optional: under **WireGuard**, paste a WireGuard client config, keep **Tunnel on** checked, and save. The LED double-blinks when the tunnel is up.
8. Change the hotspot password under **This hotspot**. It encrypts the Wi-Fi link that the dashboard's plain HTTP traffic crosses.

Forgot the admin password? Hold BOOT for about 5 seconds to factory reset.

## Releases and the web flasher

GitHub Actions builds the firmware on every push and every pull request. The workflow is `.github/workflows/firmware.yml`. It pins ESP-IDF to the Docker image `espressif/idf:v5.5.1` and builds for `esp32s3`, the same version `dependencies.lock` records. Each run uploads one artifact, `cloakshrike.bin`.

That file is a single image you flash at offset `0x0`. Inside it, the bootloader sits at `0x0`, the partition table at `0x8000`, and the factory app `shrike_vpn_router.bin` at `0x10000`. Those are the offsets `idf.py flash` uses on this board. The flash settings are the ones in `sdkconfig.defaults`: ESP32-S3, 4 MB, DIO, 80 MHz. The merge fills the gap between the partition table and the app with `0xFF`, and that gap is NVS, so flashing `cloakshrike.bin` clears the saved Wi-Fi settings and the admin password. `idf.py flash` leaves NVS alone because it writes the three pieces separately.

Cut a release by tagging `main` after the change is merged, then pushing the tag:

```sh
git checkout main
git pull
git tag v1.2.0
git push origin v1.2.0
```

Use a tag that starts with `v` and a number, such as `v1.2.0`. A pushed `v*` tag runs the same build and attaches `cloakshrike.bin` to a GitHub Release with that tag name. Leave an existing tag where it is and cut the next number for the next release.

To flash it from the browser, open the [ShrikeFi web flasher](https://github.com/Geneticscrol/shrikefi-webflasher) in Chrome or Edge, plug the board in with a USB-C data cable, choose the Cloakshrike preset, and click Flash. The image belongs at offset `0x0`. If the serial port does not appear, hold BOOT, tap reset, and release BOOT, then try again.

The Cloakshrike preset in that repo does not name a release file yet. Until it looks for `cloakshrike.bin` at `0x0` on tags that start with `v` and a digit, the page will show the release as unmapped and will not download the bin.

## Documentation

| Document | Contents |
| --- | --- |
| [docs/hardware.md](docs/hardware.md) | Board, SoC, flash size and its sources, pins used and left alone, LED, BOOT, Qwiic OLED, power |
| [docs/architecture.md](docs/architecture.md) | Source layout, boot order, tasks, Wi-Fi, DHCP, NAT, lwIP forward and input hooks, DNS server, WireGuard task and health check, HTTP server, status and config stores |
| [docs/privacy-features.md](docs/privacy-features.md) | DNS sinkhole, custom lists, DoH/DoT and hardcoded DNS blocking, kill switch, dead server detection, inbound filter, tunnel DNS, IPv6, what the router logs and shows |
| [docs/wireguard.md](docs/wireguard.md) | Config import rules, state machine, Proton VPN, your own VPS server |
| [docs/build-and-flash.md](docs/build-and-flash.md) | Toolchain, build, host unit tests, flash, Windows helper script, partition table, flash size, image size, healthy boot log |
| [docs/configuration.md](docs/configuration.md) | Every runtime setting, NVS key, compile-time constant and `sdkconfig.defaults` option, with defaults and effects |
| [docs/usage.md](docs/usage.md) | First boot and admin password, logging in, dashboard walkthrough, daily use, hotel captive portals, LED, OLED, sleep, reset |
| [docs/http-api.md](docs/http-api.md) | Every HTTP route, authentication, rate limits, request formats, responses, status JSON fields, error strings, curl examples |
| [docs/troubleshooting.md](docs/troubleshooting.md) | Symptoms, log lines and fixes |
| [docs/security.md](docs/security.md) | Threat model, admin login, network exposure, browser protections, what is stored where, hardening advice |
| [docs/faq.md](docs/faq.md) | Common questions |
| [docs/blocklist.md](docs/blocklist.md) | The full compiled blocklist and resolver address table |

## What it is and what it is not

Cloakshrike is a single ESP-IDF application. It is not a Linux distribution, not a fork of [esp32_nat_router](https://github.com/martin-ger/esp32_nat_router), and not a Pi-hole. It takes the core ideas of those projects and fits them into one ESP32-S3 with about half a megabyte of RAM: one radio doing SoftAP and station at once, lwIP doing IPv4 NAT, a local DNS server that is the only resolver clients are offered, and a WireGuard client that becomes the default route when the peer is up.

It deliberately does not:

- run OpenVPN, IKEv2 or a WireGuard server. OpenVPN's TLS control channel does not fit next to Wi-Fi, NAT, DNS and HTTP in this RAM budget.
- use the Renesas ForgeFPGA on the board. GPIO 8 to 13 (the FPGA link) are not driven.
- load Pi-hole, StevenBlack or oisd host files. Those lists do not fit in the flash and RAM budget. The blocklist is a curated suffix table compiled into the firmware.
- route IPv6. It is compiled out.
- sleep on its own. Deep sleep is only entered when you ask for it, because a sleeping access point drops every client.
- store keys in a secure element. Settings live in plaintext NVS flash; only the admin password is hashed. See [Security](docs/security.md).
- serve the dashboard over HTTPS. It is plain HTTP on the hotspot, protected by the hotspot's WPA2 password and the admin login.

## Repository map

```
CMakeLists.txt              project(shrike_vpn_router), CMake 3.16+
sdkconfig.defaults          target, flash, CPU, console, lwIP NAT, Wi-Fi buffers, HTTP limits
partitions.csv              nvs, phy_init, factory app
dependencies.lock           pins esp_wireguard to commit 02a24fa and ESP-IDF 5.5.1
main/CMakeLists.txt         component registration, embeds the pages, installs the lwIP hook header
main/idf_component.yml      esp_wireguard dependency (git), idf >= 5.5
main/app_main.c             boot order, LED task, BOOT button task, heartbeat task
main/wifi_router.c          AP+STA setup, DHCP DNS offer, forwarding and NAPT gate, station reconnect
main/dns_filter.c           UDP/53 server on 192.168.4.1: hijack, sinkhole, forward
main/blocklist.c            compiled suffix tables
main/net_hooks.c            lwIP forward and input hooks: kill switch, DNS bypass, inbound filter
main/pkt_filter.c           the packet rules those hooks apply, and the resolver address table
main/shrike_hooks.h         the lwIP hook macros
main/wg_link.c              WireGuard task, SNTP and dead server detection
main/wg_health.h            last-sign-of-life arithmetic for the WireGuard peer
main/auth.c                 admin password (PBKDF2 in NVS), sessions, login rate limit
main/auth_core.c            constant-time compare and the rate limiter
main/form.c                 form body parser: split, then decode
main/config_store.c         NVS settings, wg-quick importer, custom domain lists
main/http_ui.c              HTTP server, captive portal, login, JSON/form API, security headers
main/portal.html            the dashboard page, embedded in the app image
main/login.html             the login page
main/setup.html             the first-run admin password page
main/oled_status.c          optional SSD1306 status display
main/font8x8_basic.h        public-domain 8x8 font by Daniel Hepper
main/status.c               live counters and state shared between tasks
examples/client.conf.example   router-side WireGuard file template
examples/vps-wg0.conf.example  server-side WireGuard file template
scripts/flash.ps1           Windows build and flash helper
.github/workflows/firmware.yml   ESP-IDF v5.5.1 build, cloakshrike.bin artifact, GitHub Release on a v* tag
test/host/                  host unit tests (run.sh): form decoder, packet rules, rate limiter, peer age, JSON escaping
docs/                       documentation and diagrams
```

`build/`, `sdkconfig`, `sdkconfig.old`, `managed_components/`, `.cache/`, `.vscode/` and `*.pyc` are gitignored.

## Throughput

The radio is 2.4 GHz, 802.11n, one spatial stream, and it runs in AP+STA mode, so it cannot talk to a client and to the uplink at the same moment. Every byte crosses the air twice. For planning, expect plain NAT on a quiet channel to be in the range of **5 to 15 Mbit/s**, and **about 2 to 8 Mbit/s** with WireGuard, which adds ChaCha20-Poly1305 on the CPU and another header. All clients share that. Web browsing is mostly short bursts and round trips and feels quick. Sustained video is where the ceiling shows. A bigger blocklist, a trie, or a second radio chip on a UART would not raise this limit. A different board with a 5 GHz or second radio would.

## License

This repository is licensed under the Apache License, Version 2.0. See [LICENSE](LICENSE).

The WireGuard implementation is not in this tree. The build downloads [martin-ger/esp_wireguard_idf_5.5.x](https://github.com/martin-ger/esp_wireguard_idf_5.5.x), which is BSD-3-Clause. Its `LICENSE` appears under `managed_components/esp_wireguard/` after the first build. Crypto code inside that component carries its own public-domain and permissive notices (ChaCha20-Poly1305, BLAKE2s, Curve25519).

`main/font8x8_basic.h` is public domain, by Daniel Hepper, based on public-domain VGA fonts.

Vicharak, Shrike-Fi, Proton and WireGuard are names of their respective owners. This project is not affiliated with them.
