#include "wg_link.h"

#include <string.h>
#include <time.h>
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_wireguard.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "lwip/sys.h"
#include "wireguard.h" /* esp_wireguard internals: peer timestamps */

#include "config_store.h"
#include "status.h"
#include "wg_health.h"
#include "wifi_router.h"

static const char *TAG = "wg";

#define BIT_STA_UP BIT0
#define BIT_STA_DOWN BIT1

static EventGroupHandle_t s_events;
static bool s_sntp_started;
static bool s_broken;

static bool sync_time(void)
{
    time_t now = 0;
    time(&now);
    if (now > 1700000000) {
        status_set_wg(false, true, "");
        return true;
    }
    if (!s_sntp_started) {
        esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
        esp_err_t err = esp_netif_sntp_init(&config);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(TAG, "sntp init %s", esp_err_to_name(err));
            status_set_wg(false, false, "time sync failed");
            return false;
        }
        s_sntp_started = true;
    }
    esp_err_t wait = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(15000));
    time(&now);
    if (wait != ESP_OK || now < 1700000000) {
        ESP_LOGW(TAG, "clock not synced");
        status_set_wg(false, false, "time sync failed");
        return false;
    }
    status_set_wg(false, true, "");
    ESP_LOGI(TAG, "clock synced");
    return true;
}

#define HEALTH_POLL_MS 5000

/* Seconds since the peer last showed life, or WG_AGE_UNKNOWN. Reads 32-bit
   fields that the tcpip thread updates; a torn read is not possible on this CPU. */
static uint32_t peer_age_ms(const wireguard_ctx_t *ctx)
{
    if (!ctx->netif || !ctx->netif->state) {
        return WG_AGE_UNKNOWN;
    }
    const struct wireguard_device *dev = (const struct wireguard_device *)ctx->netif->state;
    uint32_t now = sys_now();
    uint32_t best = WG_AGE_UNKNOWN;
    for (int i = 0; i < WIREGUARD_MAX_PEERS; i++) {
        const struct wireguard_peer *p = &dev->peers[i];
        if (!p->valid) {
            continue;
        }
        uint32_t age = wg_life_age_ms(now, p->last_rx, p->curr_keypair.valid, p->curr_keypair.keypair_millis);
        if (age < best) {
            best = age;
        }
    }
    return best;
}

/* Returns true when the uplink went down, false when the peer went stale. */
static bool watch_tunnel(wireguard_ctx_t *ctx)
{
    while (1) {
        EventBits_t bits = xEventGroupWaitBits(s_events, BIT_STA_DOWN, pdTRUE, pdTRUE,
                                               pdMS_TO_TICKS(HEALTH_POLL_MS));
        if (bits & BIT_STA_DOWN) {
            return true;
        }
        const app_config_t *cfg = config_get();
        uint32_t keepalive = cfg->wg_keepalive ? cfg->wg_keepalive : 25;
        uint32_t timeout_s = wg_effective_timeout_s(cfg->wg_stale_s, keepalive);
        uint32_t age = peer_age_ms(ctx);
        bool keys_ok = esp_wireguardif_peer_is_up(ctx) == ESP_OK;
        status_set_wg_age(age == WG_AGE_UNKNOWN ? -1 : (int32_t)(age / 1000));
        if (!keys_ok || wg_is_stale(age, timeout_s)) {
            ESP_LOGW(TAG, "peer silent for %lds (limit %lus), tunnel down",
                     age == WG_AGE_UNKNOWN ? -1L : (long)(age / 1000), (unsigned long)timeout_s);
            return false;
        }
    }
}

static void fill_config(wireguard_config_t *wg, const app_config_t *cfg)
{
    memset(wg, 0, sizeof(*wg));
    *wg = (wireguard_config_t)ESP_WIREGUARD_CONFIG_DEFAULT();
    wg->private_key = (char *)cfg->wg_private;
    wg->public_key = (char *)cfg->wg_public;
    wg->preshared_key = cfg->wg_psk[0] ? (char *)cfg->wg_psk : NULL;
    wg->allowed_ip = (char *)cfg->wg_address;
    wg->allowed_ip_mask = (char *)cfg->wg_netmask;
    wg->endpoint = (char *)cfg->wg_endpoint;
    wg->port = cfg->wg_port ? cfg->wg_port : 51820;
    wg->listen_port = 0;
    wg->persistent_keepalive = cfg->wg_keepalive ? cfg->wg_keepalive : 25;
    wg->netif_key = "WIFI_STA_DEF";
}

static void wg_task(void *arg)
{
    (void)arg;
    wireguard_ctx_t ctx = {0};
    wireguard_config_t wg_cfg;

    while (1) {
        xEventGroupWaitBits(s_events, BIT_STA_UP, pdTRUE, pdTRUE, portMAX_DELAY);
        const app_config_t *cfg = config_get();
        if (!config_wg_ready(cfg)) {
            status_set_wg(false, false, cfg->wg_enabled ? "incomplete WireGuard config" : "");
            wifi_router_apply_forwarding();
            continue;
        }
        if (s_broken) {
            status_set_wg(false, false, "tunnel init failed, reboot");
            wifi_router_apply_forwarding();
            continue;
        }
        if (!sync_time()) {
            wifi_router_apply_forwarding();
            vTaskDelay(pdMS_TO_TICKS(5000));
            if (xEventGroupGetBits(s_events) & BIT_STA_UP || wifi_router_sta_has_ip()) {
                xEventGroupSetBits(s_events, BIT_STA_UP);
            }
            continue;
        }

        fill_config(&wg_cfg, cfg);
        esp_err_t err = esp_wireguard_init(&wg_cfg, &ctx);
        if (err == ESP_OK) {
            err = esp_wireguard_connect(&ctx);
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "connect failed: %s", esp_err_to_name(err));
            if (ctx.netif) {
                esp_wireguard_disconnect(&ctx);
            } else {
                s_broken = true;
            }
            status_set_wg(false, true, "handshake failed");
            wifi_router_apply_forwarding();
            vTaskDelay(pdMS_TO_TICKS(8000));
            if (!s_broken && wifi_router_sta_has_ip()) {
                xEventGroupSetBits(s_events, BIT_STA_UP);
            }
            continue;
        }

        bool up = false;
        for (int i = 0; i < 20; i++) {
            if ((xEventGroupGetBits(s_events) & BIT_STA_DOWN) != 0) {
                break;
            }
            if (esp_wireguardif_peer_is_up(&ctx) == ESP_OK) {
                up = true;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        if (!up) {
            ESP_LOGW(TAG, "peer did not come up");
            esp_wireguard_disconnect(&ctx);
            status_set_wg(false, true, "handshake timeout");
            wifi_router_apply_forwarding();
            vTaskDelay(pdMS_TO_TICKS(8000));
            if (wifi_router_sta_has_ip()) {
                xEventGroupSetBits(s_events, BIT_STA_UP);
            }
            continue;
        }

        esp_wireguard_set_default(&ctx);
        status_set_wg(true, true, "");
        wifi_router_apply_forwarding();
        ESP_LOGI(TAG, "tunnel up via %s:%u", cfg->wg_endpoint, cfg->wg_port);

        if (watch_tunnel(&ctx)) {
            esp_wireguard_disconnect(&ctx);
            status_set_wg(false, true, "upstream down");
            status_set_wg_age(-1);
            wifi_router_apply_forwarding();
            continue;
        }
        /* Dead peer: shut client traffic first, then tear down and retry. */
        status_set_wg(false, true, "peer not responding");
        status_set_wg_age(-1);
        wifi_router_apply_forwarding();
        esp_wireguard_disconnect(&ctx);
        vTaskDelay(pdMS_TO_TICKS(8000));
        if (wifi_router_sta_has_ip()) {
            xEventGroupSetBits(s_events, BIT_STA_UP);
        }
    }
}

esp_err_t wg_link_start(void)
{
    s_events = xEventGroupCreate();
    if (!s_events) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(wg_task, "wg", 8192, NULL, 4, NULL) != pdPASS) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

void wg_link_notify_sta(bool up)
{
    if (!s_events) {
        return;
    }
    if (up) {
        xEventGroupClearBits(s_events, BIT_STA_DOWN);
        xEventGroupSetBits(s_events, BIT_STA_UP);
    } else {
        xEventGroupClearBits(s_events, BIT_STA_UP);
        xEventGroupSetBits(s_events, BIT_STA_DOWN);
    }
}
