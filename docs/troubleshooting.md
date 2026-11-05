# Troubleshooting

Start with two things: the LED pattern ([Usage: Reading the LED](usage.md#reading-the-led)) and, if you have a USB cable, the serial log (`idf.py -p PORT monitor`). The heartbeat line every 30 seconds shows uplink, tunnel, NAT, clients, DNS counts and free heap.

## Joining the router

| Symptom | Likely cause | Fix |
| --- | --- | --- |
| Network `ShrikeFi` not visible | Board not powered, still booting, in deep sleep, or the AP name was changed | Check the LED. Press BOOT to wake from sleep. Look for your custom name. Hold BOOT 5 s to return to defaults |
| Phone will not join | Wrong password, or the phone remembers an old password or security type for that name | Forget the network on the phone and join again |
| Network shows as open | Hotspot password empty or shorter than 8. Log: `AP password missing or short, AP is open` | Set a password of 8 or more characters |
| A fifth device cannot join | The AP allows 4 clients | Disconnect a device |
| Devices drop for a moment after the router connects to the uplink | The AP moved to the uplink's channel (one radio, one channel) | Expected. They reconnect |

## Setup and dashboard

| Symptom | Likely cause | Fix |
| --- | --- | --- |
| No sign-in page appears | Uplink already saved, so probes get "online" answers. Or the phone's own private DNS is on | Open `http://192.168.4.1/` directly. Use `http://`, not `https://` |
| Dashboard does not load | Device is on another network, or uses a VPN app of its own | Join the router's AP, pause the device's VPN app |
| `Status will appear when this page is loaded from the router.` | The page was opened from a cache or saved copy | Reload `http://192.168.4.1/` while connected to the router |
| A form shows a one-line error page | Validation failed. The message says why | Go back and correct the field. See [HTTP API](http-api.md) |
| Saved password with `&`, `=`, `+` or `%` does not work | Fixed in 1.2.0: form bodies are now split before decoding. On older firmware, values were cut at `&` | Update the firmware and save the password again |
| SSID or password with non-ASCII letters rejected as too long | Limits are in bytes. A non-ASCII letter takes 2 to 4 bytes | Shorten it so the UTF-8 form fits 32 bytes (SSID) or 63 bytes (password) |
| Setup page appears when you expected a login | No admin password is stored: a new board, or a factory reset | Choose an admin password now. Anyone on the hotspot could otherwise choose it first |
| Login page appears after every reboot | Sessions are kept in RAM only | Expected. Log in again |
| `Wrong password. Go back and try again.` | Admin password typed wrong. It is case-sensitive | Retry. After 5 failures the router makes you wait |
| `Too many failed attempts. Wait and try again.` (HTTP `429`) | Lockout after 5 wrong admin passwords from this device, or 20 from all devices in a minute | Wait. The first lockout is 30 seconds and doubles with each further failure, up to 15 minutes. A reboot also clears it |
| Forgot the admin password | | Hold BOOT for 5 seconds while running. This erases every setting, including the admin password |
| `cross-site request refused` (HTTP `403`) on save | The page was loaded under a name other than `192.168.4.1`, or another site tried to post to the router | Open `http://192.168.4.1/` and try again |
| `dashboard is only reachable from the hotspot` (HTTP `403`) | The request came from outside `192.168.4.0/24`, for example through a VPN app on the device | Join the router's hotspot and pause the device's own VPN app |
| Dashboard not reachable at the router's uplink address from another machine on the hotel network | By design. Port 80 and 53 on the uplink are dropped | Use a device on the hotspot |
| `curl` gets `401 login required` | No credentials sent | Use `-u admin:<password>`, or log in with `/api/login` and a cookie jar. See [HTTP API: Authentication](http-api.md#authentication) |

## Uplink

| Symptom / log | Likely cause | Fix |
| --- | --- | --- |
| LED short flash, `upstream disconnected, reason <n>` repeating | Wrong SSID or password, 5 GHz-only network, out of range, or a network that needs an enterprise (802.1X) login | Check spelling and password. Use a 2.4 GHz network. Enterprise logins are not supported; the uplink takes an SSID and a passphrase only |
| LED fast blink, never solid | Associated but no DHCP lease | Move closer, check the network is not MAC-filtered, reboot |
| `Uplink ... joining` on the dashboard | Same as above | Same |
| Uplink gets an address in `192.168.4.x` and nothing loads | The uplink network uses the same subnet as the router's hotspot. The router cannot route between two networks with the same addresses, and the inbound filter drops everything the uplink sends to `192.168.4.0/24` | Use a different uplink, or change that network's subnet. The hotspot subnet is fixed in the firmware |
| Uplink connects, but nothing loads, no tunnel configured | The venue has a sign-in page | See [Usage: sign-in pages](usage.md#hotel-airport-and-cafe-sign-in-pages) |

## Internet through the router

| Symptom | Likely cause | Fix |
| --- | --- | --- |
| `NAT off` with uplink up | Tunnel configured and down, kill switch on. `packets held` counts what was dropped | Fix the tunnel, or turn the kill switch off temporarily |
| A device on the hotel network cannot reach a device behind the router | By design. The inbound filter drops packets from the uplink addressed to `192.168.4.0/24`; `Inbound from uplink dropped` counts them | Not supported. The router does not offer port forwarding |
| Sites do not load, `dns ... failed` count rising | Upstream resolver unreachable | Set **Upstream DNS** to `1.1.1.1` or another reachable resolver |
| A site you need is broken | One of its hosts is on the blocklist. Look at `Recent` on the dashboard | Add that name (or `*.domain`) to the allow list. Allow beats everything |
| An ad still shows | The ad host is not on the compiled list, or the app uses its own resolver on an address outside the table | Add the host to the custom block list |
| An app that uses its own DNS fails | It sends DNS to an external server, which the bypass filter drops while blocking is on | Expected. The app should fall back to system DNS. If not, switch blocking off to confirm, then decide |
| Allow-listed name still blocked on a device | The device cached the sinkhole answer (TTL 300 s) | Wait 5 minutes or toggle Wi-Fi on the device |
| Phone says "connected, no internet" with a private-DNS setting | Android Private DNS or iOS encrypted DNS profile is pointed at a DoH/DoT server that the router blocks | Set the device's private DNS to automatic/off |
| Slow speeds | Single 2.4 GHz radio shared between AP and uplink, plus WireGuard encryption | See [Throughput](../README.md#throughput). Pick a less busy uplink channel or move closer |

## WireGuard

| Dashboard note / log | Likely cause | Fix |
| --- | --- | --- |
| `incomplete WireGuard config` | Enabled without a key, endpoint or address | Paste the full config again |
| VPN shows `off` after saving | The **Tunnel on** box was unchecked | Paste again with the box checked |
| `time sync failed`, log `clock not synced` | `pool.ntp.org` unreachable through the uplink in 15 s (often a venue sign-in page) | Complete the venue page with the kill switch off. It retries every 5 s |
| `handshake failed`, log `connect failed: <err>` | `esp_wireguard_init` or `esp_wireguard_connect` returned an error; the log names it | Check `Endpoint`, the keys, and that the uplink has internet access. It retries after 8 s |
| `tunnel init failed, reboot` | A failed init left the component in a state that cannot be cleaned up | Reboot. If it returns, check the endpoint, keys and clock |
| `handshake timeout`, log `peer did not come up` | No reply from the server in 20 s: wrong public key, router key not added on the server, UDP blocked by the venue, server down, wrong port | Check `wg show` on the server, the server firewall, and try another network. Retries every 8 s |
| `peer not responding`, log `peer silent for <n>s (limit <t>s), tunnel down` | The VPN server stopped answering handshakes for longer than the handshake timeout: server down, its address changed, or the path to it is blocked | The router reconnects every 8 seconds by itself. Check the server. With the kill switch on, clients stay offline until it is back |
| Tunnel keeps dropping with `peer not responding` although the server works | Handshake timeout set too low for a slow or lossy path | Raise **VPN handshake timeout** (default 180 s) |
| `VPN last heard` keeps climbing past 150 s while `VPN up` | The server is not answering rekeys | Expect `peer not responding` at the timeout. Check the server |
| VPN up but names do not resolve | Upstream is a tunnel-only resolver (for example Proton `10.2.0.1`) that is not answering | Set **Upstream DNS** to `1.1.1.1` |
| Import error `PrivateKey must be a 44-character WireGuard key` | Missing or truncated key, often an old Proton download | Generate a new file |
| Import error `Endpoint must be host:port (IPv4 or hostname)` | IPv6 endpoint or extra colons | Use a hostname or IPv4 endpoint |
| Import error `Address must be an IPv4 CIDR, ...` | Only an IPv6 address in `Address` | Add the IPv4 tunnel address |

## Build and flash

| Symptom | Likely cause | Fix |
| --- | --- | --- |
| `idf.py` fails inside `esp-idf-kconfig` on Windows | `python` on `PATH` is a version without the `windows-curses` wheel | Install Python 3.12 and put it first, or use `scripts/flash.ps1` |
| `ESP-IDF v5.5.1 is not at ...` from the script | ESP-IDF not at `%USERPROFILE%\esp\esp-idf` | Install it there, or use `idf.py` directly |
| `undefined reference to shrike_can_forward` or `shrike_ip4_input` | `shrike_filter_keep()` call removed, or `net_hooks.c` or `pkt_filter.c` removed from `SRCS` | Restore them |
| `wireguard.h: No such file or directory` in `wg_link.c` | The `esp_wireguard` include line in `main/CMakeLists.txt` was removed, or the component moved its sources | Restore it. See [Building and flashing: The esp_wireguard private header](build-and-flash.md#the-esp_wireguard-private-header) |
| `cmake must be available on the PATH` | ESP-IDF tools installed without CMake | In the ESP-IDF directory, run `python tools/idf_tools.py install cmake ninja`, then `. ./export.sh` again |
| `managed_components` errors | No network or git during the first build | Retry with internet access |
| Port not found | Charge-only cable, or the wrong USB-C port | Use a data cable on the native USB port (VID `303A`) |
| Bootloader says the detected flash size is larger than the image header | The chip has more than the 4 MB the build declares (for example an 8 MB ESP32-S3FN8) | Harmless. The firmware uses 4 MB. See [Hardware: Flash size](hardware.md#flash-size) |
| Flash fails or the image does not fit | The chip has less than 4 MB | This firmware needs at least `0x310000` bytes of flash |
| Brownout reset in the log | Weak USB supply or long cable | Short cable, a port that supplies more current |

## Other

| Symptom | Likely cause | Fix |
| --- | --- | --- |
| OLED blank, log `no SSD1306 on Qwiic, display disabled` | No panel, wrong address, or connected after boot | Connect it before power-on. Addresses `0x3C` and `0x3D` are probed |
| Board resets to defaults unexpectedly, setup page shown again | BOOT held for 5 s, or the dashboard reset was pressed | Set the admin password again |
| Board does not respond after **Deep sleep** | It is asleep | Press BOOT |
| Free heap in the heartbeat keeps falling while idle | Leak | Note the firmware state and report it with the log |
