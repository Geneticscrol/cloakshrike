# HTTP API

The dashboard is a thin page over a small HTTP API. You can call the same API from scripts, for example with `curl` from a laptop connected to the router.

- Base URL: `http://192.168.4.1`
- Transport: plain HTTP on port 80. No TLS.
- Reachable from: hotspot clients only (`192.168.4.0/24`). See [Who can reach the API](#who-can-reach-the-api).
- Authentication: an admin password, set on first boot. Every `/api/*` route except `/api/setup` and `/api/login` needs a session cookie or HTTP Basic credentials. See [Authentication](#authentication).
- There is no command-line interface on the device and no serial command shell. Building and flashing use `idf.py` and the optional `scripts/flash.ps1` ([Building and flashing](build-and-flash.md)).

## Routes

| Method and path | Purpose | Login needed | Reboots |
| --- | --- | --- | --- |
| `POST /api/setup` | Set the admin password on first boot | no, and only while none is set | no |
| `POST /api/login` | Check the admin password and start a session | no | no |
| `POST /api/logout` | End this browser's session | no | no |
| `POST /api/admin` | Change the admin password | yes | no |
| `GET /api/status` | State, counters and settings without secrets | yes | no |
| `POST /api/wifi` | Save the uplink network | yes | yes |
| `POST /api/ap` | Save the hotspot name and password | yes | yes |
| `POST /api/wg` | Import a WireGuard config | yes | yes |
| `POST /api/options` | Blocklist, kill switch, upstream DNS, handshake timeout | yes | no |
| `POST /api/custom` | Add to or clear a custom list | yes | no |
| `POST /api/reboot` | Restart | yes | yes |
| `POST /api/sleep` | Deep sleep until BOOT | yes | sleeps |
| `POST /api/reset` | Erase settings, including the admin password, and restart | yes | yes |
| `GET /*` | Setup page, login page or dashboard, and captive-portal probe answers | no | no |

A `POST` to any other path gets the server's default `404`. A `GET` to any other path returns a page (or a probe answer, below).

## Who can reach the API

Three layers keep the dashboard on the hotspot side:

1. An lwIP input hook drops every packet that arrives on the uplink or the WireGuard tunnel with destination TCP port 80 or UDP port 53, before it reaches any socket.
2. Each handler reads the peer address of the connection and answers `403 Forbidden` (`dashboard is only reachable from the hotspot`) unless it is in `192.168.4.0/24`.
3. The DNS server's socket is bound to `192.168.4.1` and ignores queries from outside `192.168.4.0/24`.

`esp_http_server` has no option to bind to one interface, which is why the HTTP side uses the first two layers.

## Authentication

### First boot

Until an admin password exists, `GET /` returns the setup page and every protected route answers `401` with `{"ok":false,"error":"setup required"}` (form posts are redirected to `/`). `POST /api/setup` is the only way forward:

| Field | Required | Rules |
| --- | --- | --- |
| `password` | yes | 8 to 64 bytes |
| `confirm` | no | When present, must equal `password` |

On success the password is stored and the response also starts a session (see below), so the browser lands on the dashboard. Errors: `admin password must be 8-64 bytes`, `the two passwords do not match`. Once a password is set, `POST /api/setup` answers `409 Conflict` (`admin password already set; log in instead`).

```sh
curl -s -c jar -H 'Content-Type: application/json' \
  -d '{"password":"a long admin passphrase"}' http://192.168.4.1/api/setup
```

There is no default admin password. A router that has never been set up, or has just been factory reset, is open to whoever loads the setup page first, so complete setup immediately after joining the hotspot, with the hotspot password set.

### Sessions

`POST /api/login` with `password` checks it and, if correct, answers as "saved" (below) with:

```
Set-Cookie: sid=<64 hex characters>; Path=/; HttpOnly; SameSite=Strict; Max-Age=43200
```

- The token is 32 bytes from the hardware random number generator.
- A session lasts 12 hours from login. There is no sliding renewal.
- The router keeps up to 4 sessions in RAM. A fifth login replaces the oldest. A reboot ends all sessions.
- `POST /api/logout` ends the session named by the cookie and clears the cookie.
- Changing the admin password (`POST /api/admin`) ends every session and starts a new one for the browser that made the change.

A wrong password answers `401` (`{"ok":false,"error":"wrong password"}` for JSON, `Wrong password. Go back and try again.` for a form).

```sh
curl -s -c jar -H 'Content-Type: application/json' \
  -d '{"password":"a long admin passphrase"}' http://192.168.4.1/api/login
curl -s -b jar http://192.168.4.1/api/status
```

### HTTP Basic

Scripts can skip the cookie and send the admin password with every request as HTTP Basic credentials. The user name is ignored.

```sh
curl -s -u admin:'a long admin passphrase' http://192.168.4.1/api/status
```

The router does not send a `WWW-Authenticate` header, so a browser never shows its own password prompt; browsers use the login page.

### Missing or wrong credentials

| Request | Response |
| --- | --- |
| `GET` without a valid session or Basic credentials | `401`, `{"ok":false,"error":"login required"}` |
| JSON `POST` without credentials, or any request with wrong Basic credentials | same `401` JSON |
| Form `POST` without credentials | `303 See Other` to `/`, which shows the login page |

### Failed-attempt limits

Wrong passwords on `/api/login`, `/api/admin` and in HTTP Basic headers all count.

- Per client address: 5 failures are allowed. The fifth starts a 30 second lockout. Each failure after that doubles the lockout, up to 15 minutes. A successful login clears the count. A client that stays quiet for an hour is forgotten.
- Whole router: 20 failures within 60 seconds, from any mix of addresses, lock every client out for 60 seconds.
- The router tracks 8 client addresses. A client that is locked out is never dropped from the table to make room. If all 8 are locked, new addresses wait too.
- While locked, the router answers `429 Too Many Requests` with a `Retry-After` header in seconds, without checking the password.

The limits are kept in RAM, so a reboot clears them. Forgotten password: factory reset with the BOOT button ([Usage](usage.md#power-reboot-sleep-and-factory-reset)).

### Cross-site requests

- The session cookie is `SameSite=Strict`, so a page on another site cannot make the browser send it.
- Every `POST` that carries an `Origin` header must have `Origin: http://192.168.4.1`. Anything else answers `403` (`cross-site request refused`). Requests without `Origin`, such as `curl`, are allowed and still need credentials.
- HTML pages are sent with `X-Frame-Options: DENY` and a `Content-Security-Policy` that includes `frame-ancestors 'none'` and `form-action 'self'`, so the dashboard cannot be framed by another page.

Open the dashboard as `http://192.168.4.1/`. Reaching it under any other host name makes the browser send a different `Origin`, and saves are refused.

### POST /api/admin

| Field | Required | Rules |
| --- | --- | --- |
| `current` | yes | The current admin password |
| `new` | yes | 8 to 64 bytes |

Errors: `current admin password is wrong` (`401`, counts as a failed attempt), `new admin password must be 8-64 bytes` (`400`).

## Request formats

Every `POST` route accepts either:

- **JSON**: send `Content-Type: application/json` (any content type containing `json`). The body is parsed with cJSON. Malformed JSON returns `400 bad json`. String fields must be JSON strings; numbers are accepted for `wg_timeout`.
- **Form**: anything else is parsed as `application/x-www-form-urlencoded`, the way browsers send it:
  1. The raw body is split on `&`.
  2. Each piece is split on its first `=` into a name and a value.
  3. Only then are the name and the value decoded: `+` becomes a space and `%XX` becomes the byte with that hex value (upper or lower case).

Because decoding happens after splitting, an encoded `&` (`%26`), `=` (`%3D`), `+` (`%2B`) or `%` (`%25`) is kept inside its value. Passwords and SSIDs with any of these characters, spaces or non-ASCII UTF-8 work from the dashboard and from `curl --data-urlencode`.

Other form rules:

- A `%` that is not followed by two hex digits is kept as a literal `%`.
- A value that decodes to a NUL byte (`%00`) is rejected.
- A value longer than the field allows is rejected with that field's error rather than cut short.
- When a name appears twice, the first one wins.
- Lengths are in bytes. A non-ASCII character takes 2 to 4 bytes of the 32-byte SSID or 63-byte password limit.

Bodies must be under 4096 bytes (4095 maximum). A larger body returns `400 body too large`.

## Responses

| Situation | JSON request | Form request |
| --- | --- | --- |
| Saved, no reboot | `200`, `{"ok":true}` | `303 See Other`, `Location: /`, body `Saved` |
| Saved, reboot follows | `200`, `{"ok":true,"reboot":true}` | `303 See Other`, `Location: /`, body `Saved` |
| Validation error | `400 Bad Request`, `text/plain` message | same |
| Not logged in | see [Missing or wrong credentials](#missing-or-wrong-credentials) | same |
| Too many failed logins | `429`, `Retry-After` | same |
| Not from the hotspot subnet, or wrong `Origin` | `403 Forbidden`, `text/plain` | same |

The reboot happens 800 ms after the response is queued.

Every response from these routes carries `Cache-Control: no-store`, `X-Content-Type-Options: nosniff`, `X-Frame-Options: DENY`, `Referrer-Policy: no-referrer` and the `Content-Security-Policy` described above.

## GET /api/status

Needs a login. Returns `application/json` with `Cache-Control: no-store`. It never contains the uplink password, the hotspot password, the admin password or any WireGuard key. All strings are JSON-escaped by cJSON, and the dashboard inserts them with `textContent`, never as HTML.

| Field | Type | Meaning |
| --- | --- | --- |
| `version` | string | `"1.2.0"` |
| `ap_ssid` | string | Hotspot name |
| `ap_locked` | bool | Hotspot password is 8 or more characters (WPA2) |
| `ap_ip` | string | `"192.168.4.1"` |
| `sta_ssid` | string | Saved uplink SSID, empty in setup mode |
| `sta_configured` | bool | An uplink SSID is saved |
| `sta_connected` | bool | Associated to the uplink |
| `sta_got_ip` | bool | Uplink has an IPv4 address |
| `sta_ip` | string | Uplink address, or `"-"` |
| `rssi` | number | Uplink signal in dBm (0 when not connected) |
| `clients` | number | Associated clients |
| `wg_enabled` | bool | Tunnel enabled in settings |
| `wg_configured` | bool | Config is ready, or at least both keys are present |
| `wg_up` | bool | Peer is up and the tunnel is the default route |
| `wg_endpoint` | string | Endpoint host |
| `wg_port` | number | Endpoint port |
| `wg_address` | string | Tunnel address |
| `wg_error` | string | Last tunnel message, empty when fine. `peer not responding` after a stale handshake |
| `wg_age` | number | Seconds since the VPN server was last heard from (a decrypted packet or a completed handshake). `-1` while the tunnel is down or nothing has been heard |
| `wg_timeout` | number | Handshake timeout in seconds |
| `kill_switch` | bool | Kill switch setting |
| `block_enabled` | bool | Blocklist setting |
| `napt` | bool | Client forwarding currently on |
| `time_synced` | bool | Clock valid for WireGuard |
| `dns_queries` | number | DNS queries handled since boot |
| `dns_blocked` | number | Sinkholed queries |
| `dns_forwarded` | number | Queries sent upstream |
| `dns_failed` | number | Upstream sends that failed |
| `dns_bypass` | number | Forwarded packets dropped by the DNS bypass filter |
| `fwd_killed` | number | Forwarded packets dropped because forwarding was off (kill switch, or no uplink) |
| `inbound_dropped` | number | Packets from the uplink or tunnel dropped by the inbound filter |
| `dns_recent` | array of strings | Up to 8 recently blocked names, newest first |
| `upstream_dns` | string | Upstream resolver |
| `block_rules` | number | Entries in the compiled blocklist (334) |
| `heap` | number | Free heap in bytes |
| `oled` | bool | A display was found at boot |
| `custom_block` | array of strings | Custom block list |
| `custom_allow` | array of strings | Custom allow list |

Example:

```sh
ADMIN='a long admin passphrase'
curl -s -u admin:"$ADMIN" http://192.168.4.1/api/status
```

The examples below assume `ADMIN` is set as above. A cookie jar from `/api/login` (`-b jar` instead of `-u`) works the same way.

## POST /api/wifi

| Field | Required | Rules |
| --- | --- | --- |
| `ssid` | yes | 1 to 32 bytes |
| `pass` | no | 0 to 63 bytes. Missing means empty (open network) |

Error: `SSID is required and must be 1-32 bytes; password at most 63 bytes`.

```sh
curl -s -u admin:"$ADMIN" -H 'Content-Type: application/json' \
  -d '{"ssid":"Hotel Guest","pass":"welcome123"}' \
  http://192.168.4.1/api/wifi
```

## POST /api/ap

| Field | Required | Rules |
| --- | --- | --- |
| `ssid` | yes | 1 to 32 bytes |
| `pass` | no | Empty, or 8 to 63 bytes. Missing means empty (open AP) |

Error: `AP name 1-32 bytes; password empty or 8-63 bytes`.

```sh
curl -s -u admin:"$ADMIN" -H 'Content-Type: application/json' \
  -d '{"ssid":"pocket","pass":"a-long-passphrase"}' \
  http://192.168.4.1/api/ap
```

## POST /api/wg

| Field | Required | Rules |
| --- | --- | --- |
| `config` | yes | A `wg-quick` client file containing `[Interface]` |
| `enabled` | no | JSON: boolean, default `true`. Form: present (any value) means on, absent means off |

In a form body the config must be percent-encoded like any other field, which browsers do for a textarea. `curl --data-urlencode config@wg0.conf` does the same.

Errors: `paste a WireGuard config with [Interface] and [Peer]` when `config` is missing or has no `[Interface]`, plus every importer error listed in [WireGuard: Keys the importer reads](wireguard.md#keys-the-importer-reads).

```sh
python3 -c 'import json,sys; print(json.dumps({"config": open(sys.argv[1]).read(), "enabled": True}))' wg0.conf \
  | curl -s -u admin:"$ADMIN" -H 'Content-Type: application/json' --data-binary @- http://192.168.4.1/api/wg
```

## POST /api/options

| Field | JSON | Form |
| --- | --- | --- |
| `block` | boolean. Missing leaves it unchanged | present means on, **absent means off** |
| `kill` | boolean. Missing leaves it unchanged | present means on, **absent means off** |
| `upstream` | string, dotted IPv4. Missing leaves it unchanged | dotted IPv4. Absent leaves it unchanged |
| `wg_timeout` | number or numeric string, 150 to 3600. Missing leaves it unchanged | same. Absent leaves it unchanged |

`upstream` must be four numbers 0 to 255 separated by dots with nothing after. Error: `upstream DNS must be an IPv4 address`.

`wg_timeout` is the handshake timeout: how many seconds the VPN server may stay silent before the tunnel is declared down ([Privacy features: Dead server detection](privacy-features.md#dead-server-detection)). Error: `handshake timeout must be 150-3600 seconds`. The new value applies from the next 5-second check; no reboot.

After saving, forwarding is re-evaluated immediately.

```sh
# turn the kill switch off, leave everything else
curl -s -u admin:"$ADMIN" -H 'Content-Type: application/json' -d '{"kill":false}' http://192.168.4.1/api/options
# use Quad9 upstream and a 4-minute handshake timeout
curl -s -u admin:"$ADMIN" -H 'Content-Type: application/json' -d '{"upstream":"9.9.9.9","wg_timeout":240}' http://192.168.4.1/api/options
```

With a form, send all the fields every time, as the dashboard does, or the missing checkboxes are switched off.

## POST /api/custom

| Field | Default | Values |
| --- | --- | --- |
| `domain` | empty | The name to add. Ignored for `clear` |
| `list` | `block` | `allow` selects the allow list. Any other value selects the block list |
| `op` | `add` | `clear` empties the selected list. Any other value adds |

Errors: `domain looks invalid` (empty, longer than 63, or characters other than letters, digits, `.`, `-`, `*`), `custom list is full (16)`.

```sh
curl -s -u admin:"$ADMIN" -H 'Content-Type: application/json' -d '{"domain":"*.example-ads.com","list":"block"}' http://192.168.4.1/api/custom
curl -s -u admin:"$ADMIN" -H 'Content-Type: application/json' -d '{"domain":"platform.twitter.com","list":"allow"}' http://192.168.4.1/api/custom
curl -s -u admin:"$ADMIN" -H 'Content-Type: application/json' -d '{"list":"allow","op":"clear"}' http://192.168.4.1/api/custom
```

## POST /api/reboot

No body. Responds as "saved, reboot follows".

## POST /api/sleep

No body. Responds `200 text/plain` with `sleeping; press BOOT to wake`, waits 200 ms, turns the LED off, stops Wi-Fi and enters deep sleep with GPIO0-low as the wake source. The connection drops; that is expected.

## POST /api/reset

No body. Erases the NVS namespace `shrike` (uplink, hotspot, WireGuard, options, custom lists and the admin password hash), ends every session, clears the cookie, responds as "saved, reboot follows", and restarts into setup mode with defaults. The next visit shows the first-run setup page.

## GET /* and captive-portal probes

Any other `GET` path returns one page, chosen in this order, except operating-system connectivity probes:

1. No admin password yet: the setup page.
2. No valid session cookie: the login page.
3. Otherwise: the dashboard.

Pages are `text/html; charset=utf-8` with the security headers listed under [Responses](#responses). Probe answers need no login, so phones and laptops can still detect the hotspot. A probe is any path containing one of: `generate_204`, `gen_204`, `hotspot-detect`, `connecttest`, `ncsi.txt`, `success.txt`, `canonical.html`.

| Path contains | Setup mode (no uplink saved) | Uplink saved |
| --- | --- | --- |
| `generate_204`, `gen_204` (Android, ChromeOS) | `302` to `http://192.168.4.1/` | `204 No Content` |
| `connecttest`, `ncsi.txt` (Windows) | `302` to `http://192.168.4.1/` | `200 text/plain` `Microsoft Connect Test` |
| `hotspot-detect`, `success.txt`, `canonical.html` (Apple, Firefox, Ubuntu) | `302` to `http://192.168.4.1/` | `200 text/plain` `Success` |

In setup mode the DNS server sends every A lookup to `192.168.4.1`, so the probe reaches this server and the `302` makes the device open its sign-in window on the dashboard. Once an uplink is saved, probes that arrive here are answered as "online" so devices do not keep showing a sign-in prompt.
