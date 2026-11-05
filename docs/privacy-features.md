# Privacy features

This page explains each privacy mechanism in Cloakshrike: what it does, where it lives in the code, when it is active, and where its edges are. Everything here applies to IPv4 traffic from devices connected to the router's access point.

| Mechanism | Layer | Default | Live toggle |
| --- | --- | --- | --- |
| [DNS sinkhole](#dns-sinkhole) | DNS (UDP/53 on the router) | On | Yes, "Block ads and trackers" |
| [Custom block and allow lists](#custom-block-and-allow-lists) | DNS | Empty | Yes |
| [DNS bypass blocking](#blocking-dns-bypass-doh-dot-and-hardcoded-resolvers) | IP forward hook | On (tied to the blocklist switch) | Yes, same switch |
| [NAT](#nat-hides-client-addresses) | IP | On when the uplink is up | Indirect |
| [WireGuard tunnel](#wireguard-tunnel) | IP | Off until configured | Saved with reboot |
| [Kill switch](#kill-switch) | IP forward hook and NAPT gate | On | Yes |
| [Dead server detection](#dead-server-detection) | WireGuard handshake age | Always, 180 s timeout | Timeout is settable |
| [Inbound filter](#inbound-filter-nothing-upstream-reaches-the-clients) | IP input hook | Always | No |
| [DNS through the tunnel](#dns-through-the-tunnel) | DNS forwarding | Automatic when the peer is up | No |
| [IPv6 compiled out](#ipv6-is-compiled-out) | Build | Always | No |
| [Setup-mode DNS hijack](#setup-mode-dns-hijack) | DNS | Until an uplink is saved | No |

## DNS sinkhole

### What it does

Every device that gets its address from the router over DHCP is told to use `192.168.4.1` as its DNS server. The router answers those questions itself. Names that match the blocklist get an address that goes nowhere (`0.0.0.0` for A, `::` for AAAA), so the app or page cannot reach the ad or tracking server. All other names are forwarded to one upstream resolver and the answer is passed back unchanged.

### Where it lives

- `main/wifi_router.c` `configure_ap_dhcp()`: the DHCP DNS offer.
- `main/dns_filter.c`: the UDP/53 server.
- `main/config_store.c` `config_domain_blocked()`: the per-name decision.
- `main/blocklist.c`: the compiled lists.
- `main/status.c`: counters and the recent-blocked list shown on the dashboard.

### Decision order

For each query, once an uplink SSID has been saved:

```
if the name is on the custom allow list:      forward
else if the name is on the custom block list: sinkhole
else if blocking is switched off:             forward
else if the compiled list matches:            sinkhole
else:                                         forward
```

Consequences:

- The allow list beats everything. Use it to unblock a name the compiled list catches.
- The custom block list applies even when the "Block ads and trackers" switch is off.
- The compiled list is only consulted while blocking is on.

### How the compiled list matches

The compiled list in `main/blocklist.c` is two arrays, `SUFFIXES` (150 entries) and `EXTRA` (184 entries). Together they hold 243 distinct names; some names appear in both arrays, which costs a few bytes of flash and does not change any result. The dashboard's `rules` figure and the API field `block_rules` report the raw entry count, 334.

A query name matches an entry when the name equals the entry, or ends with `.` followed by the entry. The comparison is case-insensitive (names are also lowercased as they are parsed). Examples with the entry `doubleclick.net`:

| Query | Result |
| --- | --- |
| `doubleclick.net` | blocked |
| `ad.doubleclick.net` | blocked |
| `stats.g.doubleclick.net` | blocked |
| `notdoubleclick.net` | not blocked |
| `doubleclick.net.example.org` | not blocked |

The lists are scanned linearly, `SUFFIXES` then `EXTRA`. At 240 MHz a few hundred string comparisons per query cost far less than the network round trip. A full public blocklist with tens of thousands of exact names does not fit in the RAM and flash budget, which is why the list is a short set of suffixes that each cover a whole ad or tracking domain.

### What is on the list

The full list is in [blocklist.md](blocklist.md). In outline:

- Ad networks and exchanges (Google ads and DoubleClick, Amazon, AppNexus, The Trade Desk, Criteo, Taboola, Outbrain, PubMatic, Rubicon, OpenX, Index Exchange and others).
- Analytics, session replay and A/B tools (Google Analytics and Tag Manager, Hotjar, FullStory, Mixpanel, Amplitude, Heap, Segment, Clarity, Mouseflow, Crazy Egg and others).
- Mobile attribution and ad SDKs (AppsFlyer, Adjust, Branch, Kochava, Singular, AppLovin, Unity Ads, Vungle, Supersonic Ads, Chartboost, InMobi, AdColony, Fyber and others).
- Platform ad and telemetry hosts (Facebook pixel and Audience Network, X/Twitter ads, TikTok and ByteDance logging, LinkedIn Insight, Pinterest, Reddit and Snapchat ads, Apple metrics, Microsoft telemetry, Bing ads, Yahoo analytics, Firebase logging, Crashlytics).
- Consent-management platforms (OneTrust, Cookiebot, TrustArc, Evidon, consensu.org).
- Encrypted-DNS hostnames (`dns.google`, `cloudflare-dns.com`, `dns.quad9.net`, `dns.adguard-dns.com`, `doh.dns.apple.com`, `mask.icloud.com`, `dns.nextdns.io`, Control D, CleanBrowsing, `dns.sb`, `dns.switch.ch` and the browser-specific Cloudflare DoH hosts). Blocking these names stops browsers and phones from discovering a DoH or DoT server by name, which pushes them back to the router's DNS.

### What is deliberately not on the list

Some names are left off because blocking them breaks things people use every day:

- `graph.facebook.com`, `facebook.net` (as a whole), `unity3d.com` (as a whole), `freewheel.tv`.
- Shared CDNs: `gstatic.com`, `googleapis.com` (as a whole), `fbcdn.net`, `cloudfront.net`, `googlevideo.com`.

Only specific telemetry hosts under shared domains are listed, for example `firebaselogging.googleapis.com`, `firebaselogging-pa.googleapis.com`, `imasdk.googleapis.com`, `connect.facebook.net` and `unityads.unity3d.com`.

Note that `platform.twitter.com` (embedded tweets and share buttons) and `sentry.io` / `bugsnag.com` (app crash reporting) are blocked. If a site you use depends on them, add them to the allow list.

### Answers and TTL

Sinkhole answers carry a TTL of 300 seconds. A device that cached a sinkhole answer keeps it for up to 5 minutes after you allow-list the name. Toggle Wi-Fi on the device or wait.

### Visibility

The dashboard shows `blocked / queries`, the eight most recent blocked names, `Forwarded` and `failed` counts, and the number of compiled rules. The serial log prints `blocked <name>` for every sinkholed query. Neither the dashboard nor the log records which client asked, and forwarded names are not logged at all. Counters and the recent list live in RAM only and reset on reboot.

## Custom block and allow lists

Two lists of up to 16 entries each, stored in NVS (`cblk` and `callow`). Managed from the dashboard's "Custom domains" section or `POST /api/custom`.

Entry formats:

| Entry | Matches |
| --- | --- |
| `ads.example.com` | exactly `ads.example.com` (case-insensitive), not its subdomains |
| `*.example.com` | `example.com` and every name ending in `.example.com` |
| `.example.com` | same as `*.example.com` |

Rules for entries:

- Leading and trailing whitespace is trimmed and the entry is lowercased.
- Allowed characters: letters, digits, `.`, `-`, `*`. Length 1 to 63.
- Adding an entry that is already present is accepted and does nothing.
- A 17th entry is rejected with `custom list is full (16)`.
- There is no single-entry delete. "Clear this list" (`op=clear`) empties one list.
- Changes apply to the next DNS query. No reboot.

Note that a plain entry such as `example.com` does not cover `www.example.com`. Use `*.example.com` for a whole domain.

## Blocking DNS bypass: DoH, DoT and hardcoded resolvers

### Why

A device that ignores DHCP and sends DNS straight to `8.8.8.8`, or a browser that uses DNS-over-HTTPS, would never ask the router and would skip the sinkhole. To close that path, the router inspects every packet it is about to forward for a client.

### What it does

While the blocklist switch is on, the forward hook `shrike_can_forward()` in `main/net_hooks.c`, using the rules in `pf_forward()` in `main/pkt_filter.c`, drops a forwarded IPv4 TCP or UDP packet when:

- its destination port is **53** (plain DNS to any server other than the router), or
- its destination port is **443 or 853** and its destination address is one of these 18 public resolver addresses:

| Addresses | Service |
| --- | --- |
| `1.1.1.1`, `1.1.1.2`, `1.1.1.3`, `1.0.0.1`, `1.0.0.2`, `1.0.0.3` | Cloudflare (standard, malware and family variants) |
| `8.8.8.8`, `8.8.4.4` | Google Public DNS |
| `9.9.9.9`, `9.9.9.10`, `149.112.112.112` | Quad9 |
| `94.140.14.14`, `94.140.15.15` | AdGuard DNS |
| `208.67.222.222`, `208.67.220.220` | OpenDNS |
| `45.90.28.0`, `45.90.30.0` | NextDNS anycast |
| `194.242.2.2` | Mullvad DNS |

Port 853 is DNS-over-TLS and DNS-over-QUIC. Port 443 to these addresses is DNS-over-HTTPS, including HTTP/3 over UDP/443. QUIC to ordinary websites is not affected because ordinary websites are not on this address list.

Each drop increments `dns_bypass`, shown on the dashboard as "DoH dropped". The same counter includes plain port-53 drops.

### Why the router's own DNS still works

The hook only sees packets lwIP is forwarding for clients. Packets the router sends itself, including its own forwarded DNS queries to `upstream_dns` (by default `1.1.1.1` port 53), SNTP and WireGuard, are not forwarded packets and are not checked. Packets addressed to `192.168.4.1` are local and never reach the hook either.

### Together with the name list

The DoH hostnames in `EXTRA[]` are sinkholed at the DNS layer. A browser that wants to use `cloudflare-dns.com` first has to resolve it, gets `0.0.0.0`, and falls back to the system resolver, which is the router. A browser that has a resolver IP hardcoded is stopped by the address table if that IP is one of the 18 above.

### Edges

- A DoH server on an address outside the table, used by an app that already knows its IP, is not stopped by either layer.
- If the packet is too short to read the IP header and ports, this filter lets it through. The kill switch, which runs first in the same hook, still drops it when forwarding is off.
- Non-first IP fragments carry no port numbers and are not matched by port.
- Switching "Block ads and trackers" off also switches this filter off. Hardcoded `8.8.8.8` then works again. The custom block list still applies at the DNS layer.

## NAT hides client addresses

Clients live on `192.168.4.0/24`. When forwarding is allowed, lwIP NAPT rewrites their source address to the router's uplink address, or to the WireGuard tunnel address when the tunnel is up. The upstream network and the VPN server see one device, the router, not the individual phones and laptops behind it. The router does not offer port forwarding or any other inbound port mapping.

## WireGuard tunnel

With a complete WireGuard config enabled, the router establishes one tunnel to your server and makes it the default route. All client IPv4 traffic is then NATed to the tunnel address, encrypted with WireGuard (Curve25519, ChaCha20-Poly1305, BLAKE2s, implemented by the `esp_wireguard` component), and sent to the endpoint. The hotel or cafe network only sees encrypted UDP between the router and the VPN server. The pasted file's `AllowedIPs` is ignored; the router always sends all client traffic through the tunnel when it is up.

Setup and behaviour are covered in [WireGuard](wireguard.md).

## Kill switch

### What it does

If a WireGuard tunnel is configured and enabled, the kill switch stops every client packet from being forwarded until the peer is up. Clients stay connected to the router's Wi-Fi, can load the dashboard and can resolve names through the router, but nothing they send leaves over the uplink while the tunnel is down. As soon as the peer comes up, forwarding and NAPT turn on with the tunnel as the default route.

### How it is enforced

Two mechanisms act together, both driven by `wifi_router_apply_forwarding()` in `main/wifi_router.c`:

1. **Forward hook.** lwIP calls `shrike_can_forward()` (`LWIP_HOOK_IP4_CANFORWARD`, `main/net_hooks.c`) for every packet it is about to forward between interfaces, in both directions. When forwarding is not allowed, the hook returns "drop" for every packet: any protocol, any port, any destination, fragments included. The decision is a single atomic flag, `wifi_router_forwarding_allowed()`, so it costs nothing per packet and cannot block the network thread.
2. **NAPT off.** NAPT on the AP interface is also switched off, so no new address translations are created.

The order is chosen so there is no gap: when forwarding is being turned off, the flag is cleared before NAPT is disabled; when it is being turned on, NAPT is enabled before the flag is set. A mutex makes sure two state changes cannot interleave. With only NAPT off, lwIP would still forward packets untranslated, with the client's `192.168.4.x` source address, out of the uplink; the hook closes that path.

Each packet dropped this way adds one to `fwd_killed` on the status API ("packets held" on the dashboard). The counter also counts drops while there is no uplink at all, since forwarding is off then too.

### Exact rule

From `wifi_router_apply_forwarding()`:

| Station has IP | Tunnel config ready | Peer up | Kill switch | Client internet |
| --- | --- | --- | --- | --- |
| no | any | any | any | off |
| yes | no | any | any | on, plain NAT via the uplink |
| yes | yes | yes | any | on, through the tunnel |
| yes | yes | no | on | **off** |
| yes | yes | no | off | on, plain NAT via the uplink |

"Tunnel config ready" means the tunnel is enabled and the private key, peer public key, endpoint and address are all set. A tunnel that is switched off, or saved without a key, counts as not configured, and plain NAT is used. That is intentional: the kill switch protects a tunnel you asked for. It does not lock you out when you have not set one up.

### When it is re-evaluated

On every uplink IP gain or loss, every WireGuard state change (time sync failure, handshake failure or timeout, peer up, uplink down, peer declared dead by [dead server detection](#dead-server-detection)), and every save of `/api/options`. Toggling the kill switch on the dashboard applies immediately, no reboot.

### While the tunnel is up but the server is silent

When the VPN server stops answering, the tunnel stays the default route until the handshake timeout passes. Client packets in that window go into the tunnel and are lost; they are not sent in the clear. When the timeout passes, the router marks the tunnel down, the kill switch drops all forwarded traffic, and the router reconnects.

### Hotel and airport sign-in pages

A captive portal on the upstream network usually blocks the WireGuard handshake until you accept its terms, and with the kill switch on, your phone cannot reach that portal either. The procedure is:

1. On the dashboard, uncheck **Kill switch** and press Apply.
2. Complete the hotel's sign-in page from the phone. Opening a plain `http://` address usually brings it up.
3. The tunnel retries every 8 seconds after a timeout and comes up on its own.
4. Check **Kill switch** again and press Apply.

## Dead server detection

### Why

WireGuard has no "connection". If the VPN server crashes, or the path to it breaks while the uplink stays up, nothing tells the client side. Without a check, the router would keep the tunnel as its default route and show it as up indefinitely.

### What it does

`wg_link.c` checks the peer every 5 seconds while the tunnel is up. It reads two timestamps that the `esp_wireguard` component keeps for the peer (the component has no public latest-handshake call, so the router reads them through the component's private header, `wireguard.h`):

- `last_rx`: when the last authenticated packet (data or keepalive) arrived from the server.
- The creation time of the current session keypair, which is when the last handshake completed.

The newer of the two is the last sign of life. Its age is shown as `wg_age` on the status API and "VPN last heard" on the dashboard. The peer is declared dead when either:

- the age exceeds the **handshake timeout** (default 180 seconds, settable from 150 to 3600, and never less than 150 seconds plus the keepalive; see below), or
- the component reports no valid session keys at all, or nothing has ever been heard.

### Why 180 seconds

The timing comes from the WireGuard protocol, as implemented in `esp_wireguard`:

| Constant | Value | Meaning |
| --- | --- | --- |
| `REKEY_AFTER_TIME` | 120 s | A new handshake is started when the current keys are this old and traffic is being sent |
| `REJECT_AFTER_TIME` | 180 s | Keys older than this are never used |
| `PersistentKeepalive` (router default) | 25 s | The router sends a keepalive at least this often |

A healthy idle tunnel is never silent for long: the 25-second keepalive means the router is always sending, so a fresh handshake starts once the keys pass 120 seconds (at the latest by 150 seconds), and every handshake reply refreshes the timestamp. A gap longer than `REJECT_AFTER_TIME` (180 s) therefore means the server has not answered a handshake in time and the old keys could no longer be used anyway. The lower limit of 150 seconds keeps the check from firing between normal rekeys.

With a longer `PersistentKeepalive` in the WireGuard file, the router may wait up to 120 seconds plus the keepalive before it sends the packet that starts a rekey. The timeout actually applied is therefore never less than 150 seconds plus the keepalive: with the default 25 s keepalive that is 175 s, below the 180 s default, so the setting is used as is; with a keepalive of 120 s the check waits at least 270 s. The dashboard and `wg_timeout` show the configured value.

### What happens next

1. The tunnel status becomes down with the message `peer not responding`, and `wg_age` returns to `-1`.
2. Forwarding is re-evaluated. With the kill switch on, every forwarded packet is dropped from this moment.
3. The WireGuard interface is removed and the default route goes back to the uplink.
4. After 8 seconds, if the uplink still has an address, the router starts a new connection: time check, handshake, and up to 20 seconds for the peer to come up.

If the uplink itself goes down while the tunnel is up, the same steps run at once with the message `upstream down`.

## Inbound filter: nothing upstream reaches the clients

### What it does

lwIP calls `shrike_ip4_input()` (`LWIP_HOOK_IP4_INPUT`, `main/net_hooks.c`) for every IPv4 packet the router receives, before NAT translation and before any socket sees it. For packets that arrive on the uplink (station) interface or the WireGuard tunnel, `pf_input_drop()` in `main/pkt_filter.c` drops:

- every packet whose destination is in `192.168.4.0/24` (the client subnet, including `192.168.4.1` and the broadcast address), and
- every packet to TCP port 80 (the dashboard) or UDP port 53 (the DNS server) on the router's own uplink or tunnel address.

Packets from the hotspot side and lwIP's loopback are not filtered by this hook.

### Why NAT replies still work

When a client opens a connection, NAPT sends it out with the router's uplink (or tunnel) address as the source and a port from 49152 to 61439. The server's reply comes back addressed to that router address and port, not to `192.168.4.x`. The hook sees the reply before NAPT translates it, so the reply's destination is the router's own address and it passes. NAPT then rewrites it to the client. A packet that arrives already addressed to `192.168.4.x` cannot be a reply to anything the clients started, so dropping it removes only unsolicited traffic, for example a host on the hotel network that adds a route to `192.168.4.0/24` through the router.

The router's own traffic (DNS forwarding, SNTP, the WireGuard handshake) uses high source ports and is not affected.

Each drop adds one to `inbound_dropped` on the status API.

The uplink network must not itself use `192.168.4.0/24`. If it does, the router's uplink address is inside the client subnet and every packet the uplink sends to it is dropped; routing between two networks with the same addresses would not work in any case.

## DNS through the tunnel

When the peer is up, the DNS task rebinds its upstream socket to the WireGuard address. Forwarded queries then leave from inside the tunnel. That has two effects:

- Your DNS questions are encrypted along with everything else, and the uplink network cannot see them.
- A VPN provider's internal resolver, such as Proton's `10.2.0.1`, becomes reachable. Those addresses only exist inside the tunnel.

If a WireGuard file has a `DNS =` line with an IPv4 address, the importer makes it the upstream resolver. You can override it on the dashboard at any time.

The sinkhole always runs first. Blocked names never leave the router, through the tunnel or otherwise.

## IPv6 is compiled out

`CONFIG_LWIP_IPV6=n`. The router has no IPv6 address, does not route IPv6, and the DHCP and DNS paths are IPv4 only. With a v4-only tunnel, an IPv6 default route next to it would be a leak path. Without IPv6 in the stack, that path does not exist. AAAA queries are still answered: blocked names get `::`, other names are forwarded and the answer is passed through, but clients have no IPv6 connectivity through the router to use it.

mDNS queries in lwIP are also disabled (`CONFIG_LWIP_DNS_SUPPORT_MDNS_QUERIES=n`).

## Setup-mode DNS hijack

Until an uplink SSID is saved (factory state, or after a factory reset), the router answers every A query with `192.168.4.1`, every other type with an empty NOERROR, and redirects the operating systems' connectivity checks to the dashboard. This is what makes a phone show a sign-in page right after joining. Nothing is forwarded in this mode. Hijack answers are counted as queries, not as blocks. The moment an uplink SSID is saved, hijack mode ends.

## What the router keeps about you

| Data | Where | Lifetime |
| --- | --- | --- |
| Counts of DNS queries, blocks, forwards, failures, bypass drops | RAM | Until reboot |
| Last 8 blocked names | RAM | Until reboot |
| Names of blocked queries | Serial log (`blocked <name>`) | Only if something is reading the USB console |
| Names of forwarded queries | Not stored or logged | |
| Which client asked what | Not stored or logged | |
| Client count | RAM | Live |
| Wi-Fi passwords, WireGuard keys, custom lists | NVS flash, plaintext | Until changed or factory reset |
| Admin password | NVS flash, as a salted PBKDF2-HMAC-SHA256 hash, never in plaintext | Until changed or factory reset |
| Login sessions and failed-login counts per client address | RAM | Until reboot, logout or expiry |
| Addresses of failed logins | Serial log (`failed login from <address>`) | Only if something is reading the USB console |

There is no remote logging and no telemetry. The router's own outbound traffic is limited to: the Wi-Fi association with the uplink and its DHCP, SNTP to `pool.ntp.org` when the clock needs setting, the WireGuard handshake and tunnel to your endpoint, client DNS queries forwarded to your chosen upstream, and the router's own name lookups for `pool.ntp.org` and the endpoint hostname, which use the resolver the uplink network hands out over DHCP.
