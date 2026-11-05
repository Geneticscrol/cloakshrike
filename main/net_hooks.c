#include "lwip/netif.h"
#include "lwip/pbuf.h"

#include <stdbool.h>
#include <stdint.h>

#include "config_store.h"
#include "pkt_filter.h"
#include "status.h"
#include "wifi_router.h"

/*
 * lwIP hooks. Both run on the tcpip thread, so they must not block:
 * no mutexes, only plain or atomic reads and atomic counter updates.
 */

void shrike_filter_keep(void)
{
}

int shrike_can_forward(struct pbuf *p, u32_t dest_hostorder)
{
    const uint8_t *ip = (p && p->payload) ? (const uint8_t *)p->payload : NULL;
    size_t len = p ? p->len : 0;
    pf_reason_t reason;
    int verdict = pf_forward(ip, len, dest_hostorder, wifi_router_forwarding_allowed(),
                             config_block_enabled(), &reason);
    if (verdict == PF_DROP) {
        if (reason == PF_REASON_DNS_BYPASS) {
            status_note_bypass();
        } else {
            status_note_killed();
        }
    }
    return verdict;
}

int shrike_ip4_input(struct pbuf *p, struct netif *inp)
{
    if (p == NULL || inp == NULL || p->payload == NULL) {
        return 0;
    }
    const ip4_addr_t *own = netif_ip4_addr(inp);
    /* The SoftAP side and lwIP's own loopback are trusted; everything else
       (station uplink, WireGuard tunnel) is filtered. */
    bool from_ap = ip4_addr_get_u32(own) == ROUTER_AP_IP_U32 || ip4_addr_isloopback(own);
    pf_reason_t reason;
    if (pf_input_drop((const uint8_t *)p->payload, p->len, from_ap, &reason)) {
        status_note_inbound_drop();
        pbuf_free(p);
        return 1;
    }
    return 0;
}
