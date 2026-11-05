#include "http_ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "driver/gpio.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "mbedtls/base64.h"

#include "auth.h"
#include "blocklist.h"
#include "config_store.h"
#include "form.h"
#include "status.h"
#include "wifi_router.h"

static const char *TAG = "http";

#define BODY_MAX 4096
#define ORIGIN "http://192.168.4.1"
#define COOKIE_NAME "sid"

extern const unsigned char portal_html_start[] asm("_binary_portal_html_start");
extern const unsigned char portal_html_end[] asm("_binary_portal_html_end");
extern const unsigned char login_html_start[] asm("_binary_login_html_start");
extern const unsigned char login_html_end[] asm("_binary_login_html_end");
extern const unsigned char setup_html_start[] asm("_binary_setup_html_start");
extern const unsigned char setup_html_end[] asm("_binary_setup_html_end");

/* The HTTP server runs one handler at a time, so one body buffer is enough. */
static char body_buf[BODY_MAX];
/* Header values handed to httpd must outlive the handler call that sets them. */
static char s_cookie_hdr[160];
static char s_retry_hdr[24];

/* ---------- small helpers ---------- */

static void reboot_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(800));
    esp_restart();
}

static void schedule_reboot(void)
{
    xTaskCreate(reboot_task, "reboot", 2048, NULL, 5, NULL);
}

static void enter_deep_sleep(void)
{
    ESP_LOGW(TAG, "deep sleep; press BOOT to wake");
    gpio_set_direction(GPIO_NUM_21, GPIO_MODE_OUTPUT);
    gpio_set_level(GPIO_NUM_21, 0);
    esp_wifi_stop();
    esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0);
    esp_deep_sleep_start();
}

static void security_headers(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                       "connect-src 'self'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'");
}

static bool is_json(httpd_req_t *req)
{
    char type[64] = {0};
    httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type));
    return strstr(type, "json") != NULL;
}

static esp_err_t send_text(httpd_req_t *req, const char *status, const char *msg)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    security_headers(req);
    return httpd_resp_sendstr(req, msg);
}

static esp_err_t send_error(httpd_req_t *req, const char *msg)
{
    return send_text(req, "400 Bad Request", msg);
}

static esp_err_t send_json_status(httpd_req_t *req, const char *status, const char *json)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    security_headers(req);
    return httpd_resp_sendstr(req, json);
}

static esp_err_t send_saved(httpd_req_t *req, bool reboot)
{
    esp_err_t err;
    if (is_json(req)) {
        err = send_json_status(req, "200 OK", reboot ? "{\"ok\":true,\"reboot\":true}" : "{\"ok\":true}");
    } else {
        httpd_resp_set_status(req, "303 See Other");
        httpd_resp_set_hdr(req, "Location", "/");
        security_headers(req);
        err = httpd_resp_sendstr(req, "Saved");
    }
    if (reboot) {
        schedule_reboot();
    }
    return err;
}

static esp_err_t send_page(httpd_req_t *req, const unsigned char *start, const unsigned char *end)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    security_headers(req);
    return httpd_resp_send(req, (const char *)start, end - start);
}

/* Peer IPv4 in network byte order. */
static bool peer_ip(httpd_req_t *req, uint32_t *ip)
{
    int fd = httpd_req_to_sockfd(req);
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    if (fd < 0 || getpeername(fd, (struct sockaddr *)&addr, &len) != 0 || addr.sin_family != AF_INET) {
        return false;
    }
    *ip = addr.sin_addr.s_addr;
    return true;
}

/* Only clients on 192.168.4.0/24 may talk to the dashboard. The IP input hook
   already drops port 80 from the uplink and the tunnel; this is a second check. */
static bool from_ap(httpd_req_t *req, uint32_t *ip_out)
{
    uint32_t ip = 0;
    if (!peer_ip(req, &ip)) {
        return false;
    }
    uint32_t host = ntohl(ip);
    if ((host & 0xFFFFFF00u) != 0xC0A80400u || host == 0xC0A80401u) {
        return false;
    }
    if (ip_out) {
        *ip_out = ip;
    }
    return true;
}

static int read_body(httpd_req_t *req, char *buf, size_t cap)
{
    if (req->content_len >= cap) {
        return -1;
    }
    int total = 0;
    while (total < (int)req->content_len) {
        int n = httpd_req_recv(req, buf + total, req->content_len - total);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (n <= 0) {
            return -1;
        }
        total += n;
    }
    buf[total] = '\0';
    return total;
}

static bool ipv4_ok(const char *s)
{
    int a, b, c, d, n;
    if (!s || sscanf(s, "%d.%d.%d.%d%n", &a, &b, &c, &d, &n) != 4) {
        return false;
    }
    return s[n] == '\0' && a >= 0 && a <= 255 && b >= 0 && b <= 255 && c >= 0 && c <= 255 && d >= 0 && d <= 255;
}

/* ---------- request bodies: JSON or form ---------- */

typedef struct {
    cJSON *json;   /* set for JSON bodies */
    char *form;    /* raw, still-encoded form body otherwise */
} body_t;

/* Returns false (and has already responded) when the body is unusable. */
static bool body_load(httpd_req_t *req, body_t *b)
{
    b->json = NULL;
    b->form = NULL;
    if (read_body(req, body_buf, sizeof(body_buf)) < 0) {
        send_error(req, "body too large");
        return false;
    }
    if (is_json(req)) {
        b->json = cJSON_Parse(body_buf);
        if (!b->json) {
            send_error(req, "bad json");
            return false;
        }
    } else {
        b->form = body_buf;
    }
    return true;
}

static void body_free(body_t *b)
{
    cJSON_Delete(b->json);
    b->json = NULL;
}

/* String field. Returns length, FORM_MISSING, FORM_TOO_LONG or FORM_BAD. */
static int body_str(const body_t *b, const char *key, char *out, size_t out_len)
{
    if (b->json) {
        cJSON *item = cJSON_GetObjectItemCaseSensitive(b->json, key);
        if (!cJSON_IsString(item) || item->valuestring == NULL) {
            if (cJSON_IsNumber(item)) {
                int n = snprintf(out, out_len, "%d", item->valueint);
                return (n < 0 || (size_t)n >= out_len) ? FORM_TOO_LONG : n;
            }
            return FORM_MISSING;
        }
        size_t n = strlen(item->valuestring);
        if (n >= out_len) {
            return FORM_TOO_LONG;
        }
        memcpy(out, item->valuestring, n + 1);
        return (int)n;
    }
    return form_get(b->form, key, out, out_len);
}

/* Checkbox or boolean. JSON: true/false, missing leaves *val. Form: present = true. */
static void body_bool(const body_t *b, const char *key, bool *val, bool form_absent_is_false)
{
    if (b->json) {
        cJSON *item = cJSON_GetObjectItemCaseSensitive(b->json, key);
        if (cJSON_IsBool(item)) {
            *val = cJSON_IsTrue(item);
        }
        return;
    }
    if (form_has(b->form, key)) {
        *val = true;
    } else if (form_absent_is_false) {
        *val = false;
    }
}

/* ---------- authentication ---------- */

static bool cookie_token(httpd_req_t *req, char *out, size_t out_len)
{
    size_t len = httpd_req_get_hdr_value_len(req, "Cookie");
    if (len == 0 || len > 1000) {
        return false;
    }
    char hdr[1024];
    if (httpd_req_get_hdr_value_str(req, "Cookie", hdr, sizeof(hdr)) != ESP_OK) {
        return false;
    }
    char *save = NULL;
    for (char *tok = strtok_r(hdr, ";", &save); tok; tok = strtok_r(NULL, ";", &save)) {
        while (*tok == ' ') tok++;
        if (strncmp(tok, COOKIE_NAME "=", strlen(COOKIE_NAME) + 1) == 0) {
            snprintf(out, out_len, "%s", tok + strlen(COOKIE_NAME) + 1);
            return true;
        }
    }
    return false;
}

static bool session_ok(httpd_req_t *req)
{
    char token[AUTH_TOKEN_HEX + 2];
    return cookie_token(req, token, sizeof(token)) && auth_session_valid(token);
}

typedef enum { BASIC_NONE, BASIC_OK, BASIC_BAD, BASIC_LOCKED } basic_t;

/* HTTP Basic credentials for scripts. The user name is ignored. */
static basic_t basic_auth(httpd_req_t *req, uint32_t ip)
{
    char hdr[160];
    if (httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof(hdr)) != ESP_OK) {
        return BASIC_NONE;
    }
    if (strncmp(hdr, "Basic ", 6) != 0) {
        return BASIC_NONE;
    }
    if (auth_wait_ms(ip) > 0) {
        return BASIC_LOCKED;
    }
    unsigned char dec[128];
    size_t n = 0;
    if (mbedtls_base64_decode(dec, sizeof(dec) - 1, &n, (const unsigned char *)hdr + 6, strlen(hdr + 6)) != 0) {
        auth_record(ip, false);
        return BASIC_BAD;
    }
    dec[n] = '\0';
    char *colon = strchr((char *)dec, ':');
    bool ok = colon && auth_check_password(colon + 1);
    memset(dec, 0, sizeof(dec));
    auth_record(ip, ok);
    return ok ? BASIC_OK : BASIC_BAD;
}

static esp_err_t send_locked(httpd_req_t *req, int64_t wait_ms)
{
    snprintf(s_retry_hdr, sizeof(s_retry_hdr), "%lld", (long long)((wait_ms + 999) / 1000));
    httpd_resp_set_hdr(req, "Retry-After", s_retry_hdr);
    if (is_json(req)) {
        return send_json_status(req, "429 Too Many Requests", "{\"ok\":false,\"error\":\"too many attempts, wait\"}");
    }
    return send_text(req, "429 Too Many Requests", "Too many failed attempts. Wait and try again.");
}

/* Cross-site requests are refused even before the cookie is checked. */
static bool origin_ok(httpd_req_t *req)
{
    char origin[64];
    if (httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) != ESP_OK) {
        return true; /* curl and older browsers send none */
    }
    return strcmp(origin, ORIGIN) == 0;
}

/*
 * Gate for every /api route except setup and login. Responds and returns
 * false when the request may not continue.
 */
static bool require_auth(httpd_req_t *req)
{
    uint32_t ip = 0;
    if (!from_ap(req, &ip)) {
        send_text(req, "403 Forbidden", "dashboard is only reachable from the hotspot");
        return false;
    }
    if (req->method == HTTP_POST && !origin_ok(req)) {
        send_text(req, "403 Forbidden", "cross-site request refused");
        return false;
    }
    if (!auth_password_set()) {
        if (is_json(req) || req->method == HTTP_GET) {
            send_json_status(req, "401 Unauthorized", "{\"ok\":false,\"error\":\"setup required\"}");
        } else {
            httpd_resp_set_status(req, "303 See Other");
            httpd_resp_set_hdr(req, "Location", "/");
            httpd_resp_sendstr(req, "setup required");
        }
        return false;
    }
    if (session_ok(req)) {
        return true;
    }
    basic_t b = basic_auth(req, ip);
    if (b == BASIC_OK) {
        return true;
    }
    if (b == BASIC_LOCKED) {
        send_locked(req, auth_wait_ms(ip));
        return false;
    }
    if (is_json(req) || req->method == HTTP_GET || b == BASIC_BAD) {
        send_json_status(req, "401 Unauthorized", "{\"ok\":false,\"error\":\"login required\"}");
    } else {
        httpd_resp_set_status(req, "303 See Other");
        httpd_resp_set_hdr(req, "Location", "/");
        httpd_resp_sendstr(req, "login required");
    }
    return false;
}

static void set_session_cookie(httpd_req_t *req, const char *token)
{
    snprintf(s_cookie_hdr, sizeof(s_cookie_hdr),
             COOKIE_NAME "=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=%lld",
             token, (long long)(AUTH_SESSION_MS / 1000));
    httpd_resp_set_hdr(req, "Set-Cookie", s_cookie_hdr);
}

static void clear_session_cookie(httpd_req_t *req)
{
    snprintf(s_cookie_hdr, sizeof(s_cookie_hdr), COOKIE_NAME "=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
    httpd_resp_set_hdr(req, "Set-Cookie", s_cookie_hdr);
}

/* ---------- /api/status ---------- */

static esp_err_t status_get_handler(httpd_req_t *req)
{
    if (!require_auth(req)) {
        return ESP_OK;
    }
    router_status_t st;
    status_get(&st);
    const app_config_t *cfg = config_get();
    cJSON *json = cJSON_CreateObject();
    cJSON_AddStringToObject(json, "version", "1.2.0");
    cJSON_AddStringToObject(json, "ap_ssid", cfg->ap_ssid);
    cJSON_AddBoolToObject(json, "ap_locked", strlen(cfg->ap_pass) >= 8);
    cJSON_AddStringToObject(json, "ap_ip", "192.168.4.1");
    cJSON_AddStringToObject(json, "sta_ssid", cfg->sta_ssid);
    cJSON_AddBoolToObject(json, "sta_configured", cfg->sta_ssid[0] != '\0');
    cJSON_AddBoolToObject(json, "sta_connected", st.sta_connected);
    cJSON_AddBoolToObject(json, "sta_got_ip", st.sta_got_ip);
    cJSON_AddStringToObject(json, "sta_ip", st.sta_ip);
    cJSON_AddNumberToObject(json, "rssi", st.rssi);
    cJSON_AddNumberToObject(json, "clients", st.clients);
    cJSON_AddBoolToObject(json, "wg_enabled", cfg->wg_enabled);
    cJSON_AddBoolToObject(json, "wg_configured", config_wg_ready(cfg) || (cfg->wg_private[0] && cfg->wg_public[0]));
    cJSON_AddBoolToObject(json, "wg_up", st.wg_up);
    cJSON_AddStringToObject(json, "wg_endpoint", cfg->wg_endpoint);
    cJSON_AddNumberToObject(json, "wg_port", cfg->wg_port);
    cJSON_AddStringToObject(json, "wg_address", cfg->wg_address);
    cJSON_AddStringToObject(json, "wg_error", st.wg_error);
    cJSON_AddNumberToObject(json, "wg_age", st.wg_age_s);
    cJSON_AddNumberToObject(json, "wg_timeout", cfg->wg_stale_s);
    cJSON_AddBoolToObject(json, "kill_switch", cfg->kill_switch);
    cJSON_AddBoolToObject(json, "block_enabled", cfg->block_enabled);
    cJSON_AddBoolToObject(json, "napt", st.napt_on);
    cJSON_AddBoolToObject(json, "time_synced", st.time_synced);
    cJSON_AddNumberToObject(json, "dns_queries", st.dns_queries);
    cJSON_AddNumberToObject(json, "dns_blocked", st.dns_blocked);
    cJSON_AddNumberToObject(json, "dns_forwarded", st.dns_forwarded);
    cJSON_AddNumberToObject(json, "dns_failed", st.dns_failed);
    cJSON_AddNumberToObject(json, "dns_bypass", st.dns_bypass);
    cJSON_AddNumberToObject(json, "fwd_killed", st.fwd_killed);
    cJSON_AddNumberToObject(json, "inbound_dropped", st.inbound_dropped);
    cJSON *recent = cJSON_AddArrayToObject(json, "dns_recent");
    for (int i = 0; i < st.dns_recent_n && i < 8; i++) {
        cJSON_AddItemToArray(recent, cJSON_CreateString(st.dns_recent[i]));
    }
    cJSON_AddStringToObject(json, "upstream_dns", cfg->upstream_dns);
    cJSON_AddNumberToObject(json, "block_rules", (double)blocklist_suffix_count());
    cJSON_AddNumberToObject(json, "heap", (double)esp_get_free_heap_size());
    cJSON_AddBoolToObject(json, "oled", st.oled_ok);
    cJSON *block = cJSON_AddArrayToObject(json, "custom_block");
    cJSON *allow = cJSON_AddArrayToObject(json, "custom_allow");
    for (int i = 0; i < cfg->custom_block_n; i++) {
        cJSON_AddItemToArray(block, cJSON_CreateString(cfg->custom_block[i]));
    }
    for (int i = 0; i < cfg->custom_allow_n; i++) {
        cJSON_AddItemToArray(allow, cJSON_CreateString(cfg->custom_allow[i]));
    }
    char *printed = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    esp_err_t err = send_json_status(req, "200 OK", printed ? printed : "{}");
    cJSON_free(printed);
    return err;
}

/* ---------- settings ---------- */

static esp_err_t wifi_post(httpd_req_t *req)
{
    if (!require_auth(req)) return ESP_OK;
    body_t b;
    if (!body_load(req, &b)) return ESP_OK;
    char ssid[CFG_SSID_MAX + 1];
    char pass[CFG_PASS_MAX + 1];
    int ns = body_str(&b, "ssid", ssid, sizeof(ssid));
    int np = body_str(&b, "pass", pass, sizeof(pass));
    body_free(&b);
    if (np == FORM_MISSING) {
        pass[0] = '\0';
        np = 0;
    }
    if (ns <= 0 || np < 0) {
        return send_error(req, "SSID is required and must be 1-32 bytes; password at most 63 bytes");
    }
    app_config_t cfg = *config_get();
    snprintf(cfg.sta_ssid, sizeof(cfg.sta_ssid), "%s", ssid);
    snprintf(cfg.sta_pass, sizeof(cfg.sta_pass), "%s", pass);
    memset(pass, 0, sizeof(pass));
    config_update(&cfg);
    return send_saved(req, true);
}

static esp_err_t ap_post(httpd_req_t *req)
{
    if (!require_auth(req)) return ESP_OK;
    body_t b;
    if (!body_load(req, &b)) return ESP_OK;
    char ssid[CFG_SSID_MAX + 1];
    char pass[CFG_PASS_MAX + 1];
    int ns = body_str(&b, "ssid", ssid, sizeof(ssid));
    int np = body_str(&b, "pass", pass, sizeof(pass));
    body_free(&b);
    if (np == FORM_MISSING) {
        pass[0] = '\0';
        np = 0;
    }
    if (ns <= 0 || np < 0 || (np != 0 && np < 8)) {
        return send_error(req, "AP name 1-32 bytes; password empty or 8-63 bytes");
    }
    app_config_t cfg = *config_get();
    snprintf(cfg.ap_ssid, sizeof(cfg.ap_ssid), "%s", ssid);
    snprintf(cfg.ap_pass, sizeof(cfg.ap_pass), "%s", pass);
    memset(pass, 0, sizeof(pass));
    config_update(&cfg);
    return send_saved(req, true);
}

static char s_wg_text[BODY_MAX];

static esp_err_t wg_post(httpd_req_t *req)
{
    if (!require_auth(req)) return ESP_OK;
    body_t b;
    if (!body_load(req, &b)) return ESP_OK;
    bool enabled = b.json != NULL; /* JSON default on; form checkbox absent = off */
    body_bool(&b, "enabled", &enabled, true);
    int n = body_str(&b, "config", s_wg_text, sizeof(s_wg_text));
    body_free(&b);
    if (n <= 0 || !strstr(s_wg_text, "[Interface]")) {
        return send_error(req, "paste a WireGuard config with [Interface] and [Peer]");
    }
    app_config_t cfg = *config_get();
    char err[96];
    bool ok = config_import_wg_quick(s_wg_text, &cfg, err, sizeof(err));
    memset(s_wg_text, 0, sizeof(s_wg_text));
    if (!ok) {
        return send_error(req, err);
    }
    cfg.wg_enabled = enabled;
    config_update(&cfg);
    return send_saved(req, true);
}

static esp_err_t options_post(httpd_req_t *req)
{
    if (!require_auth(req)) return ESP_OK;
    body_t b;
    if (!body_load(req, &b)) return ESP_OK;
    app_config_t cfg = *config_get();
    body_bool(&b, "block", &cfg.block_enabled, true);
    body_bool(&b, "kill", &cfg.kill_switch, true);
    char dns[sizeof(((app_config_t *)0)->upstream_dns)];
    int nd = body_str(&b, "upstream", dns, sizeof(dns));
    char tmo[12];
    int nt = body_str(&b, "wg_timeout", tmo, sizeof(tmo));
    body_free(&b);
    if (nd != FORM_MISSING) {
        if (nd <= 0 || !ipv4_ok(dns)) {
            return send_error(req, "upstream DNS must be an IPv4 address");
        }
        snprintf(cfg.upstream_dns, sizeof(cfg.upstream_dns), "%s", dns);
    }
    if (nt != FORM_MISSING) {
        char *end = NULL;
        long v = (nt > 0) ? strtol(tmo, &end, 10) : -1;
        if (nt <= 0 || (end && *end) || v < CFG_WG_STALE_MIN || v > CFG_WG_STALE_MAX) {
            return send_error(req, "handshake timeout must be 150-3600 seconds");
        }
        cfg.wg_stale_s = (uint16_t)v;
    }
    config_update(&cfg);
    wifi_router_apply_forwarding();
    return send_saved(req, false);
}

static esp_err_t custom_post(httpd_req_t *req)
{
    if (!require_auth(req)) return ESP_OK;
    body_t b;
    if (!body_load(req, &b)) return ESP_OK;
    char domain[CFG_DOMAIN_MAX + 8] = "";
    char list[8] = "block";
    char op[8] = "add";
    if (body_str(&b, "domain", domain, sizeof(domain)) < 0) domain[0] = '\0';
    if (body_str(&b, "list", list, sizeof(list)) < 0) snprintf(list, sizeof(list), "block");
    if (body_str(&b, "op", op, sizeof(op)) < 0) snprintf(op, sizeof(op), "add");
    body_free(&b);
    bool allow = strcmp(list, "allow") == 0;
    if (strcmp(op, "clear") == 0) {
        config_custom_clear(allow);
    } else {
        int rc = config_custom_add(allow, domain);
        if (rc != 0) {
            return send_error(req, rc == -2 ? "custom list is full (16)" : "domain looks invalid");
        }
    }
    return send_saved(req, false);
}

static esp_err_t reboot_post(httpd_req_t *req)
{
    if (!require_auth(req)) return ESP_OK;
    return send_saved(req, true);
}

static esp_err_t sleep_post(httpd_req_t *req)
{
    if (!require_auth(req)) return ESP_OK;
    send_text(req, "200 OK", "sleeping; press BOOT to wake");
    vTaskDelay(pdMS_TO_TICKS(200));
    enter_deep_sleep();
    return ESP_OK;
}

static esp_err_t reset_post(httpd_req_t *req)
{
    if (!require_auth(req)) return ESP_OK;
    config_factory_reset();
    auth_forget();
    clear_session_cookie(req);
    return send_saved(req, true);
}

/* ---------- login, setup, logout, admin password ---------- */

static esp_err_t login_ok(httpd_req_t *req)
{
    char token[AUTH_TOKEN_HEX + 1];
    auth_session_create(token);
    set_session_cookie(req, token);
    memset(token, 0, sizeof(token));
    return send_saved(req, false);
}

static esp_err_t login_post(httpd_req_t *req)
{
    uint32_t ip = 0;
    if (!from_ap(req, &ip)) {
        return send_text(req, "403 Forbidden", "dashboard is only reachable from the hotspot");
    }
    if (!origin_ok(req)) {
        return send_text(req, "403 Forbidden", "cross-site request refused");
    }
    int64_t wait = auth_wait_ms(ip);
    if (wait > 0) {
        return send_locked(req, wait);
    }
    body_t b;
    if (!body_load(req, &b)) return ESP_OK;
    char pw[AUTH_PASS_MAX + 2];
    int n = body_str(&b, "password", pw, sizeof(pw));
    body_free(&b);
    bool ok = n > 0 && auth_check_password(pw);
    memset(pw, 0, sizeof(pw));
    auth_record(ip, ok);
    if (!ok) {
        if (is_json(req)) {
            return send_json_status(req, "401 Unauthorized", "{\"ok\":false,\"error\":\"wrong password\"}");
        }
        return send_text(req, "401 Unauthorized", "Wrong password. Go back and try again.");
    }
    return login_ok(req);
}

static esp_err_t setup_post(httpd_req_t *req)
{
    if (!from_ap(req, NULL)) {
        return send_text(req, "403 Forbidden", "dashboard is only reachable from the hotspot");
    }
    if (!origin_ok(req)) {
        return send_text(req, "403 Forbidden", "cross-site request refused");
    }
    if (auth_password_set()) {
        return send_text(req, "409 Conflict", "admin password already set; log in instead");
    }
    body_t b;
    if (!body_load(req, &b)) return ESP_OK;
    char pw[AUTH_PASS_MAX + 2];
    char pw2[AUTH_PASS_MAX + 2];
    int n = body_str(&b, "password", pw, sizeof(pw));
    int n2 = body_str(&b, "confirm", pw2, sizeof(pw2));
    body_free(&b);
    esp_err_t res;
    if (n < AUTH_PASS_MIN || n > AUTH_PASS_MAX) {
        res = send_error(req, "admin password must be 8-64 bytes");
    } else if (n2 != FORM_MISSING && (n2 != n || strcmp(pw, pw2) != 0)) {
        res = send_error(req, "the two passwords do not match");
    } else if (auth_set_password(pw) != ESP_OK) {
        res = send_text(req, "500 Internal Server Error", "could not store the password");
    } else {
        res = login_ok(req);
    }
    memset(pw, 0, sizeof(pw));
    memset(pw2, 0, sizeof(pw2));
    return res;
}

static esp_err_t logout_post(httpd_req_t *req)
{
    if (!from_ap(req, NULL) || !origin_ok(req)) {
        return send_text(req, "403 Forbidden", "refused");
    }
    char token[AUTH_TOKEN_HEX + 2];
    if (cookie_token(req, token, sizeof(token))) {
        auth_session_end(token);
    }
    clear_session_cookie(req);
    return send_saved(req, false);
}

static esp_err_t admin_post(httpd_req_t *req)
{
    if (!require_auth(req)) return ESP_OK;
    uint32_t ip = 0;
    from_ap(req, &ip);
    int64_t wait = auth_wait_ms(ip);
    if (wait > 0) {
        return send_locked(req, wait);
    }
    body_t b;
    if (!body_load(req, &b)) return ESP_OK;
    char cur[AUTH_PASS_MAX + 2];
    char nw[AUTH_PASS_MAX + 2];
    int nc = body_str(&b, "current", cur, sizeof(cur));
    int nn = body_str(&b, "new", nw, sizeof(nw));
    body_free(&b);
    esp_err_t res;
    bool cur_ok = nc > 0 && auth_check_password(cur);
    auth_record(ip, cur_ok);
    if (!cur_ok) {
        res = send_text(req, "401 Unauthorized", "current admin password is wrong");
    } else if (nn < AUTH_PASS_MIN || nn > AUTH_PASS_MAX) {
        res = send_error(req, "new admin password must be 8-64 bytes");
    } else if (auth_set_password(nw) != ESP_OK) {
        res = send_text(req, "500 Internal Server Error", "could not store the password");
    } else {
        res = login_ok(req); /* all other sessions ended; keep this one */
    }
    memset(cur, 0, sizeof(cur));
    memset(nw, 0, sizeof(nw));
    return res;
}

/* ---------- pages and captive-portal probes ---------- */

static bool wants_captive_success(const char *uri)
{
    return strstr(uri, "generate_204") || strstr(uri, "gen_204") ||
           strstr(uri, "hotspot-detect") || strstr(uri, "connecttest") ||
           strstr(uri, "ncsi.txt") || strstr(uri, "success.txt") ||
           strstr(uri, "canonical.html");
}

static esp_err_t portal_get(httpd_req_t *req)
{
    if (!from_ap(req, NULL)) {
        return send_text(req, "403 Forbidden", "dashboard is only reachable from the hotspot");
    }
    const char *uri = req->uri;
    bool pending = config_get()->sta_ssid[0] == '\0';
    if (wants_captive_success(uri)) {
        if (pending) {
            httpd_resp_set_status(req, "302 Found");
            httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
            httpd_resp_set_hdr(req, "Cache-Control", "no-store");
            return httpd_resp_sendstr(req, "sign in");
        }
        if (strstr(uri, "generate_204") || strstr(uri, "gen_204")) {
            httpd_resp_set_status(req, "204 No Content");
            return httpd_resp_send(req, NULL, 0);
        }
        httpd_resp_set_type(req, "text/plain");
        if (strstr(uri, "connecttest") || strstr(uri, "ncsi.txt")) {
            return httpd_resp_sendstr(req, "Microsoft Connect Test");
        }
        return httpd_resp_sendstr(req, "Success");
    }
    if (!auth_password_set()) {
        return send_page(req, setup_html_start, setup_html_end);
    }
    if (!session_ok(req)) {
        return send_page(req, login_html_start, login_html_end);
    }
    return send_page(req, portal_html_start, portal_html_end);
}

static void register_post(httpd_handle_t server, const char *uri, esp_err_t (*handler)(httpd_req_t *))
{
    httpd_uri_t route = {.uri = uri, .method = HTTP_POST, .handler = handler};
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &route));
}

esp_err_t http_ui_start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.max_uri_handlers = 16;
    config.max_resp_headers = 12;
    config.stack_size = 12288;
    config.max_open_sockets = 4;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 10;
    config.send_wait_timeout = 10;

    httpd_handle_t server = NULL;
    ESP_ERROR_CHECK(httpd_start(&server, &config));

    httpd_uri_t status = {.uri = "/api/status", .method = HTTP_GET, .handler = status_get_handler};
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &status));
    register_post(server, "/api/setup", setup_post);
    register_post(server, "/api/login", login_post);
    register_post(server, "/api/logout", logout_post);
    register_post(server, "/api/admin", admin_post);
    register_post(server, "/api/wifi", wifi_post);
    register_post(server, "/api/ap", ap_post);
    register_post(server, "/api/wg", wg_post);
    register_post(server, "/api/options", options_post);
    register_post(server, "/api/custom", custom_post);
    register_post(server, "/api/reboot", reboot_post);
    register_post(server, "/api/sleep", sleep_post);
    register_post(server, "/api/reset", reset_post);

    httpd_uri_t portal = {.uri = "/*", .method = HTTP_GET, .handler = portal_get};
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &portal));
    ESP_LOGI(TAG, "dashboard on http://192.168.4.1/ (hotspot clients only)");
    return ESP_OK;
}
