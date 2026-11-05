# WireGuard

Cloakshrike is a WireGuard client with one peer. You paste a standard `wg-quick` client file into the dashboard (or send it to `POST /api/wg`). When the peer is up, all client IPv4 traffic goes through the tunnel and forwarded DNS is sent from the tunnel address.

The WireGuard implementation is the `esp_wireguard` component from [martin-ger/esp_wireguard_idf_5.5.x](https://github.com/martin-ger/esp_wireguard_idf_5.5.x), pinned in `dependencies.lock` to commit `02a24fad29365db09e0088df2f8c4414632fe35a`. It implements the Noise-based WireGuard protocol (Curve25519, ChaCha20-Poly1305, BLAKE2s) and needs a correct clock and one UDP socket.

## Importing a config

The importer is `config_import_wg_quick()` in `main/config_store.c`.

### Parsing rules

- The text is read line by line. Lines longer than 255 characters are split.
- Everything after `#` on a line is removed. `\r` is removed, so Windows line endings work.
- Blank lines are skipped.
- `[Interface]` and `[Peer]` start sections. Section names and keys are case-sensitive, as in `wg-quick`.
- A line starting with `[` without a closing `]` fails with `invalid section`.
- Lines without `=` are skipped. Key and value are trimmed.
- Unknown keys are ignored. This is how `MTU`, `Table`, `PreUp`, `PostUp`, `PreDown`, `PostDown`, `SaveConfig` and provider-specific comment lines pass through without errors.
- Before parsing, the private key, public key, preshared key, endpoint and address are cleared, keepalive is reset to 25 and port to 51820, so nothing from an older config survives.

### Keys the importer reads

| Section | Key | What is kept | Rules and errors |
| --- | --- | --- | --- |
| Interface | `PrivateKey` | Stored as `wg_priv` | Must be exactly 44 characters from `A-Z a-z 0-9 + / =`. Error: `PrivateKey must be a 44-character WireGuard key` |
| Interface | `Address` | First IPv4 token of a comma-separated list. The address is stored as `wg_addr`, the prefix becomes a dotted mask in `wg_mask` (no prefix means /32) | IPv6 tokens (anything containing `:`) are skipped. Prefix must be 0 to 32. Error: `Address must be an IPv4 CIDR, for example 10.8.0.2/32` |
| Interface | `DNS` | First IPv4 token, with any `/prefix` removed, becomes `up_dns` (the upstream resolver) | Only if it fits in 15 characters. An IPv6-only `DNS` line leaves the existing upstream as it was. Never an error |
| Peer | `PublicKey` | Stored as `wg_pub` | 44 characters as above. Error: `PublicKey must be a 44-character WireGuard key` |
| Peer | `PresharedKey` | Stored as `wg_psk` | Optional. If present it must be 44 characters. Error: `PresharedKey must be a 44-character key or omitted` |
| Peer | `Endpoint` | Host in `wg_end` (up to 120 characters), port in `wg_port` | `host` or `host:port`. Missing port means 51820. Port must be 1 to 65535. A value starting with `[` (bracketed IPv6) or containing more than one `:` is rejected. Error: `Endpoint must be host:port (IPv4 or hostname)` |
| Peer | `PersistentKeepalive` | `wg_keep` | 0 to 65535. Error: `bad PersistentKeepalive`. 0 is replaced with 25 when the tunnel starts |
| Peer | `AllowedIPs` | Ignored | The router always routes all client IPv4 traffic into the tunnel when it is up |

After the lines are parsed:

- Missing `[Interface]` or `[Peer]`: `need [Interface] and [Peer] sections`.
- Missing `Address` or `Endpoint`: `Address and Endpoint are required`.

On success the importer sets `wg_on`. The HTTP handler then overrides that with the request's `enabled` value (see below). Any error is returned to the browser as a `400` with the message, and nothing is saved.

### The enabled flag

- **Dashboard form**: the "Tunnel on" checkbox. Checked sends `enabled=1` and the tunnel is saved on. Unchecked sends nothing and the tunnel is saved **off**. The checkbox is checked by default.
- **JSON**: `"enabled": true` or `false`. If `enabled` is missing, the tunnel is saved on.

### Size limit

The whole request body must be under 4096 bytes. A normal client file is a few hundred bytes.

### After saving

The config is written to NVS, the response is sent, and the board reboots 800 ms later. The tunnel starts once the uplink has an IP.

## How the tunnel comes up

See [Architecture: WireGuard task](architecture.md#wireguard-task) for the full state machine. In short:

1. Wait for the uplink to get an IP.
2. If the config is incomplete or disabled, use plain NAT and wait.
3. Make sure the clock is set (SNTP against `pool.ntp.org`, up to 15 s, retried every 5 s on failure).
4. Initialise and connect. Endpoint lookup and handshake go out over the uplink.
5. Wait up to 20 s for the peer. On timeout, disconnect, wait 8 s, try again.
6. When the peer is up, make the tunnel the default route and turn forwarding and NAPT on.
7. Every 5 s, check when the server was last heard from. If that is longer ago than the handshake timeout (default 180 s), mark the tunnel down (the kill switch applies), tear it down, wait 8 s and start over. See [Privacy features: Dead server detection](privacy-features.md#dead-server-detection).
8. When the uplink drops, tear the tunnel down and start over when it returns.

Status messages you may see on the dashboard as "VPN note":

| Message | Meaning |
| --- | --- |
| `incomplete WireGuard config` | Tunnel enabled but a key, the endpoint or the address is missing |
| `time sync failed` | SNTP did not set the clock within 15 s. Retries every 5 s |
| `handshake failed` | `esp_wireguard_init` or `esp_wireguard_connect` returned an error. Retries after 8 s unless the init was left half-done |
| `tunnel init failed, reboot` | The component cannot be cleaned up after a failed init. Reboot the router to try again |
| `handshake timeout` | Connected but the peer did not respond within 20 s. Retries after 8 s |
| `upstream down` | The uplink lost its IP, so the tunnel was torn down |
| `peer not responding` | The tunnel was up, but nothing was heard from the server for longer than the handshake timeout. The router reconnects after 8 s |

The LED double-blinks while the peer is up, and the OLED shows `VPN up`. The dashboard line `VPN last heard <n> s ago` shows how long ago the server last answered; on a healthy tunnel with the default 25 s keepalive it stays below about 150 s.

## Using Proton VPN

Proton's WireGuard download is a standard `wg-quick` file and works on the free plan as well as paid plans.

1. Sign in to your Proton account on the web. Go to **Downloads**, then **WireGuard configuration**.
2. Pick a server and create a fresh file. Proton does not keep your private key, so an older download that no longer contains a `PrivateKey` line will not import.
3. Open the file, copy all of it, and paste it into the dashboard's WireGuard box with **Tunnel on** checked. Save.

How the importer treats a typical Proton file:

| Line | Result |
| --- | --- |
| `Address = 10.2.0.2/32` (sometimes followed by an IPv6 address) | Tunnel address `10.2.0.2`, mask `255.255.255.255`. The IPv6 part is skipped |
| `DNS = 10.2.0.1` | Upstream resolver becomes `10.2.0.1`. Queried from `10.2.0.2` once the peer is up |
| `Endpoint = <ip>:51820` | Endpoint and port |
| `AllowedIPs = 0.0.0.0/0, ::/0` | Ignored |
| Comment lines with server name, NetShield and other options | Ignored |

Proton's internal resolver addresses (`10.2.0.1`, and on some servers `10.3.0.1` or `10.5.0.1`) only answer from inside the tunnel. The DNS task binds to the tunnel address automatically once the peer is up. If name resolution fails with the peer up, set **Upstream DNS** on the dashboard to `1.1.1.1` and apply. The router's own blocklist runs either way.

Proton options such as NetShield, Moderate NAT and VPN Accelerator are not switches on this firmware. Proton's OpenVPN profiles and Smart Protocol are not used; only the WireGuard file is.

Never paste a private key into a chat, an issue tracker or a commit.

## Using your own VPS

`examples/vps-wg0.conf.example` is a server template and `examples/client.conf.example` is the matching router-side file. Both contain placeholders, not real keys.

### 1. Keys

On the server:

```sh
wg genkey | tee server.key | wg pubkey > server.pub
wg genkey | tee client.key | wg pubkey > client.pub
# optional
wg genpsk > psk.key
```

Each key is 44 base64 characters.

### 2. Server config (`/etc/wireguard/wg0.conf`)

```ini
[Interface]
Address = 10.8.0.1/24
ListenPort = 51820
PrivateKey = <contents of server.key>
PostUp = iptables -t nat -A POSTROUTING -o eth0 -j MASQUERADE
PostDown = iptables -t nat -D POSTROUTING -o eth0 -j MASQUERADE

[Peer]
PublicKey = <contents of client.pub>
# PresharedKey = <contents of psk.key>
AllowedIPs = 10.8.0.2/32
```

Replace `eth0` with the server's internet-facing interface. Enable forwarding with `sysctl -w net.ipv4.ip_forward=1` (and persist it in `/etc/sysctl.conf` or a file in `/etc/sysctl.d/`). Open UDP 51820 in the server's firewall and in your cloud provider's security group. Start it with `wg-quick up wg0`.

The server only needs to allow the router's single tunnel address (`10.8.0.2/32`). It does not need a route for `192.168.4.0/24`, because the router NATs its clients to `10.8.0.2` before encrypting.

### 3. Router config

```ini
[Interface]
PrivateKey = <contents of client.key>
Address = 10.8.0.2/32
DNS = 1.1.1.1

[Peer]
PublicKey = <contents of server.pub>
# PresharedKey = <contents of psk.key>
Endpoint = vpn.example.com:51820
AllowedIPs = 0.0.0.0/0
PersistentKeepalive = 25
```

Paste it into the dashboard with **Tunnel on** checked.

### 4. Check it

On the server, `wg show` lists a recent handshake for the router's public key. On the dashboard, "VPN up" appears and "NAT on". A "what is my IP" site on a phone shows the VPS address.

### Notes

- `PersistentKeepalive = 25` (the default when unset) keeps the NAT mapping in front of the router open, so the server can reach the router at any time.
- The endpoint must be reachable over UDP from the uplink network. Some guest networks block UDP to unusual ports; using a commonly open port on the server can help.
- Only IPv4 endpoints and hostnames are accepted. An IPv6 literal endpoint is rejected.
- If you set `DNS` to a resolver that only listens inside your tunnel (for example `10.8.0.1` running a DNS server), it works the same way as Proton's: the router queries it from `10.8.0.2` once the peer is up.

## Rotating keys

If the board is lost or the key was exposed, remove the router's public key from the server (`[Peer]` section) or revoke the config in your Proton account, generate a new pair, and paste the new file. Keys are stored in plaintext flash. See [Security](security.md).
