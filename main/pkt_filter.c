#include "pkt_filter.h"

/* Resolver anycast addresses. Port 443/853 to these is DoH or DoT, not a website. */
static const uint32_t RESOLVERS[] = {
    0x01010101u, /* 1.1.1.1 */
    0x01010102u, /* 1.1.1.2 */
    0x01010103u, /* 1.1.1.3 */
    0x01000001u, /* 1.0.0.1 */
    0x01000002u, /* 1.0.0.2 */
    0x01000003u, /* 1.0.0.3 */
    0x08080808u, /* 8.8.8.8 */
    0x08080404u, /* 8.8.4.4 */
    0x09090909u, /* 9.9.9.9 */
    0x0909090Au, /* 9.9.9.10 */
    0x95707070u, /* 149.112.112.112 */
    0x5E8C0E0Eu, /* 94.140.14.14 */
    0x5E8C0F0Fu, /* 94.140.15.15 */
    0xD043DEDEu, /* 208.67.222.222 */
    0xD043DCDCu, /* 208.67.220.220 */
    0x2D5A1C00u, /* 45.90.28.0 */
    0x2D5A1E00u, /* 45.90.30.0 */
    0xC2F20202u, /* 194.242.2.2 */
};

bool pf_is_resolver_addr(uint32_t addr_host)
{
    for (size_t i = 0; i < sizeof(RESOLVERS) / sizeof(RESOLVERS[0]); i++) {
        if (RESOLVERS[i] == addr_host) {
            return true;
        }
    }
    return false;
}

static uint32_t rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* Returns the IPv4 header length, or 0 if the bytes are not a usable IPv4 header. */
static unsigned header_len(const uint8_t *ip, size_t len)
{
    if (ip == NULL || len < 20 || (ip[0] >> 4) != 4) {
        return 0;
    }
    unsigned ihl = (unsigned)(ip[0] & 0x0f) * 4u;
    if (ihl < 20 || len < ihl) {
        return 0;
    }
    return ihl;
}

/* Destination port for TCP or UDP, or -1. Non-first fragments have no port. */
static int dest_port(const uint8_t *ip, size_t len, unsigned ihl, uint8_t *proto_out)
{
    uint8_t proto = ip[9];
    *proto_out = proto;
    if (proto != 6 && proto != 17) {
        return -1;
    }
    uint16_t frag = (uint16_t)(((ip[6] & 0x1f) << 8) | ip[7]);
    if (frag != 0 || len < ihl + 4) {
        return -1;
    }
    return (ip[ihl + 2] << 8) | ip[ihl + 3];
}

int pf_forward(const uint8_t *ip, size_t len, uint32_t dest_host,
               bool forwarding_allowed, bool block_dns, pf_reason_t *reason)
{
    pf_reason_t r = PF_REASON_NONE;
    int verdict = PF_PASS;

    if (!forwarding_allowed) {
        /* Kill switch: nothing is forwarded in either direction. */
        r = PF_REASON_KILL_SWITCH;
        verdict = PF_DROP;
    } else if (block_dns) {
        unsigned ihl = header_len(ip, len);
        if (ihl) {
            uint8_t proto;
            int dport = dest_port(ip, len, ihl, &proto);
            if (dport == 53 || ((dport == 443 || dport == 853) && pf_is_resolver_addr(dest_host))) {
                r = PF_REASON_DNS_BYPASS;
                verdict = PF_DROP;
            }
        }
    }
    if (reason) {
        *reason = r;
    }
    return verdict;
}

bool pf_input_drop(const uint8_t *ip, size_t len, bool from_ap, pf_reason_t *reason)
{
    pf_reason_t r = PF_REASON_NONE;
    if (!from_ap) {
        unsigned ihl = header_len(ip, len);
        if (ihl) {
            uint32_t dst = rd32(ip + 16);
            if ((dst & PF_AP_MASK_HOST) == PF_AP_NET_HOST) {
                r = PF_REASON_INBOUND_LAN;
            } else {
                uint8_t proto;
                int dport = dest_port(ip, len, ihl, &proto);
                if ((proto == 6 && dport == 80) || (proto == 17 && dport == 53)) {
                    r = PF_REASON_INBOUND_ADMIN;
                }
            }
        }
    }
    if (reason) {
        *reason = r;
    }
    return r != PF_REASON_NONE;
}
