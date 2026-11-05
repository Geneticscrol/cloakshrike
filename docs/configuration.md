# Configuration

Cloakshrike has three layers of configuration:

1. [Runtime settings](#runtime-settings-nvs), changed from the dashboard or the HTTP API and stored in NVS.
2. [Compile-time constants](#compile-time-constants) in the C sources.
3. [Build configuration](#build-configuration-sdkconfigdefaults) in `sdkconfig.defaults`, plus the [partition table](#partition-table) and the [component dependency](#component-dependency).

## Runtime settings (NVS)

All runtime settings live in the NVS namespace `shrike`, loaded once at boot by `config_load()` in `main/config_store.c`. A key that is missing keeps its default. Every settings save writes all of the keys in the first table. The admin password keys are written only by first-run setup and password changes. NVS is not encrypted; the admin password is stored only as a salted hash.

| Setting | NVS key | Type | Default | Set by | Applies | Effect |
| --- | --- | --- | --- | --- | --- | --- |
| Uplink SSID | `sta_ssid` | string, 1 to 32 bytes | empty | `POST /api/wifi` `ssid` | after reboot | The 2.4 GHz network the router joins. Empty means setup mode: no station connection, DNS hijack and captive redirects on |
| Uplink password | `sta_pass` | string, 0 to 63 bytes | empty | `POST /api/wifi` `pass` | after reboot | Empty means an open network (auth threshold open). Otherwise the threshold is WPA2-PSK |
| Hotspot SSID | `ap_ssid` | string, 1 to 32 bytes | `ShrikeFi` | `POST /api/ap` `ssid` | after reboot | The router's own network name. An empty stored value falls back to `ShrikeFi` |
| Hotspot password | `ap_pass` | string, empty or 8 to 63 bytes | `shrikevpn` | `POST /api/ap` `pass` | after reboot | 8 or more bytes: WPA2-PSK. Empty (or shorter than 8 if stored): open network. Separate from the admin password |
| WireGuard private key | `wg_priv` | string, 44 chars | empty | `POST /api/wg` (`PrivateKey`) | after reboot | Router's tunnel private key |
| Peer public key | `wg_pub` | string, 44 chars | empty | `POST /api/wg` (`PublicKey`) | after reboot | Server's public key |
| Preshared key | `wg_psk` | string, 0 or 44 chars | empty | `POST /api/wg` (`PresharedKey`) | after reboot | Optional extra symmetric key. Empty means none |
| Endpoint host | `wg_end` | string, up to 120 chars | empty | `POST /api/wg` (`Endpoint`) | after reboot | Server hostname or IPv4 |
| Endpoint port | `wg_port` | u16 | 51820 | `POST /api/wg` (`Endpoint`) | after reboot | Server UDP port. 0 is treated as 51820 |
| Tunnel address | `wg_addr` | string, IPv4 | empty | `POST /api/wg` (`Address`) | after reboot | Router's address inside the tunnel. Clients are NATed to it. DNS binds to it when the peer is up |
| Tunnel netmask | `wg_mask` | string, dotted mask | `255.255.255.255` | `POST /api/wg` (`Address` prefix) | after reboot | Mask for the tunnel address |
| Keepalive | `wg_keep` | u16, seconds | 25 | `POST /api/wg` (`PersistentKeepalive`) | after reboot | Persistent keepalive interval. 0 is treated as 25 |
| Tunnel enabled | `wg_on` | u8 flag | off | `POST /api/wg` `enabled` | after reboot | Whether the tunnel is used. Also part of "config ready", which the kill switch depends on |
| Blocking enabled | `blk_on` | u8 flag | on | `POST /api/options` `block` | immediately | Turns the compiled blocklist and the DNS bypass filter on or off. Custom block entries apply either way |
| Kill switch | `kill_on` | u8 flag | on | `POST /api/options` `kill` | immediately | With a ready tunnel config, drops every forwarded client packet and keeps NAT off until the peer is up |
| Handshake timeout | `wg_stale` | u16, seconds, 150 to 3600 | 180 | `POST /api/options` `wg_timeout` | next 5 s check | How long the VPN server may stay silent before the tunnel is declared down, the kill switch applies and the router reconnects. The applied value is never less than 150 s plus the keepalive. A stored value outside the range is replaced by 180 at boot |
| Upstream DNS | `up_dns` | string, IPv4 | `1.1.1.1` | `POST /api/options` `upstream`, or `DNS` in a WireGuard file | next query | Resolver for names that are not blocked. Always port 53. An empty stored value falls back to `1.1.1.1`; an unparsable one is replaced by `1.1.1.1` per query |
| Custom block list | `cblk` | blob, up to 16 entries of 64 bytes plus a count byte | empty | `POST /api/custom` `list=block` | next query | Names always sinkholed unless allowed |
| Custom allow list | `callow` | blob, same layout | empty | `POST /api/custom` `list=allow` | next query | Names never sinkholed |

### Admin password

| Item | NVS key | Type | Default | Set by |
| --- | --- | --- | --- | --- |
| Salt | `adm_salt` | blob, 16 random bytes | absent | `POST /api/setup`, `POST /api/admin` |
| Hash | `adm_hash` | blob, 32 bytes, PBKDF2-HMAC-SHA256 of the password | absent | same |
| Iterations | `adm_iter` | u32 | 2000 | same |

There is **no default admin password**. While `adm_salt` and `adm_hash` are absent (a new board, or after a factory reset), `GET /` shows the first-run setup page and every protected API route answers `401 setup required`. The first person to submit the setup form chooses the password, so do it right after joining the hotspot. Details of the flow are in [Usage: First boot](usage.md#first-boot) and [HTTP API: Authentication](http-api.md#authentication).

The password must be 8 to 64 bytes. A new random salt is generated every time it is set. Setting or changing it ends every login session.

### Custom list blob layout

`1 + 16 * 64 = 1025` bytes. Byte 0 is the entry count (0 to 16). Each entry occupies 64 bytes (63 characters plus a terminating NUL), starting at offset `1 + i * 64`. A blob shorter than its count requires is ignored on load.

### Resetting

- Dashboard **Factory reset** or `POST /api/reset`: erases every key in `shrike`, including the admin password hash, ends every session and reboots.
- Holding BOOT for about 5 seconds while running: same.
- `idf.py erase-flash`: erases the whole chip, including RF calibration; reflash afterwards.

After a reset the router is back to `ShrikeFi` / `shrikevpn`, no uplink, no tunnel, blocking on, kill switch on, upstream `1.1.1.1`, handshake timeout 180 s, empty custom lists, and no admin password: the next visit to the dashboard shows the first-run setup page. A factory reset is also the way to recover a forgotten admin password.

## Compile-time constants

These are fixed in the sources. Changing them requires a rebuild.

### Network

| Constant | Value | File | Effect |
| --- | --- | --- | --- |
| AP address, gateway | `192.168.4.1` | `main/wifi_router.c` (`configure_ap_dhcp`, `wifi_router_ap_ip`), `main/wifi_router.h` (`ROUTER_AP_IP_U32`) | Router address on the client side. Also hardcoded in `main/http_ui.c` (redirect target, `ap_ip` field), `main/dns_filter.c` (hijack answer), `main/oled_status.c` and `main/portal.html` |
| AP netmask | `255.255.255.0` | `main/wifi_router.c` | Client subnet `192.168.4.0/24` |
| DHCP DNS offer | `192.168.4.1` | `main/wifi_router.c` | Clients use the router as their resolver |
| AP channel | 6 | `main/wifi_router.c` | Starting channel. Follows the uplink once associated |
| AP max clients | 4 | `main/wifi_router.c` | Associated stations allowed |
| AP PMF | capable, not required | `main/wifi_router.c` | 802.11w offered |
| Station PMF | capable, not required | `main/wifi_router.c` | |
| Station SAE PWE | both | `main/wifi_router.c` | WPA3 transition networks can be joined with the WPA2 threshold |
| Station scan | all channels, sort by signal | `main/wifi_router.c` | Picks the strongest AP with the SSID |
| Wi-Fi protocols | 802.11 b/g/n | `main/wifi_router.c` | Both interfaces |
| Power save | `WIFI_PS_NONE` | `main/wifi_router.c` | Radio always awake while routing |
| Hostname | `shrike-fi` | `main/wifi_router.c` | Sent in the station's DHCP request |
| Reconnect delays | 1, 3, 5, 7, 9, 11 s, then 15 s | `main/wifi_router.c` (`schedule_reconnect`) | Station retry back-off |

### DNS

| Constant | Value | File | Effect |
| --- | --- | --- | --- |
| `DNS_PORT` | 53 | `main/dns_filter.c` | Listen port and upstream port |
| `DNS_MAX` | 512 | `main/dns_filter.c` | Largest datagram read or written |
| `DNS_PENDING` | 8 | `main/dns_filter.c` | Forwarded queries tracked at once |
| Pending lifetime | 3 s | `main/dns_filter.c` (`remember`) | How long a forwarded query waits for its reply |
| Answer TTL | 300 s | `main/dns_filter.c` (`write_answer`) | TTL of hijack and sinkhole answers |
| Sinkhole A / AAAA | `0.0.0.0` / `::` | `main/dns_filter.c` | |
| Hijack A | `192.168.4.1` | `main/dns_filter.c` | Setup mode answer |
| Select timeout | 400 ms | `main/dns_filter.c` | Loop wake interval |
| Tunnel bind retry | 2 s | `main/dns_filter.c` | Back-off after a failed bind to the tunnel address |
| Fallback upstream | `1.1.1.1` | `main/dns_filter.c` | Used if `up_dns` does not parse |
| Recent blocked list | 8 names x 48 chars | `main/status.h` | Dashboard "Recent" |
| Compiled blocklist | `SUFFIXES[]`, `EXTRA[]` | `main/blocklist.c` | See [blocklist.md](blocklist.md) |
| `CFG_CUSTOM_MAX` | 16 | `main/config_store.h` | Entries per custom list |
| `CFG_DOMAIN_MAX` | 63 | `main/config_store.h` | Characters per custom entry |
| DoH address table | 18 IPv4 addresses | `main/pkt_filter.c` (`RESOLVERS`) | Port 443/853 drops |
| DNS listen address | `192.168.4.1` | `main/dns_filter.c` | The DNS server socket is bound to the AP address only |
| DNS client subnet | `192.168.4.0/24` | `main/dns_filter.c` | Queries from other sources are ignored |

### WireGuard

| Constant | Value | File | Effect |
| --- | --- | --- | --- |
| Clock trust threshold | `1700000000` (2023-11-14) | `main/wg_link.c` | Clock later than this skips SNTP |
| SNTP server | `pool.ntp.org` | `main/wg_link.c` | |
| SNTP wait | 15 s | `main/wg_link.c` | |
| Time sync retry | 5 s | `main/wg_link.c` | |
| Handshake wait | 20 x 1 s | `main/wg_link.c` | Time allowed for the peer to come up |
| Retry delay after failure or timeout | 8 s | `main/wg_link.c` | |
| Listen port | 0 (random) | `main/wg_link.c` | Local UDP port |
| `netif_key` | `WIFI_STA_DEF` | `main/wg_link.c` | Underlying interface |
| Default port | 51820 | `main/config_store.c`, `main/wg_link.c` | |
| Health check interval | 5 s | `main/wg_link.c` (`HEALTH_POLL_MS`) | How often the peer's last sign of life is checked while the tunnel is up |
| Handshake timeout default and range | 180 s, 150 to 3600 s | `main/config_store.h` (`CFG_WG_STALE_*`) | See the `wg_stale` setting |
| Default keepalive | 25 s | `main/config_store.c`, `main/wg_link.c` | |
| `CFG_KEY_MAX` | 44 | `main/config_store.h` | Key length |
| `CFG_HOST_MAX` | 120 | `main/config_store.h` | Endpoint host length |

### Packet filter

| Constant | Value | File | Effect |
| --- | --- | --- | --- |
| Client subnet | `192.168.4.0/24` | `main/pkt_filter.h` (`PF_AP_NET_HOST`, `PF_AP_MASK_HOST`) | Inbound packets to it from the uplink or tunnel are dropped |
| Protected router ports | TCP 80, UDP 53 | `main/pkt_filter.c` (`pf_input_drop`) | Dropped when they arrive on the uplink or tunnel |
| Forward hook | `LWIP_HOOK_IP4_CANFORWARD` | `main/shrike_hooks.h`, `main/net_hooks.c` | Kill switch and DNS bypass filter |
| Input hook | `LWIP_HOOK_IP4_INPUT` | `main/shrike_hooks.h`, `main/net_hooks.c` | Inbound filter |

### Login

| Constant | Value | File | Effect |
| --- | --- | --- | --- |
| `AUTH_PASS_MIN` / `AUTH_PASS_MAX` | 8 / 64 bytes | `main/auth.h` | Admin password length |
| `AUTH_PBKDF2_ITERATIONS` | 2000 | `main/auth.h` | PBKDF2-HMAC-SHA256 rounds |
| Salt / hash length | 16 / 32 bytes | `main/auth.c` | |
| `AUTH_SESSIONS` | 4 | `main/auth.h` | Sessions kept at once. The oldest is replaced |
| `AUTH_SESSION_MS` | 12 h | `main/auth.h` | Session lifetime from login. Also the cookie `Max-Age` |
| `AUTH_TOKEN_HEX` | 64 | `main/auth.h` | Session token, 32 random bytes as hex |
| `RL_FREE_FAILS` | 5 | `main/auth_core.h` | Failed attempts per client before a lockout |
| `RL_BASE_LOCK_MS` / `RL_MAX_LOCK_MS` | 30 s / 15 min | `main/auth_core.h` | First lockout, doubled per further failure up to the maximum |
| `RL_FORGET_MS` | 1 h | `main/auth_core.h` | A quiet client is forgotten |
| `RL_SLOTS` | 8 | `main/auth_core.h` | Client addresses tracked |
| `RL_GLOBAL_MAX_FAILS` in `RL_GLOBAL_WINDOW_MS` | 20 in 60 s | `main/auth_core.h` | Router-wide lockout trigger |
| `RL_GLOBAL_LOCK_MS` | 60 s | `main/auth_core.h` | Router-wide lockout |
| Allowed `Origin` | `http://192.168.4.1` | `main/http_ui.c` (`ORIGIN`) | Other origins on `POST` get `403` |

### HTTP and dashboard

| Constant | Value | File | Effect |
| --- | --- | --- | --- |
| Port | 80 (`HTTPD_DEFAULT_CONFIG`) | `main/http_ui.c` | |
| URI matcher | wildcard | `main/http_ui.c` | `GET /*` catches all other paths |
| `max_uri_handlers` | 16 | `main/http_ui.c` | 14 are registered |
| `max_resp_headers` | 12 | `main/http_ui.c` | Room for the security headers and `Set-Cookie` |
| Server stack | 12288 bytes | `main/http_ui.c` | |
| `max_open_sockets` | 4 | `main/http_ui.c` | |
| `lru_purge_enable` | true | `main/http_ui.c` | Oldest connection is closed when a 5th arrives |
| Receive / send timeout | 10 s / 10 s | `main/http_ui.c` | |
| Body buffer | 4096 bytes | `main/http_ui.c` (`body_buf`) | Largest accepted body is 4095 bytes |
| Reboot delay | 800 ms | `main/http_ui.c` | Time between the response and the restart |
| Sleep delay | 200 ms | `main/http_ui.c` | Time between the response and deep sleep |
| Version string | `1.2.0` | `main/http_ui.c` | `version` in the status JSON |
| Pages | `portal.html`, `login.html`, `setup.html` | `main/` (embedded with `EMBED_FILES`) | Dashboard, login page, first-run setup page |
| Dashboard refresh | 4 s | `main/portal.html` | Status poll interval |

### Board

| Constant | Value | File | Effect |
| --- | --- | --- | --- |
| LED pin | GPIO21 | `main/app_main.c`, `main/http_ui.c` | |
| BOOT pin | GPIO0 | `main/app_main.c`, `main/http_ui.c` | Factory reset and wake |
| Button ignore window | 2 s | `main/app_main.c` | After boot |
| Factory reset hold | 50 x 100 ms | `main/app_main.c` | About 5 s |
| Heartbeat interval | 30 s | `main/app_main.c` | |
| `OLED_SCL` / `OLED_SDA` | GPIO6 / GPIO7 | `main/oled_status.c` | |
| OLED addresses | `0x3C`, then `0x3D` | `main/oled_status.c` | |
| OLED I2C clock | 400 kHz | `main/oled_status.c` | |
| OLED refresh | 1 s | `main/oled_status.c` | |

### Task stacks and priorities

See [Architecture: Tasks](architecture.md#tasks).

## Build configuration (sdkconfig.defaults)

| Option | Value | Effect |
| --- | --- | --- |
| `CONFIG_IDF_TARGET` | `"esp32s3"` | Build for the ESP32-S3 |
| `CONFIG_ESPTOOLPY_FLASHMODE_DIO` | `y` | Flash in DIO mode |
| `CONFIG_ESPTOOLPY_FLASHFREQ_80M` | `y` | Flash clock 80 MHz |
| `CONFIG_ESPTOOLPY_FLASHSIZE_4MB` | `y` | Image header declares 4 MB. See [Hardware: Flash size](hardware.md#flash-size) |
| `CONFIG_ESPTOOLPY_FLASHSIZE` | `"4MB"` | Same, as a string |
| `CONFIG_PARTITION_TABLE_CUSTOM` | `y` | Use a custom partition table |
| `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME` | `"partitions.csv"` | Its file |
| `CONFIG_PARTITION_TABLE_FILENAME` | `"partitions.csv"` | Same |
| `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240` | `y` | CPU at 240 MHz |
| `CONFIG_COMPILER_OPTIMIZATION_PERF` | `y` | Optimise for speed |
| `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG` | `y` | Console on the native USB port |
| `CONFIG_BOOTLOADER_LOG_LEVEL_WARN` | `y` | Quieter bootloader |
| `CONFIG_BOOTLOADER_LOG_LEVEL` | `2` | Same (warn) |
| `CONFIG_LOG_DEFAULT_LEVEL_INFO` | `y` | App logs at info |
| `CONFIG_ESP_MAIN_TASK_STACK_SIZE` | `8192` | `main` task stack |
| `CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE` | `4096` | Event loop task stack |
| `CONFIG_LWIP_L2_TO_L3_COPY` | `y` | Copy Wi-Fi frames into lwIP buffers, required for forwarding |
| `CONFIG_LWIP_IP_FORWARD` | `y` | IPv4 forwarding |
| `CONFIG_LWIP_IPV4_NAPT` | `y` | NAPT |
| `CONFIG_LWIP_IPV6` | `n` | No IPv6 |
| `CONFIG_LWIP_DNS_SUPPORT_MDNS_QUERIES` | `n` | No `.local` lookups in the lwIP resolver |
| `CONFIG_LWIP_TCP_MSS` | `1220` | TCP maximum segment size, leaves room for tunnel overhead |
| `CONFIG_LWIP_TCP_SND_BUF_DEFAULT` | `4880` | TCP send buffer |
| `CONFIG_LWIP_TCP_WND_DEFAULT` | `4880` | TCP receive window |
| `CONFIG_LWIP_MAX_SOCKETS` | `16` | Sockets |
| `CONFIG_LWIP_MAX_ACTIVE_TCP` | `12` | Active TCP PCBs |
| `CONFIG_LWIP_MAX_LISTENING_TCP` | `4` | Listening TCP PCBs |
| `CONFIG_LWIP_MAX_UDP_PCBS` | `16` | UDP PCBs |
| `CONFIG_LWIP_TCPIP_TASK_STACK_SIZE` | `4096` | `tcpip` task stack |
| `CONFIG_LWIP_DHCPS_MAX_STATION_NUM` | `8` | DHCP leases tracked |
| `CONFIG_LWIP_IRAM_OPTIMIZATION` | `y` | Hot lwIP paths in IRAM |
| `CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM` | `8` | Static RX buffers |
| `CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM` | `24` | Dynamic RX buffers |
| `CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER_NUM` | `24` | Dynamic TX buffers |
| `CONFIG_ESP_WIFI_TX_BA_WIN` | `16` | TX block-ack window |
| `CONFIG_ESP_WIFI_RX_BA_WIN` | `8` | RX block-ack window |
| `CONFIG_ESP_WIFI_IRAM_OPT` | `y` | Wi-Fi TX paths in IRAM |
| `CONFIG_ESP_WIFI_RX_IRAM_OPT` | `y` | Wi-Fi RX paths in IRAM |
| `CONFIG_ESP_WIFI_AMPDU_TX_ENABLED` | `y` | A-MPDU transmit |
| `CONFIG_ESP_WIFI_AMPDU_RX_ENABLED` | `y` | A-MPDU receive |
| `CONFIG_HTTPD_MAX_REQ_HDR_LEN` | `1024` | Largest HTTP header. Enough for the session cookie and Basic credentials |
| `CONFIG_HTTPD_MAX_URI_LEN` | `512` | Largest URI |

Buffer and window sizes are kept small because there is no PSRAM.

PBKDF2 for the admin password uses mbedTLS, which ESP-IDF builds with `MBEDTLS_PKCS5_C` enabled by default; no extra option is needed.

## Partition table

See [Building and flashing: Partition table](build-and-flash.md#partition-table).

## Component dependency

| File | Content |
| --- | --- |
| `main/idf_component.yml` | `idf: ">=5.5"`, `esp_wireguard` from `https://github.com/martin-ger/esp_wireguard_idf_5.5.x.git` |
| `dependencies.lock` | `esp_wireguard` at `02a24fad29365db09e0088df2f8c4414632fe35a`, ESP-IDF `5.5.1`, target `esp32s3` |

To update the WireGuard component, run `idf.py update-dependencies`, build, and commit the new `dependencies.lock`. The dead server check in `main/wg_link.c` reads the peer's `last_rx` and `curr_keypair` fields from the component's private header `src/wireguard.h` (added to the include path in `main/CMakeLists.txt`), so recheck those fields and run the host tests after an update.
