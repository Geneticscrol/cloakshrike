#pragma once

/* Included by lwIP while it is built. Keep this header free of app types. */
struct pbuf;
struct netif;

int shrike_can_forward(struct pbuf *p, u32_t dest_hostorder);
int shrike_ip4_input(struct pbuf *p, struct netif *inp);

#define LWIP_HOOK_IP4_CANFORWARD(pkt, dest_addr) shrike_can_forward((pkt), (dest_addr))
#define LWIP_HOOK_IP4_INPUT(pbuf, input_netif) shrike_ip4_input((pbuf), (input_netif))
