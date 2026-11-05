#include <stdint.h>
#include "check.h"
#include "pkt_filter.h"

static void mk(uint8_t *ip, uint8_t proto, uint32_t src, uint32_t dst, uint16_t sport, uint16_t dport)
{
    memset(ip, 0, 40);
    ip[0] = 0x45;
    ip[9] = proto;
    for (int i = 0; i < 4; i++) {
        ip[12 + i] = (uint8_t)(src >> (24 - 8 * i));
        ip[16 + i] = (uint8_t)(dst >> (24 - 8 * i));
    }
    ip[20] = (uint8_t)(sport >> 8);
    ip[21] = (uint8_t)sport;
    ip[22] = (uint8_t)(dport >> 8);
    ip[23] = (uint8_t)dport;
}

#define TCP 6
#define UDP 17
#define ICMP 1
#define CLIENT 0xC0A80402u   /* 192.168.4.2 */
#define AP 0xC0A80401u       /* 192.168.4.1 */
#define STA 0x0A000005u      /* 10.0.0.5, uplink address */
#define WEB 0x5DB8D822u      /* 93.184.216.34 */
#define CF 0x01010101u       /* 1.1.1.1 */

int main(void)
{
    uint8_t p[40];
    pf_reason_t r;

    /* Kill switch: every forwarded packet is dropped, any protocol, either direction. */
    mk(p, TCP, CLIENT, WEB, 50000, 443);
    CHECK(pf_forward(p, 40, WEB, false, false, &r) == PF_DROP && r == PF_REASON_KILL_SWITCH);
    mk(p, ICMP, CLIENT, WEB, 0, 0);
    CHECK(pf_forward(p, 40, WEB, false, true, &r) == PF_DROP && r == PF_REASON_KILL_SWITCH);
    mk(p, UDP, WEB, CLIENT, 443, 50000);
    CHECK(pf_forward(p, 40, CLIENT, false, false, &r) == PF_DROP);
    CHECK(pf_forward(NULL, 0, WEB, false, false, &r) == PF_DROP);

    /* Forwarding allowed: ordinary traffic passes. */
    mk(p, TCP, CLIENT, WEB, 50000, 443);
    CHECK(pf_forward(p, 40, WEB, true, true, &r) == PF_PASS && r == PF_REASON_NONE);
    CHECK(pf_forward(p, 40, WEB, true, false, &r) == PF_PASS);

    /* DNS bypass rules apply only when blocking is on. */
    mk(p, UDP, CLIENT, WEB, 50000, 53);
    CHECK(pf_forward(p, 40, WEB, true, true, &r) == PF_DROP && r == PF_REASON_DNS_BYPASS);
    CHECK(pf_forward(p, 40, WEB, true, false, &r) == PF_PASS);
    mk(p, TCP, CLIENT, CF, 50000, 443);
    CHECK(pf_forward(p, 40, CF, true, true, &r) == PF_DROP && r == PF_REASON_DNS_BYPASS);
    mk(p, TCP, CLIENT, CF, 50000, 853);
    CHECK(pf_forward(p, 40, CF, true, true, &r) == PF_DROP);
    mk(p, TCP, CLIENT, CF, 50000, 80);
    CHECK(pf_forward(p, 40, CF, true, true, &r) == PF_PASS);
    /* A reply from a DNS server to a client (source port 53) is not a bypass. */
    mk(p, UDP, WEB, CLIENT, 53, 50000);
    CHECK(pf_forward(p, 40, CLIENT, true, true, &r) == PF_PASS);
    /* Non-first fragment has no port header. */
    mk(p, UDP, CLIENT, WEB, 50000, 53);
    p[7] = 0x10;
    CHECK(pf_forward(p, 40, WEB, true, true, &r) == PF_PASS);

    /* Inbound on the uplink or tunnel: anything addressed to the client subnet is dropped. */
    mk(p, TCP, WEB, CLIENT, 4444, 22);
    CHECK(pf_input_drop(p, 40, false, &r) && r == PF_REASON_INBOUND_LAN);
    mk(p, UDP, WEB, AP, 4444, 53);
    CHECK(pf_input_drop(p, 40, false, &r) && r == PF_REASON_INBOUND_LAN);
    mk(p, ICMP, WEB, 0xC0A804FFu, 0, 0);
    CHECK(pf_input_drop(p, 40, false, &r));
    /* Dashboard and DNS ports on the uplink address are dropped. */
    mk(p, TCP, WEB, STA, 4444, 80);
    CHECK(pf_input_drop(p, 40, false, &r) && r == PF_REASON_INBOUND_ADMIN);
    mk(p, UDP, WEB, STA, 4444, 53);
    CHECK(pf_input_drop(p, 40, false, &r) && r == PF_REASON_INBOUND_ADMIN);
    /* NAT return traffic (to the uplink address, high port) passes, so NAT keeps working. */
    mk(p, TCP, WEB, STA, 443, 50123);
    CHECK(!pf_input_drop(p, 40, false, &r) && r == PF_REASON_NONE);
    mk(p, UDP, CF, STA, 53, 61000);
    CHECK(!pf_input_drop(p, 40, false, &r));
    /* WireGuard handshake responses from the server pass. */
    mk(p, UDP, WEB, STA, 51820, 49200);
    CHECK(!pf_input_drop(p, 40, false, &r));
    /* The SoftAP side is not filtered by this hook. */
    mk(p, TCP, CLIENT, AP, 50000, 80);
    CHECK(!pf_input_drop(p, 40, true, &r));
    /* Malformed input is left to lwIP's own checks. */
    CHECK(!pf_input_drop(p, 10, false, &r));

    /* Resolver table lookups. */
    CHECK(pf_is_resolver_addr(0x08080808u));
    CHECK(!pf_is_resolver_addr(WEB));

    TEST_MAIN_END("pkt_filter");
}
