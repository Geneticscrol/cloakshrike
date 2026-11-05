#include "dns_filter.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#include "config_store.h"
#include "status.h"
#include "wifi_router.h"

static const char *TAG = "dns";

#define DNS_PORT 53
#define DNS_MAX 512
#define DNS_PENDING 8

typedef struct {
    bool used;
    uint16_t id;
    uint32_t addr;
    uint16_t port;
    int64_t expires_us;
} pending_t;

static int read_name(const uint8_t *pkt, int pkt_len, int offset, char *out, size_t out_len, int *consumed)
{
    int pos = offset;
    int written = 0;
    int jumps = 0;
    int end = -1;

    out[0] = '\0';
    while (pos < pkt_len && jumps < 8) {
        uint8_t label = pkt[pos];
        if (label == 0) {
            if (end < 0) {
                end = pos + 1;
            }
            break;
        }
        if ((label & 0xC0) == 0xC0) {
            if (pos + 1 >= pkt_len) {
                return -1;
            }
            if (end < 0) {
                end = pos + 2;
            }
            pos = ((label & 0x3F) << 8) | pkt[pos + 1];
            jumps++;
            continue;
        }
        if (label & 0xC0) {
            return -1;
        }
        if (pos + 1 + label > pkt_len) {
            return -1;
        }
        if (written && written < (int)out_len - 1) {
            out[written++] = '.';
        }
        for (int i = 0; i < label; i++) {
            char c = (char)pkt[pos + 1 + i];
            if (c >= 'A' && c <= 'Z') {
                c = (char)(c + 32);
            }
            if (written < (int)out_len - 1) {
                out[written++] = c;
            }
        }
        pos += 1 + label;
    }
    out[written] = '\0';
    if (end < 0) {
        return -1;
    }
    *consumed = end;
    return 0;
}

static int write_answer(uint8_t *out, int cap, const uint8_t *query, int qend, uint16_t qtype,
                        const uint8_t *rdata, uint16_t rdlen)
{
    if (qend < 12 || qend > cap - 16) {
        return -1;
    }
    memcpy(out, query, qend);
    out[2] = 0x81;
    out[3] = 0x80;
    out[6] = 0x00;
    out[7] = (rdata && rdlen) ? 0x01 : 0x00;
    out[8] = out[9] = out[10] = out[11] = 0;
    if (!rdata || rdlen == 0) {
        return qend;
    }
    int at = qend;
    if (at + 12 + rdlen > cap) {
        return -1;
    }
    out[at++] = 0xC0;
    out[at++] = 0x0C;
    out[at++] = (uint8_t)(qtype >> 8);
    out[at++] = (uint8_t)(qtype & 0xFF);
    out[at++] = 0x00;
    out[at++] = 0x01;
    out[at++] = 0x00;
    out[at++] = 0x00;
    out[at++] = 0x01;
    out[at++] = 0x2C;
    out[at++] = (uint8_t)(rdlen >> 8);
    out[at++] = (uint8_t)(rdlen & 0xFF);
    memcpy(out + at, rdata, rdlen);
    return at + rdlen;
}

static void remember(pending_t *table, uint16_t id, uint32_t addr, uint16_t port)
{
    int slot = 0;
    int64_t oldest = INT64_MAX;
    for (int i = 0; i < DNS_PENDING; i++) {
        if (!table[i].used) {
            slot = i;
            break;
        }
        if (table[i].expires_us < oldest) {
            oldest = table[i].expires_us;
            slot = i;
        }
    }
    table[slot].used = true;
    table[slot].id = id;
    table[slot].addr = addr;
    table[slot].port = port;
    table[slot].expires_us = esp_timer_get_time() + 3000000;
}

static int find_pending(pending_t *table, uint16_t id, uint32_t *addr, uint16_t *port)
{
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < DNS_PENDING; i++) {
        if (!table[i].used) {
            continue;
        }
        if (table[i].expires_us < now) {
            table[i].used = false;
            continue;
        }
        if (table[i].id == id) {
            *addr = table[i].addr;
            *port = table[i].port;
            table[i].used = false;
            return 0;
        }
    }
    return -1;
}

static int set_nonblock(int sock)
{
    int flags = fcntl(sock, F_GETFL, 0);
    return fcntl(sock, F_SETFL, flags | O_NONBLOCK);
}

/* Upstream queries use their own socket so a Proton DNS address such as
 * 10.2.0.1 is sent from the tunnel address once WireGuard is up. */
static int open_upstream(uint32_t addr, uint32_t *bound)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        return -1;
    }
    set_nonblock(sock);
    struct sockaddr_in local = {0};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = addr;
    if (bind(sock, (struct sockaddr *)&local, sizeof(local)) != 0) {
        if (addr == 0) {
            close(sock);
            return -1;
        }
        local.sin_addr.s_addr = 0;
        if (bind(sock, (struct sockaddr *)&local, sizeof(local)) != 0) {
            close(sock);
            return -1;
        }
        *bound = 0;
        return sock;
    }
    *bound = addr;
    return sock;
}

static uint32_t tunnel_bind_addr(void)
{
    router_status_t st;
    status_get(&st);
    if (!st.wg_up) {
        return 0;
    }
    const app_config_t *cfg = config_get();
    uint32_t addr = inet_addr(cfg->wg_address);
    if (addr == INADDR_NONE) {
        return 0;
    }
    return addr;
}

static int s_listen = -1;

static void dns_task(void *arg)
{
    (void)arg;
    s_listen = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_listen < 0) {
        ESP_LOGE(TAG, "socket failed");
        vTaskDelete(NULL);
        return;
    }
    int yes = 1;
    setsockopt(s_listen, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in local = {0};
    local.sin_family = AF_INET;
    local.sin_port = htons(DNS_PORT);
    /* Only the SoftAP address. The uplink and tunnel sides never reach this
       socket, and the IP input hook drops their port-53 packets as well. */
    local.sin_addr.s_addr = ROUTER_AP_IP_U32;
    if (bind(s_listen, (struct sockaddr *)&local, sizeof(local)) != 0) {
        ESP_LOGE(TAG, "bind 192.168.4.1:53 failed errno %d", errno);
        close(s_listen);
        vTaskDelete(NULL);
        return;
    }
    set_nonblock(s_listen);

    uint32_t bound = 0xFFFFFFFFu;
    int64_t bind_retry_us = 0;
    int up_sock = -1;
    uint8_t rx[DNS_MAX];
    uint8_t tx[DNS_MAX];
    pending_t pending[DNS_PENDING] = {0};
    ESP_LOGI(TAG, "listening on 192.168.4.1:53");

    while (1) {
        uint32_t want = tunnel_bind_addr();
        int64_t now = esp_timer_get_time();
        if (up_sock < 0 || (want != bound && now >= bind_retry_us)) {
            if (up_sock >= 0) {
                close(up_sock);
            }
            up_sock = open_upstream(want, &bound);
            if (up_sock < 0) {
                ESP_LOGE(TAG, "upstream socket failed");
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
            if (want != 0 && bound == 0) {
                bind_retry_us = esp_timer_get_time() + 2000000;
            }
            ESP_LOGI(TAG, "upstream DNS source %s", bound ? "tunnel" : "uplink");
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s_listen, &rfds);
        FD_SET(up_sock, &rfds);
        int maxfd = s_listen > up_sock ? s_listen : up_sock;
        struct timeval tv = {.tv_sec = 0, .tv_usec = 400000};
        int ready = select(maxfd + 1, &rfds, NULL, NULL, &tv);
        if (ready < 0) {
            continue;
        }
        if (ready > 0 && FD_ISSET(up_sock, &rfds)) {
            struct sockaddr_in from = {0};
            socklen_t from_len = sizeof(from);
            int len = recvfrom(up_sock, rx, sizeof(rx), 0, (struct sockaddr *)&from, &from_len);
            if (len >= 12) {
                uint16_t id = (uint16_t)((rx[0] << 8) | rx[1]);
                uint32_t addr = 0;
                uint16_t port = 0;
                if (find_pending(pending, id, &addr, &port) == 0) {
                    struct sockaddr_in dest = {0};
                    dest.sin_family = AF_INET;
                    dest.sin_addr.s_addr = addr;
                    dest.sin_port = port;
                    sendto(s_listen, rx, len, 0, (struct sockaddr *)&dest, sizeof(dest));
                }
            }
        }
        if (ready <= 0 || !FD_ISSET(s_listen, &rfds)) {
            continue;
        }

        struct sockaddr_in from = {0};
        socklen_t from_len = sizeof(from);
        int len = recvfrom(s_listen, rx, sizeof(rx), 0, (struct sockaddr *)&from, &from_len);
        if (len < 12 || (rx[2] & 0x80)) {
            continue;
        }
        /* Answer clients on the SoftAP subnet only. */
        if ((ntohl(from.sin_addr.s_addr) & 0xFFFFFF00u) != 0xC0A80400u) {
            continue;
        }

        const app_config_t *cfg = config_get();
        char name[256];
        int qend = 0;
        if (read_name(rx, len, 12, name, sizeof(name), &qend) != 0 || qend + 4 > len) {
            continue;
        }
        uint16_t qtype = (uint16_t)((rx[qend] << 8) | rx[qend + 1]);
        qend += 4;

        bool hijack = cfg->sta_ssid[0] == '\0';
        bool blocked = !hijack && config_domain_blocked(name);

        if (hijack || blocked) {
            const uint8_t sink_a[4] = {0, 0, 0, 0};
            const uint8_t portal_a[4] = {192, 168, 4, 1};
            const uint8_t sink_aaaa[16] = {0};
            const uint8_t *rdata = NULL;
            uint16_t rdlen = 0;
            if (qtype == 1) {
                rdata = hijack ? portal_a : sink_a;
                rdlen = 4;
            } else if (qtype == 28 && blocked) {
                rdata = sink_aaaa;
                rdlen = 16;
            }
            int out_len = write_answer(tx, sizeof(tx), rx, qend, qtype, rdata, rdlen);
            if (out_len > 0) {
                sendto(s_listen, tx, out_len, 0, (struct sockaddr *)&from, sizeof(from));
            }
            status_add_dns(blocked, false, false, blocked ? name : NULL);
            if (blocked) {
                ESP_LOGI(TAG, "blocked %s", name);
            }
            continue;
        }

        struct sockaddr_in up = {0};
        up.sin_family = AF_INET;
        up.sin_port = htons(DNS_PORT);
        up.sin_addr.s_addr = inet_addr(cfg->upstream_dns);
        if (up.sin_addr.s_addr == INADDR_NONE) {
            up.sin_addr.s_addr = inet_addr("1.1.1.1");
        }
        uint16_t id = (uint16_t)((rx[0] << 8) | rx[1]);
        remember(pending, id, from.sin_addr.s_addr, from.sin_port);
        if (sendto(up_sock, rx, len, 0, (struct sockaddr *)&up, sizeof(up)) < 0) {
            status_add_dns(false, false, true, NULL);
        } else {
            status_add_dns(false, true, false, NULL);
        }
    }
}

esp_err_t dns_filter_start(void)
{
    if (xTaskCreate(dns_task, "dns", 7168, NULL, 5, NULL) != pdPASS) {
        return ESP_FAIL;
    }
    return ESP_OK;
}
