# Architecture

Cloakshrike is one ESP-IDF application (`project(shrike_vpn_router)`) with a single component, `main`. It uses FreeRTOS tasks, the ESP-IDF Wi-Fi driver, lwIP with IPv4 forwarding and NAPT enabled, `esp_http_server`, cJSON, NVS, mbedTLS (for PBKDF2), and the external `esp_wireguard` component.

## Source layout

| File | Responsibility |
| --- | --- |
| `main/app_main.c` | Boot sequence. LED, BOOT button and heartbeat tasks. |
| `main/config_store.c` / `.h` | The `app_config_t` settings struct, NVS load and save, factory reset, the `wg-quick` importer, custom domain lists, the per-name block decision. |
| `main/status.c` / `.h` | The `router_status_t` live state (station, tunnel, NAPT, client count, DNS counters, recent blocked names, kill switch and inbound drop counters, time since the peer was last heard), protected by a mutex. Counters updated from lwIP hooks use atomic adds. |
| `main/wifi_router.c` / `.h` | Netifs, AP and station configuration, DHCP server DNS offer, Wi-Fi and IP event handling, station reconnect timer, the forwarding gate (`wifi_router_apply_forwarding`, `wifi_router_forwarding_allowed`). |
| `main/dns_filter.c` / `.h` | The DNS server task on `192.168.4.1` UDP port 53. |
| `main/blocklist.c` / `.h` | The compiled suffix lists and the suffix matcher. |
| `main/net_hooks.c` | The lwIP hook functions: `shrike_can_forward` (every packet lwIP is about to forward) and `shrike_ip4_input` (every IPv4 packet received). They gather state and call `pkt_filter.c`. |
| `main/pkt_filter.c` / `.h` | Pure packet rules with no ESP-IDF dependency: the kill switch and DNS bypass rules (`pf_forward`), the inbound filter (`pf_input_drop`), and the resolver address table. Unit-tested on the host. |
| `main/shrike_hooks.h` | Defines `LWIP_HOOK_IP4_CANFORWARD` and `LWIP_HOOK_IP4_INPUT` so lwIP calls the two hook functions. |
| `main/form.c` / `.h` | `application/x-www-form-urlencoded` parsing: split on `&` and `=`, then decode. Unit-tested on the host. |
| `main/auth.c` / `.h` | Admin password (PBKDF2-HMAC-SHA256 in NVS), sessions, and the device side of the login rate limit. |
| `main/auth_core.c` / `.h` | Constant-time comparison and the failed-login rate limiter. No ESP-IDF dependency. Unit-tested on the host. |
| `main/wg_health.h` | The last-sign-of-life arithmetic for the WireGuard peer. Header-only, unit-tested on the host. |
| `main/wg_link.c` / `.h` | The WireGuard task: clock sync, init, connect, handshake wait, default route, dead server detection, teardown. |
| `main/http_ui.c` / `.h` | HTTP server, captive-portal responses, setup, login and session checks, the JSON/form API, security headers, reboot, deep sleep, reset. |
| `main/portal.html`, `main/login.html`, `main/setup.html` | The dashboard, login and first-run setup pages. Embedded into the app with `EMBED_FILES`. |
| `test/host/` | Host unit tests and `run.sh`. Not part of the firmware build. |
| `main/oled_status.c` / `.h` | Optional SSD1306 display. |
| `main/font8x8_basic.h` | 8x8 bitmap font for the OLED. |

## Boot order

![Boot order](images/boot.svg)

`app_main()` runs these steps in order. Any `ESP_ERROR_CHECK` failure aborts and restarts the chip.

1. `shrike_filter_keep()`. This function is empty. Calling it forces the linker to keep `net_hooks.c`, which contains `shrike_can_forward` and `shrike_ip4_input`. lwIP references those symbols, but lwIP is linked as a separate library, so without a reference from the app the object could be left out and the link would fail with `undefined reference to shrike_can_forward`.
2. `nvs_flash_init()`. If it returns `ESP_ERR_NVS_NO_FREE_PAGES` or `ESP_ERR_NVS_NEW_VERSION_FOUND`, the NVS partition is erased and initialised again. Any other error aborts. A normal boot never erases settings.
3. `config_load()`: defaults first, then every key found in NVS namespace `shrike` overrides its default.
4. `auth_init()`: creates the auth mutex, clears sessions and the rate limiter, and loads the admin password salt and hash from NVS. With none stored it logs `no admin password yet, first-run setup required`.
5. `status_init()`: creates the status mutex and zeroes all counters. The station IP reads `-`.
6. `esp_netif_init()` and `esp_event_loop_create_default()`.
7. `wifi_router_start()`: netifs, DHCP, AP and station config, Wi-Fi start.
8. `dns_filter_start()`: task `dns`.
9. `http_ui_start()`: HTTP server on port 80.
10. `wg_link_start()`: task `wg`, which sleeps until the station has an IP.
11. `oled_start()`: probes the display, starts task `oled` only if a panel answers.
12. Tasks `led`, `btn` and `beat`.
13. Log lines `ShrikeFi VPN router ready`, the join hint, and the BOOT hint.

## Tasks

| Task | Stack (bytes) | Priority | Created in | Job |
| --- | --- | --- | --- | --- |
| `main` | 8192 (`CONFIG_ESP_MAIN_TASK_STACK_SIZE`) | IDF default | ESP-IDF | Runs `app_main`, then exits |
| `dns` | 7168 | 5 | `dns_filter.c` | DNS server and forwarder |
| `httpd` | 12288 | IDF default | `http_ui.c` | Dashboard and API |
| `wg` | 8192 | 4 | `wg_link.c` | WireGuard state machine |
| `led` | 2048 | 3 | `app_main.c` | Status LED |
| `btn` | 3072 | 3 | `app_main.c` | Factory reset button |
| `oled` | 3072 | 2 | `oled_status.c` | Display refresh, only if a panel is present |
| `beat` | 3072 | 2 | `app_main.c` | Heartbeat log every 30 s |
| `reboot` | 2048 | 5 | `http_ui.c` | Short-lived. Waits 800 ms, then `esp_restart()` |
| `tcpip` | 4096 (`CONFIG_LWIP_TCPIP_TASK_STACK_SIZE`) | IDF default | lwIP | IP stack. Runs the forward and input hooks |
| event loop | 4096 (`CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE`) | IDF default | ESP-IDF | Runs the Wi-Fi and IP event handlers |

Free heap after a quiet boot with the station up and the tunnel down is around 200 KB. It moves with the number of clients, open connections and whether the OLED task exists. The heartbeat prints it every 30 seconds. A value that keeps falling while the router is idle indicates a leak. A dip while clients load pages that recovers afterwards is lwIP buffering.

## Shared state

There are two global structures.

**Configuration** (`app_config_t` in `config_store.c`). `config_get()` returns a pointer to the live copy. HTTP handlers copy it onto their own stack, edit the copy, and call `config_update()`, which swaps the live struct under a mutex and then writes every field to NVS. `config_custom_add()` and `config_custom_clear()` edit the live lists under the mutex and save a copy. `config_domain_blocked()` holds the mutex while it checks the custom lists. `config_block_enabled()` is a plain `bool` read without the mutex, because it is called from the lwIP thread (see the forward hook below).

**Status** (`router_status_t` in `status.c`). Every setter and `status_get()` take a mutex. `status_get()` copies the whole struct out. The one exception is `status_note_bypass()`, which increments `dns_bypass` with a relaxed atomic add so the lwIP hook never blocks on a mutex. When the station loses its IP (`status_set_sta(..., got_ip=false, ...)`), the status also marks the tunnel and NAPT as down.

## Wi-Fi

`wifi_router_start()` does the following:

1. Creates the default station and AP netifs and sets both hostnames to `shrike-fi`.
2. Configures the AP address and DHCP server (below) while the DHCP server is stopped, then starts it.
3. Initialises Wi-Fi, registers handlers for all `WIFI_EVENT`s and for `IP_EVENT_STA_GOT_IP` / `IP_EVENT_STA_LOST_IP`.
4. Builds the AP config: SSID from `ap_ssid`, channel 6, max 4 stations, PMF capable but not required. If `ap_pass` is at least 8 characters, auth is WPA2-PSK with that password. Otherwise the AP is open and the log says `AP password missing or short, AP is open`.
5. If `sta_ssid` is set, builds the station config: SSID and password, auth threshold WPA2-PSK when a password is set or open when it is empty, PMF capable not required, SAE PWE "both" (hunt-and-peck and hash-to-element), all-channel scan, connect to the strongest matching AP.
6. Sets mode `WIFI_MODE_APSTA`, applies both configs (the station config only if an SSID is saved), starts Wi-Fi, disables power save (`WIFI_PS_NONE`), sets 802.11 b/g/n on both interfaces.
7. Creates the one-shot `sta_retry` timer.

The AP always runs, from the first boot. The station only connects when an uplink SSID is saved.

### Single channel

In AP+STA mode the radio can only be on one channel. The AP starts on channel 6. When the station associates to an uplink on another channel, the AP moves to that channel. Clients may drop briefly at that moment and reconnect.

### Station events and reconnect

| Event | Action |
| --- | --- |
| `WIFI_EVENT_STA_START` | `esp_wifi_connect()` if an uplink SSID is saved |
| `WIFI_EVENT_STA_CONNECTED` | Reset the retry counter, read RSSI and channel, log `upstream channel <n> rssi <dBm>`, mark associated |
| `IP_EVENT_STA_GOT_IP` | Log `upstream IP <ip> gateway <gw>`, mark the station up with its IP, wake the WireGuard task, re-evaluate NAPT |
| `IP_EVENT_STA_LOST_IP` | Mark no IP, tell the WireGuard task the uplink is down, re-evaluate NAPT |
| `WIFI_EVENT_STA_DISCONNECTED` | Log `upstream disconnected, reason <code>`, mark down, tell the WireGuard task, re-evaluate NAPT, schedule a reconnect |
| `WIFI_EVENT_AP_STACONNECTED` | Increment the client count, log `client joined, aid <n>, clients <n>` |
| `WIFI_EVENT_AP_STADISCONNECTED` | Decrement the client count (never below 0) |
| `WIFI_EVENT_AP_START` | Log `AP up, dashboard http://192.168.4.1/` |

Reconnect delay after a disconnect is `(2 * attempt + 1)` seconds for attempts 0 to 5 (1, 3, 5, 7, 9, 11 s) and 15 seconds from then on. The attempt counter stops at 30. A successful association resets it to 0.

## DHCP and the DNS offer

The AP netif is `192.168.4.1/24` and is also the gateway. The DHCP server hands out addresses in that subnet (the lwIP DHCP server tracks up to 8 leases, `CONFIG_LWIP_DHCPS_MAX_STATION_NUM=8`, while the AP admits at most 4 stations).

On ESP-IDF 5.5, the DNS server address a DHCP server netif offers is the one stored with `esp_netif_set_dns_info()` on that netif. `ESP_NETIF_DOMAIN_NAME_SERVER` is only a flag that turns the offer on. `configure_ap_dhcp()` sets the DNS address to `192.168.4.1`, sets the offer flag, and then starts the server. Every DHCP client therefore uses the router as its only DNS server.

## NAT and forwarding

![Client packet decision](images/packet-path.svg)

lwIP is built with `CONFIG_LWIP_IP_FORWARD=y`, `CONFIG_LWIP_IPV4_NAPT=y` and `CONFIG_LWIP_L2_TO_L3_COPY=y`. NAPT is attached to the AP address `192.168.4.1`. The only function that turns forwarding and NAPT on or off is `wifi_router_apply_forwarding()`:

```
allow = station has an IPv4 address
        AND ( WireGuard config is not ready
              OR the WireGuard peer is up
              OR the kill switch is off )
```

"WireGuard config is ready" means `config_wg_ready()`: tunnel enabled, and private key, peer public key, endpoint and address all non-empty.

The function holds a mutex so two callers cannot interleave, and applies the result in an order that leaves no gap:

1. If `allow` is false, it first clears the atomic flag that `wifi_router_forwarding_allowed()` returns. From that instant the forward hook drops every forwarded packet.
2. If `allow` differs from the last applied value, it calls `ip_napt_enable(192.168.4.1, allow)`, stores the new value and logs `NAPT on` or `NAPT off`.
3. If `allow` is true, it sets the flag only after NAPT is on, so no packet is forwarded without translation.

It always writes the result into the status (`napt` in the status JSON). It is called on every station IP change, every WireGuard state change (including a peer declared dead), and whenever `/api/options` is saved, so a kill switch toggle takes effect immediately.

When the tunnel is up, `esp_wireguard_set_default()` has made the WireGuard netif the default route, so client packets are NATed to the tunnel address and encrypted. The VPN server only ever sees the router's tunnel address, never `192.168.4.x`.

TCP is tuned for the small RAM and for tunnelled paths: MSS 1220, send buffer and window 4880 bytes. Socket counts are capped: 16 sockets, 12 active TCP, 4 listening TCP, 16 UDP PCBs.

## The lwIP hooks

ESP-IDF 5.5 uses `LWIP_HOOK_FILENAME` for its own hooks header, so an application adds hooks through `ESP_IDF_LWIP_HOOK_FILENAME`. `main/CMakeLists.txt` sets `ESP_IDF_LWIP_HOOK_FILENAME="shrike_hooks.h"` and adds `main/` to the include path of the lwIP library only. `shrike_hooks.h` defines:

```c
#define LWIP_HOOK_IP4_CANFORWARD(pkt, dest_addr) shrike_can_forward((pkt), (dest_addr))
#define LWIP_HOOK_IP4_INPUT(pbuf, input_netif) shrike_ip4_input((pbuf), (input_netif))
```

ESP-IDF defines neither of these itself, so there is no conflict with its own hooks. Both functions are in `main/net_hooks.c` and run on the `tcpip` thread, so they must not block: they read atomic flags and settings without locks and count drops with atomic adds. The decisions themselves are in `main/pkt_filter.c`, which has no ESP-IDF dependency and is unit-tested on the host.

### Forward hook

lwIP calls `LWIP_HOOK_IP4_CANFORWARD` before it forwards any IPv4 packet that is not addressed to the router itself, in both directions (client to uplink and reply to client). Return values follow lwIP: `1` forward, `0` drop, `-1` let lwIP decide. `shrike_can_forward` only ever returns `0` or `-1`:

1. If `wifi_router_forwarding_allowed()` is false, drop. This is the kill switch, and also covers "no uplink". Counted in `fwd_killed`.
2. Otherwise, if blocking is enabled, drop DNS bypass traffic as described in [Privacy features](privacy-features.md#blocking-dns-bypass-doh-dot-and-hardcoded-resolvers). Counted in `dns_bypass`.
3. Otherwise `-1`.

Packets the router itself sends (its own DNS forwarding, the WireGuard UDP traffic, SNTP) are not forwarded packets and never pass this hook.

### Input hook

lwIP calls `LWIP_HOOK_IP4_INPUT` for every IPv4 packet it receives, after the version check and before header checksums, NAT translation, forwarding or delivery to a socket. A non-zero return means the hook consumed the packet; `shrike_ip4_input` then frees the buffer.

The interface is identified by its address: packets on the netif whose address is `192.168.4.1` (the SoftAP), or on lwIP's loopback, pass untouched. On every other netif (station uplink, WireGuard) the packet is dropped if it is addressed to `192.168.4.0/24`, or to TCP port 80 or UDP port 53. Because the hook runs before `ip_napt_recv()`, NAT replies still carry the router's own address as destination and pass. Counted in `inbound_dropped`. Details in [Privacy features: Inbound filter](privacy-features.md#inbound-filter-nothing-upstream-reaches-the-clients).

## DNS server

![DNS question](images/dns-decision.svg)

The `dns` task opens two UDP sockets:

- the listen socket, bound to `192.168.4.1:53` with `SO_REUSEADDR`, non-blocking. It is not reachable from the uplink or the tunnel;
- the upstream socket, bound to an ephemeral port on either the WireGuard tunnel address (when the peer is up and `wg_address` parses) or `INADDR_ANY`.

The loop waits on both with `select()` and a 400 ms timeout.

**Upstream socket rebinding.** Every loop iteration computes the wanted source address. If it differs from the bound one, the upstream socket is closed and reopened. If binding to the tunnel address fails, the socket is bound to `INADDR_ANY` and the next attempt to bind the tunnel address waits 2 seconds. The log says `upstream DNS source tunnel` or `upstream DNS source uplink` each time it rebinds. If even the fallback socket cannot be opened, it logs `upstream socket failed` and retries after 1 second.

**Reading a query.** Datagrams up to 512 bytes are read. Anything shorter than 12 bytes, with the QR bit set, or from a source outside `192.168.4.0/24`, is ignored. The QNAME is decoded from offset 12, lowercased, with label-length checks and at most 8 compression jumps. Names are kept up to 255 characters. The two bytes after the name are the query type. A packet whose question runs past the end is ignored.

**Deciding.** See [Privacy features](privacy-features.md#dns-sinkhole) for the order of checks. The result is one of hijack, sinkhole, or forward.

**Answering locally.** Hijack and sinkhole answers are built by copying the header and question, setting the flags to `0x8180` (response, recursion desired, recursion available, NOERROR), and either adding one answer record or none:

| Case | Type A (1) | Type AAAA (28) | Any other type |
| --- | --- | --- | --- |
| Hijack | `192.168.4.1`, TTL 300 | no answer, NOERROR | no answer, NOERROR |
| Sinkhole | `0.0.0.0`, TTL 300 | `::`, TTL 300 | no answer, NOERROR |

The answer uses a compression pointer to offset 12. Authority and additional counts are set to 0, so an EDNS option in the query is not echoed.

**Forwarding.** The query is sent unchanged to `upstream_dns` port 53 from the upstream socket (if `upstream_dns` does not parse, `1.1.1.1` is used). The router remembers `(DNS id, client address, client port)` in one of 8 pending slots for 3 seconds. When all 8 are in use, the slot that expires first is overwritten. Replies are only accepted on the upstream socket, matched by DNS id, and sent back to the client unchanged from the listen socket. Expired slots are cleared when a reply is matched.

**Counters.** Every handled query increments `dns_queries`. A sinkhole increments `dns_blocked` and pushes the name onto an 8-entry recent list (48 characters per entry, newest first). A successful forward increments `dns_forwarded`. A failed `sendto` increments `dns_failed`. Hijack answers count as queries only.

## WireGuard task

![WireGuard bring-up](images/wireguard.svg)

`wg_link_start()` creates an event group with two bits, `STA_UP` and `STA_DOWN`, and the `wg` task. `wg_link_notify_sta()` is called from the IP and Wi-Fi event handlers and sets one bit while clearing the other.

The task loops:

1. Wait for `STA_UP` (and clear it).
2. If `config_wg_ready()` is false: set the status error to `incomplete WireGuard config` if the tunnel is enabled (empty otherwise), re-evaluate NAPT, go back to 1. Plain NAT works in this state.
3. If an earlier init left the component in a state where it cannot be cleaned up (`s_broken`): set `tunnel init failed, reboot`, re-evaluate NAPT, go back to 1. The tunnel will not be attempted again until the board restarts.
4. Make sure the clock is valid. If `time()` is past `1700000000` (14 November 2023) it is trusted. Otherwise SNTP is started once against `pool.ntp.org` and the task waits up to 15 seconds for a sync. On failure: error `time sync failed`, re-evaluate NAPT, wait 5 seconds, and retry if the station still has an IP. WireGuard handshakes carry timestamps, so a clock at 1970 cannot work.
5. Build the component config: private key, peer public key, optional preshared key, endpoint host and port (51820 if 0), local listen port 0 (random), keepalive (25 if 0), `allowed_ip` and `allowed_ip_mask` set to the local tunnel address and mask, `netif_key` `WIFI_STA_DEF`. Then `esp_wireguard_init()` and `esp_wireguard_connect()`. Both happen while the default route is still the station, so the endpoint lookup and the handshake leave through the uplink.
6. If either call fails: log `connect failed: <err>`. If the component created its netif, disconnect it. If it did not (`ctx.netif` is NULL), set `s_broken`, because the component must not be initialised twice and cannot be cleaned up safely. Error `handshake failed`, re-evaluate NAPT, wait 8 seconds, retry if not broken and the station has an IP.
7. Poll `esp_wireguardif_peer_is_up()` once a second for up to 20 seconds, stopping early if `STA_DOWN` is set. If the peer does not come up: log `peer did not come up`, disconnect, error `handshake timeout`, re-evaluate NAPT, wait 8 seconds, retry if the station has an IP.
8. Peer up: `esp_wireguard_set_default()` makes the tunnel the default route, status `wg_up` true with no error, NAPT is re-evaluated (and turns on), log `tunnel up via <endpoint>:<port>`.
9. Health loop. Every 5 seconds (or at once when `STA_DOWN` is set), the task computes how long ago the peer was last heard from: the newer of the peer's `last_rx` timestamp and the creation time of its current keypair, read from the `esp_wireguard` private structures (`struct wireguard_device` behind `netif->state`). The age goes into the status as `wg_age`.
   - `STA_DOWN`: disconnect, error `upstream down`, re-evaluate forwarding, go back to 1.
   - Age above the handshake timeout (`wg_stale`, default 180 s), no valid session keys, or nothing heard at all: log `peer silent for <n>s (limit <t>s), tunnel down`, set the status to down with error `peer not responding` (so the kill switch drops forwarded traffic at once), re-evaluate forwarding, disconnect (which restores the station as the default route), wait 8 seconds, and retry if the station still has an IP.

There is one tunnel and one peer. There is no policy routing and no split tunnelling. Why the default timeout is 180 seconds is explained in [Privacy features: Dead server detection](privacy-features.md#dead-server-detection).

## HTTP server

`http_ui_start()` starts `esp_http_server` with the wildcard URI matcher, up to 16 handlers (14 used), up to 12 response headers, a 12288-byte stack, at most 4 open sockets with LRU purge, and 10-second receive and send timeouts. Header and URI length limits come from `sdkconfig.defaults` (1024 and 512 bytes). One shared 4096-byte buffer holds request bodies; the server runs one handler at a time.

Routes are registered in this order: `GET /api/status`, then twelve `POST /api/...` routes (`setup`, `login`, `logout`, `admin`, `wifi`, `ap`, `wg`, `options`, `custom`, `reboot`, `sleep`, `reset`), then `GET /*` for the pages and captive-portal answers. See [HTTP API](http-api.md).

Every handler first checks that the peer address is in `192.168.4.0/24`. Protected handlers then call `require_auth()`: the `Origin` check on `POST`, then "is an admin password set", then the session cookie, then HTTP Basic credentials with the rate limit. Form bodies are parsed with `form_get()` from `main/form.c`; JSON bodies with cJSON. The status JSON is built with cJSON, which escapes all strings.

Settings that change Wi-Fi or the tunnel (`/api/wifi`, `/api/ap`, `/api/wg`), plus `/api/reboot` and `/api/reset`, send their response first and then start the `reboot` task, which restarts the chip 800 ms later. `/api/options` and `/api/custom` apply live.

## Persistent storage

Settings, including the admin password salt and hash, are in the NVS namespace `shrike` on the `nvs` partition. See [Configuration](configuration.md#runtime-settings-nvs) for every key. Factory reset erases that namespace only and clears the sessions in RAM. The `phy_init` partition (RF calibration) is left alone.

## Heartbeat

Every 30 seconds the `beat` task logs one line:

```
sta <up|down|setup> ip <station ip or -> wg <up|down> napt <on|off> clients <n> dns <blocked>/<queries> heap <free bytes>
```

`setup` means no uplink SSID is saved. The heartbeat never prints keys or passwords.
