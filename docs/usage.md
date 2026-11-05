# Usage

![First hour](images/first-boot.svg)

## First boot

1. Flash the firmware ([Building and flashing](build-and-flash.md)). Power the board from USB-C.
2. On your phone or laptop, join the Wi-Fi network **ShrikeFi** with the password **shrikevpn**.
3. Most phones show a sign-in page by themselves. If not, open `http://192.168.4.1/` in a browser. While no uplink is saved, every name resolves to the router, so any `http://` address you type also lands on the router.
4. **Choose the admin password.** The first page is **First-run setup**. Type an admin password of 8 to 64 characters twice and press **Save password**. There is no default admin password: until this step is done, whoever opens the page first chooses it, so do it straight away. The router stores only a salted hash of it, and your browser is logged in.
5. In **Upstream Wi-Fi**, type the name and password of the 2.4 GHz network you want to use (leave the password empty for an open network) and press **Save uplink**. The router reboots after about a second.
6. Rejoin **ShrikeFi** if your device dropped. When the LED goes solid, the router has an address on the uplink. The status shows `NAT on` and you can browse. Ad and tracker blocking is already active. Your login survives only until a reboot, so the dashboard now asks for the admin password; see [Logging in](#logging-in).
7. Optional: paste a WireGuard config into **WireGuard**, keep **Tunnel on** checked, and press **Save tunnel**. After the reboot and the handshake, the LED double-blinks and the status shows `VPN up`. See [WireGuard](wireguard.md).
8. In **This hotspot**, set your own network name and a password of at least 8 characters. The hotspot password protects the radio link, including the admin password and session cookie, which cross it over plain HTTP.

The setup page only appears while no admin password is stored. After a factory reset it appears again.

5 GHz-only networks cannot be used as the uplink. The radio is 2.4 GHz only.

## Logging in

Opening `http://192.168.4.1/` without a valid login shows the **Log in** page. Enter the admin password and press **Log in**.

- A login lasts 12 hours, or until you press **Log out**, the router reboots, the admin password is changed, or a factory reset. The router remembers up to 4 logged-in browsers; a fifth login signs out the oldest.
- A wrong password shows `Wrong password. Go back and try again.` After 5 wrong attempts from the same device, the router refuses further attempts for 30 seconds, then 1 minute, 2 minutes and so on up to 15 minutes, with `Too many failed attempts. Wait and try again.` A correct login resets the count. 20 wrong attempts in a minute from any devices lock everyone out for a minute.
- Use the address `http://192.168.4.1/` exactly. Saves made from a page loaded under another name are refused as cross-site requests.
- The dashboard and API only answer devices on the hotspot. They cannot be reached from the hotel or cafe network, or through the tunnel.

**Forgot the admin password?** Hold BOOT for about 5 seconds while the router is running. This is a full factory reset: it erases the uplink, the hotspot settings, the WireGuard config and the admin password, and the next visit shows the setup page.

## The dashboard

The dashboard is one page served at `http://192.168.4.1/` from inside the firmware. It works on any phone browser and needs no internet access. The status block refreshes every 4 seconds from `GET /api/status`. If the login expires while the page is open, the page reloads and shows the login page.

### Status block

| Line | Meaning |
| --- | --- |
| `Version 1.2.0` | Firmware version |
| `Hotspot <name> (locked\|open)  192.168.4.1` | Your AP name. `locked` means it has a WPA2 password |
| `Uplink <ssid>  <ip>  <rssi> dBm` | Uplink network, its address and signal. `joining` while associated without an IP. `(not set)` in setup mode |
| `Clients <n>   NAT on\|off` | Connected devices, and whether client traffic is being forwarded |
| `VPN up\|down\|off  <endpoint>:<port>` | `off` means the tunnel is disabled. `down` means enabled but not up |
| `VPN note <message>` | Last tunnel error, if any. `peer not responding` means the VPN server went silent for longer than the handshake timeout. See [WireGuard](wireguard.md#how-the-tunnel-comes-up) |
| `VPN last heard <n> s ago  timeout <t> s` | Shown while the tunnel is up. Seconds since the VPN server last answered (a packet or a handshake), and the handshake timeout. Normally stays under about 150 seconds |
| `DNS block on\|off  <blocked> blocked / <queries> queries` | Blocklist state and counters since boot |
| `Recent <names>` | Last 8 blocked names, newest first |
| `Forwarded <n>  failed <n>  DoH dropped <n>  rules <n>` | Forwarded queries, forwarding errors, DNS bypass packets dropped, compiled rule count |
| `Kill switch on\|off  <n> packets held  time synced\|not synced` | Kill switch, how many forwarded packets were dropped because forwarding was off, and whether the clock was set for WireGuard |
| `Inbound from uplink dropped <n>` | Packets from the uplink or tunnel aimed at your devices or at the router's dashboard and DNS ports, dropped by the inbound filter |
| `Free heap <bytes>  OLED ok` | Free memory, and `OLED ok` if a display was found |

If the page was saved or opened somewhere that cannot reach the router, the status says `Status will appear when this page is loaded from the router.`

### Upstream Wi-Fi

Network name (1 to 32 bytes) and password (0 to 63 bytes). Any characters work, including `&`, `=`, `+`, `%`, spaces and non-ASCII letters; a non-ASCII letter takes 2 to 4 of those bytes. **Save uplink** stores both and reboots. To move to a different network, save the new one; there is only one saved uplink.

### This hotspot

Name (1 to 32 bytes) and password (empty, or 8 to 63 bytes). An empty password makes the AP open. **Save hotspot** reboots; rejoin with the new name and password. The form fields show `ShrikeFi` and the `shrikevpn` placeholder, not your current values.

### WireGuard

**Tunnel on** checkbox and a text box for the client config. **Save tunnel** imports, saves and reboots. An import error is shown as a plain-text page with the reason; press Back to fix it. To turn the tunnel off, paste the config again with the box unchecked.

### DNS and routing

- **Block ads and trackers**: compiled blocklist and DNS bypass filter.
- **Kill switch**: see [Privacy features: Kill switch](privacy-features.md#kill-switch).
- **Upstream DNS**: IPv4 address of the resolver used for allowed names.
- **VPN handshake timeout**: seconds, 150 to 3600, default 180. If the VPN server has not answered for this long, the router treats the tunnel as down, the kill switch applies, and it reconnects. See [Privacy features: Dead server detection](privacy-features.md#dead-server-detection).

**Apply** saves all four at once without a reboot. An unchecked box turns that feature off. The checkboxes, the upstream field and the timeout follow the live status, except while you are editing them.

### Custom domains

Type a name, choose **Block** or **Allow**, choose **Add**, press **Update list**. To empty a list, choose it, choose **Clear this list**, and press **Update list** (the domain field is ignored). The current lists are shown below the form. Formats are in [Privacy features: Custom lists](privacy-features.md#custom-block-and-allow-lists).

### Admin password

- **Change password**: enter the current admin password and a new one (8 to 64 characters). Every other logged-in browser is signed out; this one stays logged in. A wrong current password counts as a failed login attempt.
- **Log out**: ends this browser's login and shows the login page.

### Power

- **Reboot**: restarts after about a second.
- **Deep sleep**: asks for confirmation, then sleeps until BOOT is pressed.
- **Factory reset**: asks for confirmation, erases all settings including the admin password, and reboots into first-run setup.

## Daily use

- Power the board, wait for the LED, join your hotspot. The router reconnects to the saved uplink by itself and retries with increasing delays (up to every 15 seconds) if the uplink disappears.
- If a configured tunnel is down, the kill switch keeps clients offline until it comes back. The dashboard still loads. If the VPN server stops answering while the uplink works, the router notices within the handshake timeout plus 5 seconds and reconnects by itself.
- After a reboot, log in to the dashboard again.
- New place, new Wi-Fi: open the dashboard and save the new uplink. The tunnel config stays.

## Hotel, airport and cafe sign-in pages

The router cannot accept an upstream network's terms for you. Two cases:

**No tunnel configured.** The router forwards client traffic as soon as it has an IP. Complete the venue's sign-in page from your phone; opening a plain `http://` address usually brings it up. Everything behind the router is then online, because the venue sees one device.

**Tunnel configured, kill switch on.** The handshake fails until the venue page is completed, and the kill switch blocks the phone from reaching that page. Log in to the dashboard, uncheck **Kill switch** and Apply, complete the venue page, wait for `VPN up`, then check **Kill switch** again and Apply.

If the uplink has no IP at all (`Uplink ... joining` stays), the kill switch is not the problem; check the uplink name and password.

## Reading the LED

| Pattern | Meaning |
| --- | --- |
| Short flash every second | Not associated to the uplink, or no uplink saved |
| Fast even blink | Associated, waiting for an IP |
| Solid | Uplink has an IP |
| Double blink | WireGuard tunnel up |
| Off | Deep sleep (or no power) |

## OLED

If an SSD1306 is on the Qwiic connector at power-on, it shows the hotspot name, `192.168.4.1`, the uplink state, VPN state, client and block counts, free heap and NAT state, refreshed every second. See [Hardware: OLED](hardware.md#optional-ssd1306-oled). The display is detected only at boot.

## Power, reboot, sleep and factory reset

| Action | How | Result |
| --- | --- | --- |
| Reboot | Dashboard **Reboot**, `POST /api/reboot`, or the reset button | Settings kept |
| Deep sleep | Dashboard **Deep sleep** or `POST /api/sleep` | LED off, Wi-Fi off, chip in deep sleep. Press BOOT to wake, which boots normally |
| Factory reset | Dashboard **Factory reset**, `POST /api/reset`, or hold BOOT about 5 seconds while running (not in the first 2 seconds after boot) | All settings erased, including the admin password. Reboot into setup mode; the next dashboard visit shows first-run setup |

The router never goes to sleep on its own, because a sleeping access point drops every client.

## Serial console

Connect USB and run `idf.py -p PORT monitor`. Useful lines are listed in [Building and flashing: A healthy boot](build-and-flash.md#a-healthy-boot) and [Troubleshooting](troubleshooting.md). The heartbeat every 30 seconds summarises the state:

```
shrike: sta up ip 192.168.1.37 wg up napt on clients 2 dns 41/388 heap 201234
```

(example values; `dns` is blocked/total).
