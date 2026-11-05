# FAQ

### What does Cloakshrike actually do?

It turns a Shrike-Fi into a small 2.4 GHz router. Your devices join its Wi-Fi, it joins a normal Wi-Fi network, and in between it blocks ad and tracker domains, stops devices from going around that filter, and optionally sends everything through a WireGuard VPN with a kill switch.

### Do my devices need any app or setup?

No. Joining the router's Wi-Fi is enough. DHCP gives every device the router as its DNS server, and the WireGuard tunnel runs on the router, so a phone with no VPN app is still covered.

### How many devices can connect?

Four at a time. That limit is set in `main/wifi_router.c`.

### Does it work with 5 GHz networks?

No. The ESP32-S3 radio is 2.4 GHz only, for both the hotspot and the uplink.

### Can I use it with a phone hotspot as the uplink?

Yes, as long as the phone hotspot is on 2.4 GHz. Save the hotspot's name and password as the uplink.

### Which VPNs work?

Any WireGuard server: your own VPS, Proton VPN's WireGuard configs, or any provider that gives you a standard `wg-quick` client file with an IPv4 address and an IPv4 or hostname endpoint. OpenVPN, IKEv2 and proprietary protocols are not supported.

### Does Proton VPN's free plan work?

The free plan offers WireGuard configuration downloads, and those are standard files. See [WireGuard: Using Proton VPN](wireguard.md#using-proton-vpn).

### Is my DNS private when the tunnel is up?

Yes. When the peer is up, the router sends forwarded DNS from its tunnel address, so queries travel inside the tunnel to your chosen upstream. Blocked names never leave the router at all.

### Is my DNS private without a tunnel?

Forwarded queries go to the upstream resolver (default `1.1.1.1`) as plain DNS over the uplink, so the local network can see them. Use the tunnel on networks you do not trust.

### What happens if the VPN drops?

With the kill switch on (the default), every packet your devices try to send through the router is dropped while the tunnel is down, so nothing leaves over the uplink unencrypted. The dashboard keeps working. When the tunnel is back, internet resumes. See [Privacy features: Kill switch](privacy-features.md#kill-switch).

### What if the VPN server dies but the hotel Wi-Fi keeps working?

The router checks every 5 seconds when it last heard from the server. If that is longer ago than the handshake timeout (180 seconds by default, settable from 150 to 3600 on the dashboard), it marks the tunnel down, the kill switch takes over, and it reconnects every 8 seconds until the server answers. See [Privacy features: Dead server detection](privacy-features.md#dead-server-detection).

### Can someone on the hotel network reach my devices or the dashboard?

No. Packets from the uplink or the tunnel addressed to your devices' subnet, or to the router's dashboard and DNS ports, are dropped before NAT or any service sees them. Replies to connections your devices opened still arrive normally. See [Privacy features: Inbound filter](privacy-features.md#inbound-filter-nothing-upstream-reaches-the-clients).

### Why does the kill switch not apply when I disable the tunnel?

The kill switch protects a tunnel you have configured and enabled. With the tunnel disabled or incomplete, the router acts as a normal NAT router with ad blocking.

### A site is broken. How do I unblock it?

Look at `Recent` on the dashboard to see what was just blocked, then add that name, or `*.domain`, to the allow list in **Custom domains**. The allow list overrides everything.

### Can I load a bigger blocklist like StevenBlack or OISD?

Not as-is. Those lists are far larger than the RAM and flash budget. You can add up to 16 custom names, or add entries to `main/blocklist.c` and rebuild.

### Why is IPv6 not supported?

It is compiled out on purpose so that no client traffic can route around the IPv4 tunnel.

### Why can my phone's "Private DNS" not connect?

The router drops DNS-over-TLS (port 853) and DNS-over-HTTPS to well-known resolver addresses, and sinkholes well-known DoH hostnames, so devices fall back to the router's DNS. Set Private DNS to automatic or off.

### How fast is it?

Expect roughly 5 to 15 Mbit/s with plain NAT and 2 to 8 Mbit/s through WireGuard, shared by all clients. Browsing feels quick. See [Throughput](../README.md#throughput).

### Does it use the FPGA?

No. The FPGA link pins (GPIO 8 to 13) are not touched.

### How do I update the firmware?

Build and flash over USB. There is no over-the-air update. Settings survive a normal flash.

### How do I reset it?

Hold BOOT for about 5 seconds while it is running, or press **Factory reset** on the dashboard. It returns to `ShrikeFi` / `shrikevpn` with no uplink, no tunnel and no admin password, and the next dashboard visit shows first-run setup.

### Does it ever go to sleep by itself?

No. Deep sleep only happens when you press **Deep sleep** on the dashboard. BOOT wakes it.

### Is the admin page password protected?

Yes. On first boot the dashboard asks you to choose an admin password (8 to 64 characters). After that, the dashboard and every API route need it, except the answers to phones' captive-portal checks. Logins last 12 hours or until a reboot. Wrong guesses are rate-limited. See [Usage: Logging in](usage.md#logging-in) and [Security](security.md#login).

### What is the default admin password?

There is none. A new or factory-reset router shows a setup page where the first visitor chooses it, so set it right after you first join the hotspot.

### I forgot the admin password.

Hold BOOT for about 5 seconds while the router is running. That is a full factory reset: the uplink, hotspot settings and WireGuard config are erased too.

### Is the admin password the same as the hotspot password?

No. The hotspot password (`shrikevpn` by default) lets devices join the Wi-Fi. The admin password guards the settings. Change both.

### Why is there no HTTPS on the dashboard?

A certificate the phone does not trust would break the captive portal and show warnings. The dashboard is only reachable from the hotspot, so keep a hotspot password set: WPA2 then encrypts the link the admin password crosses.

### How much flash does the board have, and why is the firmware built for 4 MB?

Vicharak's hardware overview and flashing guide say 4 MB (a W25Q32JV), while the v1 r0.3 schematic shows an ESP32-S3FN8, which has 8 MB. The firmware is built for the smaller size, which works on both; it needs about 3.1 MB. See [Hardware: Flash size](hardware.md#flash-size).

### Can I run it on a different ESP32-S3 board?

Yes. Change the LED, button and OLED pins and the flash size. See [Hardware: Running on another ESP32-S3 board](hardware.md#running-on-another-esp32-s3-board).

### Does it collect any data?

No. There is no telemetry or remote logging. DNS counters and the last 8 blocked names stay in RAM until reboot. See [Privacy features: What the router keeps about you](privacy-features.md#what-the-router-keeps-about-you).
