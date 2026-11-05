#include "wifi_router.h"

#include <string.h>
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/ip4_addr.h"
#include "lwip/lwip_napt.h"

#include "config_store.h"
#include "status.h"
#include "wg_link.h"

static const char *TAG = "router";

static esp_netif_t *s_sta;
static esp_netif_t *s_ap;
static int s_clients;
static bool s_napt_on;
/* Read by the lwIP forward hook on the tcpip thread. Written before NAPT turns on
   and after it turns off, so the hook never forwards un-NATed client traffic. */
static volatile bool s_forward_allowed;
static SemaphoreHandle_t s_fwd_lock;
static esp_timer_handle_t s_retry_timer;
static int s_retry;

static void retry_timer_cb(void *arg)
{
    (void)arg;
    const app_config_t *cfg = config_get();
    if (cfg->sta_ssid[0]) {
        esp_wifi_connect();
    }
}

static void schedule_reconnect(void)
{
    if (!s_retry_timer) {
        return;
    }
    uint64_t delay_us = (s_retry < 6) ? (2ULL * s_retry + 1) * 1000000ULL : 15000000ULL;
    if (s_retry < 30) {
        s_retry++;
    }
    esp_timer_stop(s_retry_timer);
    esp_timer_start_once(s_retry_timer, delay_us);
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    const app_config_t *cfg = config_get();

    if (id == WIFI_EVENT_STA_START) {
        if (cfg->sta_ssid[0]) {
            esp_wifi_connect();
        }
    } else if (id == WIFI_EVENT_STA_CONNECTED) {
        s_retry = 0;
        wifi_ap_record_t ap = {0};
        int rssi = 0;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            rssi = ap.rssi;
            ESP_LOGI(TAG, "upstream channel %u rssi %d", ap.primary, ap.rssi);
        }
        status_set_sta(true, false, rssi, NULL);
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *disc = data;
        ESP_LOGW(TAG, "upstream disconnected, reason %d", disc ? disc->reason : -1);
        status_set_sta(false, false, 0, NULL);
        wg_link_notify_sta(false);
        wifi_router_apply_forwarding();
        if (cfg->sta_ssid[0]) {
            schedule_reconnect();
        }
    } else if (id == WIFI_EVENT_AP_STACONNECTED) {
        s_clients++;
        status_set_clients(s_clients);
        wifi_event_ap_staconnected_t *ev = data;
        ESP_LOGI(TAG, "client joined, aid %d, clients %d", ev ? ev->aid : -1, s_clients);
    } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
        if (s_clients > 0) {
            s_clients--;
        }
        status_set_clients(s_clients);
    } else if (id == WIFI_EVENT_AP_START) {
        ESP_LOGI(TAG, "AP up, dashboard http://192.168.4.1/");
    }
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = data;
        char ip[16];
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "upstream IP %s gateway " IPSTR, ip, IP2STR(&event->ip_info.gw));
        int rssi = 0;
        wifi_ap_record_t ap = {0};
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            rssi = ap.rssi;
        }
        status_set_sta(true, true, rssi, ip);
        wg_link_notify_sta(true);
        wifi_router_apply_forwarding();
    } else if (id == IP_EVENT_STA_LOST_IP) {
        status_set_sta(true, false, 0, NULL);
        wg_link_notify_sta(false);
        wifi_router_apply_forwarding();
    }
}

static void configure_ap_dhcp(void)
{
    esp_netif_ip_info_t info = {0};
    info.ip.addr = ESP_IP4TOADDR(192, 168, 4, 1);
    info.gw.addr = info.ip.addr;
    info.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);

    esp_err_t stop = esp_netif_dhcps_stop(s_ap);
    if (stop != ESP_OK && stop != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        ESP_ERROR_CHECK(stop);
    }
    ESP_ERROR_CHECK(esp_netif_set_ip_info(s_ap, &info));

    /* On a DHCP-server netif, set_dns_info stores the address the server offers.
       DOMAIN_NAME_SERVER is only the offer flag (first byte nonzero). */
    esp_netif_dns_info_t dns = {0};
    dns.ip.type = ESP_IPADDR_TYPE_V4;
    dns.ip.u_addr.ip4.addr = info.ip.addr;
    ESP_ERROR_CHECK(esp_netif_set_dns_info(s_ap, ESP_NETIF_DNS_MAIN, &dns));
    uint8_t offer_dns = 1;
    ESP_ERROR_CHECK(esp_netif_dhcps_option(
        s_ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer_dns, sizeof(offer_dns)));
    ESP_ERROR_CHECK(esp_netif_dhcps_start(s_ap));
}

uint32_t wifi_router_ap_ip(void)
{
    return ESP_IP4TOADDR(192, 168, 4, 1);
}

bool wifi_router_sta_has_ip(void)
{
    router_status_t st;
    status_get(&st);
    return st.sta_got_ip;
}

bool wifi_router_forwarding_allowed(void)
{
    return __atomic_load_n(&s_forward_allowed, __ATOMIC_SEQ_CST);
}

void wifi_router_apply_forwarding(void)
{
    if (s_fwd_lock) {
        xSemaphoreTake(s_fwd_lock, portMAX_DELAY);
    }
    const app_config_t *cfg = config_get();
    router_status_t st;
    status_get(&st);

    bool allow = false;
    if (st.sta_got_ip) {
        if (!config_wg_ready(cfg)) {
            allow = true;
        } else if (st.wg_up) {
            allow = true;
        } else if (!cfg->kill_switch) {
            allow = true;
        }
    }

    if (!allow) {
        __atomic_store_n(&s_forward_allowed, false, __ATOMIC_SEQ_CST);
    }
    if (allow != s_napt_on) {
        ip_napt_enable(wifi_router_ap_ip(), allow ? 1 : 0);
        s_napt_on = allow;
        ESP_LOGI(TAG, "NAPT %s", allow ? "on" : "off");
    }
    if (allow) {
        __atomic_store_n(&s_forward_allowed, true, __ATOMIC_SEQ_CST);
    }
    status_set_napt(allow);
    if (s_fwd_lock) {
        xSemaphoreGive(s_fwd_lock);
    }
}

esp_err_t wifi_router_start(void)
{
    const app_config_t *cfg = config_get();

    s_fwd_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_fwd_lock, ESP_ERR_NO_MEM, TAG, "lock");
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();
    ESP_RETURN_ON_FALSE(s_sta && s_ap, ESP_FAIL, TAG, "netif create failed");
    esp_netif_set_hostname(s_sta, "shrike-fi");
    esp_netif_set_hostname(s_ap, "shrike-fi");
    configure_ap_dhcp();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "wifi init");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL), TAG, "wifi evt");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL), TAG, "ip evt");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, on_ip, NULL), TAG, "ip lost");

    wifi_config_t ap = {0};
    strlcpy((char *)ap.ap.ssid, cfg->ap_ssid, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = strlen(cfg->ap_ssid);
    ap.ap.channel = 6;
    ap.ap.max_connection = 4;
    ap.ap.pmf_cfg.capable = true;
    ap.ap.pmf_cfg.required = false;
    if (strlen(cfg->ap_pass) >= 8) {
        strlcpy((char *)ap.ap.password, cfg->ap_pass, sizeof(ap.ap.password));
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        ap.ap.authmode = WIFI_AUTH_OPEN;
        ESP_LOGW(TAG, "AP password missing or short, AP is open");
    }

    wifi_config_t sta = {0};
    if (cfg->sta_ssid[0]) {
        strlcpy((char *)sta.sta.ssid, cfg->sta_ssid, sizeof(sta.sta.ssid));
        strlcpy((char *)sta.sta.password, cfg->sta_pass, sizeof(sta.sta.password));
        sta.sta.threshold.authmode = cfg->sta_pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        sta.sta.pmf_cfg.capable = true;
        sta.sta.pmf_cfg.required = false;
        sta.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
        sta.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
        sta.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    }

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_APSTA), TAG, "mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &ap), TAG, "ap cfg");
    if (cfg->sta_ssid[0]) {
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &sta), TAG, "sta cfg");
    }
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");
    ESP_RETURN_ON_ERROR(esp_wifi_set_ps(WIFI_PS_NONE), TAG, "ps");
    uint8_t proto = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N;
    esp_wifi_set_protocol(WIFI_IF_AP, proto);
    esp_wifi_set_protocol(WIFI_IF_STA, proto);

    const esp_timer_create_args_t timer_args = {
        .callback = retry_timer_cb,
        .name = "sta_retry",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&timer_args, &s_retry_timer), TAG, "timer");

    ESP_LOGI(TAG, "AP \"%s\" max 4 clients, upstream \"%s\"",
             cfg->ap_ssid, cfg->sta_ssid[0] ? cfg->sta_ssid : "(setup)");
    return ESP_OK;
}
