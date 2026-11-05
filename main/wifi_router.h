#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define ROUTER_AP_IP_U32 0x0104A8C0u /* 192.168.4.1 in network order on little-endian */

esp_err_t wifi_router_start(void);
void wifi_router_apply_forwarding(void);
uint32_t wifi_router_ap_ip(void);
bool wifi_router_sta_has_ip(void);
/* Lock-free read for the lwIP forward hook: true while client NAPT is allowed. */
bool wifi_router_forwarding_allowed(void);
