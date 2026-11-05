# Security

Cloakshrike is a travel router for a few personal devices. This page states what it protects, what it does not, and how to run it safely. Each protection names the code that implements it, so you can check it.

## What it protects against

| Threat | Protection |
| --- | --- |
| The local network (hotel, cafe, airport) watching your traffic | With the tunnel up, all client IPv4 traffic and DNS leave the router encrypted inside WireGuard. The local network sees UDP between the router and your VPN server |
| The local network seeing your individual devices | Clients are NATed. The uplink sees one device with the hostname `shrike-fi` |
| Hosts on the uplink or behind the tunnel reaching your devices | An lwIP input hook drops every packet that arrives on the uplink or tunnel addressed to `192.168.4.0/24`. NAT replies are not affected because they arrive addressed to the router itself. See [Privacy features: Inbound filter](privacy-features.md#inbound-filter-nothing-upstream-reaches-the-clients) |
| Hosts on the uplink reaching the dashboard or DNS server | The input hook drops TCP 80 and UDP 53 arriving on the uplink or tunnel. The HTTP handlers refuse any peer outside `192.168.4.0/24`. The DNS socket is bound to `192.168.4.1` and ignores other sources |
| Traffic leaking when the tunnel drops | Kill switch (on by default). The forward hook drops every forwarded packet and NAPT is off until the peer is up again |
| The VPN server dying while the uplink stays up | The router checks the age of the last WireGuard handshake or received packet every 5 seconds. Past the handshake timeout (180 s by default) it marks the tunnel down, the kill switch applies, and it reconnects |
| IPv6 leaking around an IPv4 tunnel | IPv6 is compiled out |
| Other people on the hotspot changing settings | An admin password, chosen on first boot, guards the dashboard and every API route except the captive-portal probes |
| Password guessing | 5 free attempts per client address, then lockouts from 30 seconds doubling to 15 minutes, plus a router-wide limit of 20 failures a minute |
| Web pages you visit driving the dashboard (CSRF, clickjacking) | `SameSite=Strict` session cookie, an `Origin` check on every `POST`, `X-Frame-Options: DENY` and a `frame-ancestors 'none'` content security policy |
| Hostile names in SSIDs, domains or VPN messages ending up as script in the dashboard | The status API is built with cJSON, which escapes every string. The dashboard inserts values with `textContent`, never as HTML |
| Passwords with `&`, `=`, `+`, `%`, spaces or non-ASCII characters being mangled | The form decoder splits on `&` and `=` before decoding. Covered by host unit tests |
| Ad and tracker domains | DNS sinkhole with a compiled list plus your own entries |
| Apps and browsers bypassing the router's DNS | Port 53 to anywhere other than the router is dropped. Port 443/853 to 18 well-known resolver addresses is dropped. DoH hostnames are sinkholed |

## What it does not protect against

- **A router that has not been set up.** There is no default admin password. Until first-run setup is completed, anyone who joins the hotspot and opens the dashboard first chooses the admin password. The same applies right after a factory reset. Set the admin password as soon as you power the board up, on a hotspot that has a password.
- **Someone who has the admin password.** They can change every setting, including replacing the WireGuard config with one that points at a server they control.
- **Plain HTTP on the hotspot.** The dashboard has no TLS. The admin password, session cookie and settings cross the AP link in clear text, protected only by WPA2 on the hotspot. On an open hotspot (empty hotspot password) another client in radio range could capture them. Keep a hotspot password set.
- **Physical access.** Wi-Fi passwords and the WireGuard keys are stored in plaintext NVS flash. Anyone with the board and a USB cable can read the flash. The admin password is stored only as a salted PBKDF2-HMAC-SHA256 hash with 2000 iterations; that slows guessing from a flash dump but does not stop it for a weak password. Factory reset marks NVS entries as erased but does not overwrite them, so old keys may be recoverable from a flash dump. Holding BOOT for 5 seconds resets the router, including the admin password, so physical access also means control.
- **The window before a dead server is noticed.** Until the handshake timeout passes, client packets go into a tunnel that no longer answers. They are lost, not leaked, but connections hang for up to the timeout plus 5 seconds.
- **DoH servers not in the table.** A DoH or DoT server on an address outside the 18-entry table, used by an app that already knows its IP, is not blocked.
- **Malware.** The DNS list is an ad and tracker list. It is not a malware or phishing filter.
- **Traffic inside the VPN provider.** Your VPN server or provider sees your traffic leave the tunnel, as with any VPN.
- **Hostile clients on your own hotspot.** Devices on the hotspot can reach each other and the router's DNS and dashboard (which still needs the password). The router does not isolate clients from each other.

## Admin interface

### Who can reach it

| Layer | Where | What it does |
| --- | --- | --- |
| Input hook | `shrike_ip4_input()` in `main/net_hooks.c`, rules in `pf_input_drop()` in `main/pkt_filter.c` | Drops TCP 80 and UDP 53 arriving on the uplink or the tunnel, and anything addressed to `192.168.4.0/24` from those interfaces |
| HTTP peer check | `from_ap()` in `main/http_ui.c` | Every handler, including the page and probe handler, answers `403` unless the connection comes from `192.168.4.2` to `192.168.4.254` |
| DNS bind | `main/dns_filter.c` | The DNS socket listens on `192.168.4.1:53` only and ignores queries from outside `192.168.4.0/24` |

`esp_http_server` cannot bind to a single interface, which is why the HTTP side relies on the hook and the peer check together.

### Login

- **First boot.** With no admin password stored, the dashboard shows a setup page that asks for a password twice. Saving it logs that browser in. See [Usage: First boot](usage.md#first-boot).
- **Storage.** The password is never stored. `main/auth.c` stores a random 16-byte salt and a 32-byte PBKDF2-HMAC-SHA256 hash (2000 iterations) in NVS (`adm_salt`, `adm_hash`, `adm_iter`).
- **Checking.** The submitted password is hashed with the stored salt and compared with `auth_ct_equal()` (`main/auth_core.c`), which looks at every byte with no early exit. Passwords over 64 bytes are hashed too before being rejected, so the response time does not reveal the length limit.
- **Sessions.** A successful login creates a 32-byte token from the hardware random number generator, sent as an `HttpOnly`, `SameSite=Strict` cookie. Up to 4 sessions are kept in RAM, each for 12 hours. Session lookups compare against every slot in constant time. Logout ends the session; changing the password or a factory reset ends all of them; a reboot ends all of them.
- **Scripts.** HTTP Basic credentials are accepted on every protected route, checked and rate-limited the same way.
- **Rate limits.** In `main/auth_core.c`. 5 failures per client address are allowed, then a 30 second lockout that doubles with each further failure up to 15 minutes. 20 failures within 60 seconds from any addresses lock everyone out for 60 seconds. Locked clients get `429` with `Retry-After` and their password is not checked. Up to 8 addresses are tracked and a locked one is never evicted. The counters are in RAM.
- **Recovery.** A forgotten password is reset with a factory reset (BOOT held for 5 seconds), which erases all settings.
- **What is not protected.** The captive-portal probe answers (`generate_204`, `hotspot-detect` and the others), the setup page (only while no password is set), the login page and `POST /api/login` need no session.

### Browser protections

| Header or check | Value | Purpose |
| --- | --- | --- |
| `Set-Cookie` attributes | `HttpOnly; SameSite=Strict; Path=/` | Scripts cannot read the cookie; other sites cannot make the browser send it |
| `Origin` on `POST` | must be `http://192.168.4.1` when present | Refuses cross-site form posts |
| `X-Frame-Options` | `DENY` | No framing |
| `Content-Security-Policy` | `default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'` | No framing, forms only post to the router, no external resources |
| `Referrer-Policy` | `no-referrer` | |
| `X-Content-Type-Options` | `nosniff` | |
| `Cache-Control` | `no-store` | Status and pages are not cached |

Inline script is allowed because the dashboard is a single embedded page. Its script only reads `/api/status` and writes values with `textContent`.

### What the API returns

- `GET /api/status` omits the uplink password, the hotspot password, the admin password hash and all WireGuard keys. It does include the uplink SSID, the endpoint, the tunnel address and the custom lists.
- `POST` bodies contain secrets in clear text on the AP link, which is protected by WPA2 when a hotspot password is set.
- The serial log never prints keys or passwords. It prints the hotspot name, the uplink name, blocked domain names, the tunnel endpoint, and the client address of failed logins.

## Wi-Fi security

- AP: WPA2-PSK when the password is 8 or more bytes, otherwise open. PMF (802.11w) is offered, not required, so older clients still connect.
- Uplink: WPA2-PSK minimum when a password is set, open when not. PMF offered. WPA3-SAE transition supported.

## Data at rest

| Item | Location | Protection |
| --- | --- | --- |
| Uplink SSID and password | NVS `sta_ssid`, `sta_pass` | none |
| Hotspot SSID and password | NVS `ap_ssid`, `ap_pass` | none |
| WireGuard private key, peer key, preshared key | NVS `wg_priv`, `wg_pub`, `wg_psk` | none |
| Endpoint, tunnel address | NVS `wg_end`, `wg_addr` | none |
| Custom lists, options, handshake timeout | NVS `cblk`, `callow`, `blk_on`, `kill_on`, `up_dns`, `wg_stale` | none |
| Admin password | NVS `adm_salt`, `adm_hash`, `adm_iter` | salted PBKDF2-HMAC-SHA256 hash only |
| Sessions and failed-login counters | RAM | lost on reboot |
| DNS counters and recent blocked names | RAM | lost on reboot |

Flash encryption and NVS encryption are not enabled in `sdkconfig.defaults`.

## If the board is lost

Treat the WireGuard key as compromised:

1. Remove the router's public key from your VPS `[Peer]` list, or delete that configuration in your Proton account.
2. Change the password of any uplink network whose password was saved on it, if you control that network.
3. Generate a new key pair for the replacement board.
4. If you reused the admin password anywhere else, change it there.

## Hardening

- Set the admin password immediately after the first boot, and after every factory reset. Use a passphrase that is not used anywhere else.
- Change the hotspot password from `shrikevpn` to a long passphrase on first use. It protects the clear-text HTTP traffic on the hotspot.
- Change the hotspot name from `ShrikeFi` so the device type is not advertised.
- Keep the kill switch on whenever a tunnel is configured. Turn it off only to complete a venue sign-in page, then turn it back on.
- Leave the handshake timeout at 180 seconds unless your server has a reason to be slow to answer.
- Use a preshared key in the WireGuard config for an extra symmetric layer.
- Rotate WireGuard keys if a config file was shared, posted or committed anywhere.
- Log out of the dashboard on shared devices.
- For long-term deployments where physical theft matters, consider enabling ESP-IDF flash encryption and NVS encryption in your own build. This repository does not configure them.
