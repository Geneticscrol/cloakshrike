#pragma once

/*
 * Packet decisions used by the lwIP hooks. Pure functions over raw IPv4
 * header bytes so they can be unit-tested on a host.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 192.168.4.0/24, host byte order. */
#define PF_AP_NET_HOST 0xC0A80400u
#define PF_AP_MASK_HOST 0xFFFFFF00u

#define PF_PASS (-1)
#define PF_DROP 0

typedef enum {
    PF_REASON_NONE = 0,
    PF_REASON_KILL_SWITCH,   /* forwarding gated off (kill switch or no uplink) */
    PF_REASON_DNS_BYPASS,    /* port 53, or 443/853 to a known resolver */
    PF_REASON_INBOUND_LAN,   /* uplink or tunnel packet addressed to the client subnet */
    PF_REASON_INBOUND_ADMIN, /* uplink or tunnel packet to the router's HTTP or DNS port */
} pf_reason_t;

bool pf_is_resolver_addr(uint32_t addr_host);

/*
 * Forward decision for lwIP's IP4_CANFORWARD hook.
 * forwarding_allowed is false while the kill switch or a missing uplink
 * keeps client NAT off. block_dns is the blocklist switch.
 * Returns PF_DROP or PF_PASS and sets *reason when it drops.
 */
int pf_forward(const uint8_t *ip, size_t len, uint32_t dest_host,
               bool forwarding_allowed, bool block_dns, pf_reason_t *reason);

/*
 * Input decision for lwIP's IP4_INPUT hook. Runs before NAPT translates a
 * reply, so a genuine NAT reply on the uplink or tunnel is still addressed to
 * that interface, never to 192.168.4.0/24.
 * from_ap is true when the packet arrived on the SoftAP interface.
 * Returns true when the packet must be dropped.
 */
bool pf_input_drop(const uint8_t *ip, size_t len, bool from_ap, pf_reason_t *reason);
