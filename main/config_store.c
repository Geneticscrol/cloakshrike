#include "config_store.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "blocklist.h"

static const char *TAG = "config";
static const char *NS = "shrike";

static app_config_t s_cfg;
static SemaphoreHandle_t s_lock;

static void set_defaults(app_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->ap_ssid, sizeof(cfg->ap_ssid), "ShrikeFi");
    snprintf(cfg->ap_pass, sizeof(cfg->ap_pass), "shrikevpn");
    snprintf(cfg->wg_netmask, sizeof(cfg->wg_netmask), "255.255.255.255");
    snprintf(cfg->upstream_dns, sizeof(cfg->upstream_dns), "1.1.1.1");
    cfg->wg_port = 51820;
    cfg->wg_keepalive = 25;
    cfg->wg_stale_s = CFG_WG_STALE_DEFAULT;
    cfg->block_enabled = true;
    cfg->kill_switch = true;
    cfg->wg_enabled = false;
}

static void nvs_get_str_default(nvs_handle_t h, const char *key, char *dst, size_t dst_len)
{
    size_t len = dst_len;
    if (nvs_get_str(h, key, dst, &len) != ESP_OK) {
        return;
    }
    dst[dst_len - 1] = '\0';
}

static void load_custom(nvs_handle_t h, const char *key, char list[][CFG_DOMAIN_MAX + 1], int *count)
{
    uint8_t raw[1 + CFG_CUSTOM_MAX * (CFG_DOMAIN_MAX + 1)];
    size_t len = sizeof(raw);
    *count = 0;
    if (nvs_get_blob(h, key, raw, &len) != ESP_OK || len < 1) {
        return;
    }
    int n = raw[0];
    if (n > CFG_CUSTOM_MAX) {
        n = CFG_CUSTOM_MAX;
    }
    size_t need = 1 + (size_t)n * (CFG_DOMAIN_MAX + 1);
    if (len < need) {
        return;
    }
    for (int i = 0; i < n; i++) {
        memcpy(list[i], raw + 1 + i * (CFG_DOMAIN_MAX + 1), CFG_DOMAIN_MAX + 1);
        list[i][CFG_DOMAIN_MAX] = '\0';
    }
    *count = n;
}

static void save_custom(nvs_handle_t h, const char *key, char list[][CFG_DOMAIN_MAX + 1], int count)
{
    uint8_t raw[1 + CFG_CUSTOM_MAX * (CFG_DOMAIN_MAX + 1)];
    memset(raw, 0, sizeof(raw));
    if (count < 0) {
        count = 0;
    }
    if (count > CFG_CUSTOM_MAX) {
        count = CFG_CUSTOM_MAX;
    }
    raw[0] = (uint8_t)count;
    for (int i = 0; i < count; i++) {
        memcpy(raw + 1 + i * (CFG_DOMAIN_MAX + 1), list[i], CFG_DOMAIN_MAX + 1);
    }
    nvs_set_blob(h, key, raw, sizeof(raw));
}

void config_load(void)
{
    s_lock = xSemaphoreCreateMutex();
    set_defaults(&s_cfg);

    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGI(TAG, "no saved config, using defaults");
        return;
    }
    nvs_get_str_default(h, "sta_ssid", s_cfg.sta_ssid, sizeof(s_cfg.sta_ssid));
    nvs_get_str_default(h, "sta_pass", s_cfg.sta_pass, sizeof(s_cfg.sta_pass));
    nvs_get_str_default(h, "ap_ssid", s_cfg.ap_ssid, sizeof(s_cfg.ap_ssid));
    nvs_get_str_default(h, "ap_pass", s_cfg.ap_pass, sizeof(s_cfg.ap_pass));
    nvs_get_str_default(h, "wg_priv", s_cfg.wg_private, sizeof(s_cfg.wg_private));
    nvs_get_str_default(h, "wg_pub", s_cfg.wg_public, sizeof(s_cfg.wg_public));
    nvs_get_str_default(h, "wg_psk", s_cfg.wg_psk, sizeof(s_cfg.wg_psk));
    nvs_get_str_default(h, "wg_end", s_cfg.wg_endpoint, sizeof(s_cfg.wg_endpoint));
    nvs_get_str_default(h, "wg_addr", s_cfg.wg_address, sizeof(s_cfg.wg_address));
    nvs_get_str_default(h, "wg_mask", s_cfg.wg_netmask, sizeof(s_cfg.wg_netmask));
    nvs_get_str_default(h, "up_dns", s_cfg.upstream_dns, sizeof(s_cfg.upstream_dns));
    nvs_get_u16(h, "wg_port", &s_cfg.wg_port);
    nvs_get_u16(h, "wg_keep", &s_cfg.wg_keepalive);
    nvs_get_u16(h, "wg_stale", &s_cfg.wg_stale_s);
    uint8_t flag = 0;
    if (nvs_get_u8(h, "wg_on", &flag) == ESP_OK) {
        s_cfg.wg_enabled = flag != 0;
    }
    if (nvs_get_u8(h, "blk_on", &flag) == ESP_OK) {
        s_cfg.block_enabled = flag != 0;
    }
    if (nvs_get_u8(h, "kill_on", &flag) == ESP_OK) {
        s_cfg.kill_switch = flag != 0;
    }
    load_custom(h, "cblk", s_cfg.custom_block, &s_cfg.custom_block_n);
    load_custom(h, "callow", s_cfg.custom_allow, &s_cfg.custom_allow_n);
    nvs_close(h);
    if (s_cfg.ap_ssid[0] == '\0') {
        snprintf(s_cfg.ap_ssid, sizeof(s_cfg.ap_ssid), "ShrikeFi");
    }
    if (s_cfg.upstream_dns[0] == '\0') {
        snprintf(s_cfg.upstream_dns, sizeof(s_cfg.upstream_dns), "1.1.1.1");
    }
    if (s_cfg.wg_port == 0) {
        s_cfg.wg_port = 51820;
    }
    if (s_cfg.wg_stale_s < CFG_WG_STALE_MIN || s_cfg.wg_stale_s > CFG_WG_STALE_MAX) {
        s_cfg.wg_stale_s = CFG_WG_STALE_DEFAULT;
    }
    ESP_LOGI(TAG, "AP \"%s\" upstream \"%s\" wg %s block %s",
             s_cfg.ap_ssid,
             s_cfg.sta_ssid[0] ? s_cfg.sta_ssid : "(not set)",
             s_cfg.wg_enabled ? "on" : "off",
             s_cfg.block_enabled ? "on" : "off");
}

const app_config_t *config_get(void)
{
    return &s_cfg;
}

void config_save(const app_config_t *cfg)
{
    nvs_handle_t h;
    ESP_ERROR_CHECK(nvs_open(NS, NVS_READWRITE, &h));
    nvs_set_str(h, "sta_ssid", cfg->sta_ssid);
    nvs_set_str(h, "sta_pass", cfg->sta_pass);
    nvs_set_str(h, "ap_ssid", cfg->ap_ssid);
    nvs_set_str(h, "ap_pass", cfg->ap_pass);
    nvs_set_str(h, "wg_priv", cfg->wg_private);
    nvs_set_str(h, "wg_pub", cfg->wg_public);
    nvs_set_str(h, "wg_psk", cfg->wg_psk);
    nvs_set_str(h, "wg_end", cfg->wg_endpoint);
    nvs_set_str(h, "wg_addr", cfg->wg_address);
    nvs_set_str(h, "wg_mask", cfg->wg_netmask);
    nvs_set_str(h, "up_dns", cfg->upstream_dns);
    nvs_set_u16(h, "wg_port", cfg->wg_port);
    nvs_set_u16(h, "wg_keep", cfg->wg_keepalive);
    nvs_set_u16(h, "wg_stale", cfg->wg_stale_s);
    nvs_set_u8(h, "wg_on", cfg->wg_enabled ? 1 : 0);
    nvs_set_u8(h, "blk_on", cfg->block_enabled ? 1 : 0);
    nvs_set_u8(h, "kill_on", cfg->kill_switch ? 1 : 0);
    save_custom(h, "cblk", (char (*)[CFG_DOMAIN_MAX + 1])cfg->custom_block, cfg->custom_block_n);
    save_custom(h, "callow", (char (*)[CFG_DOMAIN_MAX + 1])cfg->custom_allow, cfg->custom_allow_n);
    ESP_ERROR_CHECK(nvs_commit(h));
    nvs_close(h);
}

void config_update(const app_config_t *cfg)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cfg = *cfg;
    xSemaphoreGive(s_lock);
    config_save(&s_cfg);
}

void config_factory_reset(void)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGW(TAG, "factory reset");
}

bool config_wg_ready(const app_config_t *cfg)
{
    return cfg->wg_enabled && cfg->wg_private[0] && cfg->wg_public[0] &&
           cfg->wg_endpoint[0] && cfg->wg_address[0];
}

static bool key_ok(const char *key)
{
    size_t n = strlen(key);
    if (n != 44) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)key[i];
        if (!(isalnum(c) || c == '+' || c == '/' || c == '=')) {
            return false;
        }
    }
    return true;
}

static void trim_copy(char *dst, size_t dst_len, const char *src)
{
    while (*src && isspace((unsigned char)*src)) {
        src++;
    }
    snprintf(dst, dst_len, "%s", src);
    size_t n = strlen(dst);
    while (n > 0 && isspace((unsigned char)dst[n - 1])) {
        dst[--n] = '\0';
    }
}

static void mask_from_prefix(int prefix, char *out, size_t out_len)
{
    uint32_t mask = 0;
    if (prefix <= 0) {
        mask = 0;
    } else if (prefix >= 32) {
        mask = 0xFFFFFFFFu;
    } else {
        mask = 0xFFFFFFFFu << (32 - prefix);
    }
    snprintf(out, out_len, "%u.%u.%u.%u",
             (unsigned)((mask >> 24) & 255u), (unsigned)((mask >> 16) & 255u),
             (unsigned)((mask >> 8) & 255u), (unsigned)(mask & 255u));
}

/* First IPv4 token in a comma-separated wg-quick value. IPv6 tokens are skipped. */
static bool first_ipv4_token(const char *value, char *buf, size_t buf_len)
{
    char tmp[160];
    trim_copy(tmp, sizeof(tmp), value);
    char *cursor = tmp;
    while (cursor && *cursor) {
        char *comma = strchr(cursor, ',');
        if (comma) {
            *comma = '\0';
        }
        char *tok = cursor;
        while (*tok && isspace((unsigned char)*tok)) {
            tok++;
        }
        size_t n = strlen(tok);
        while (n > 0 && isspace((unsigned char)tok[n - 1])) {
            tok[--n] = '\0';
        }
        if (tok[0] && strchr(tok, ':') == NULL) {
            if (strlen(tok) >= buf_len) {
                return false;
            }
            memcpy(buf, tok, strlen(tok) + 1);
            return true;
        }
        if (!comma) {
            break;
        }
        cursor = comma + 1;
    }
    return false;
}

static bool parse_address(const char *value, app_config_t *cfg)
{
    char buf[64];
    if (!first_ipv4_token(value, buf, sizeof(buf))) {
        return false;
    }
    char *slash = strchr(buf, '/');
    int prefix = 32;
    if (slash) {
        *slash = '\0';
        prefix = atoi(slash + 1);
    }
    if (prefix < 0 || prefix > 32 || buf[0] == '\0' || strlen(buf) >= sizeof(cfg->wg_address)) {
        return false;
    }
    memcpy(cfg->wg_address, buf, strlen(buf) + 1);
    mask_from_prefix(prefix, cfg->wg_netmask, sizeof(cfg->wg_netmask));
    return true;
}

static bool parse_endpoint(const char *value, app_config_t *cfg)
{
    char buf[CFG_HOST_MAX + 8];
    trim_copy(buf, sizeof(buf), value);
    if (buf[0] == '[') {
        return false;
    }
    int colons = 0;
    for (const char *c = buf; *c; c++) {
        if (*c == ':') {
            colons++;
        }
    }
    if (colons > 1) {
        return false;
    }
    char *colon = strrchr(buf, ':');
    if (!colon || colon == buf || colon[1] == '\0') {
        if (strlen(buf) >= sizeof(cfg->wg_endpoint)) {
            return false;
        }
        memcpy(cfg->wg_endpoint, buf, strlen(buf) + 1);
        cfg->wg_port = 51820;
        return buf[0] != '\0';
    }
    *colon = '\0';
    int port = atoi(colon + 1);
    if (port <= 0 || port > 65535 || strlen(buf) >= sizeof(cfg->wg_endpoint)) {
        return false;
    }
    memcpy(cfg->wg_endpoint, buf, strlen(buf) + 1);
    cfg->wg_port = (uint16_t)port;
    return cfg->wg_endpoint[0] != '\0';
}

bool config_import_wg_quick(const char *text, app_config_t *cfg, char *err, size_t err_len)
{
    char section[16] = "";
    bool saw_interface = false;
    bool saw_peer = false;
    char line[256];
    const char *p = text;

    cfg->wg_private[0] = '\0';
    cfg->wg_public[0] = '\0';
    cfg->wg_psk[0] = '\0';
    cfg->wg_endpoint[0] = '\0';
    cfg->wg_address[0] = '\0';
    cfg->wg_keepalive = 25;
    cfg->wg_port = 51820;

    while (*p) {
        size_t n = 0;
        while (p[n] && p[n] != '\n' && n < sizeof(line) - 1) {
            n++;
        }
        memcpy(line, p, n);
        line[n] = '\0';
        p += n;
        if (*p == '\n') {
            p++;
        }
        char *hash = strchr(line, '#');
        if (hash) {
            *hash = '\0';
        }
        char *cr = strchr(line, '\r');
        if (cr) {
            *cr = '\0';
        }
        char *trim = line;
        while (*trim && isspace((unsigned char)*trim)) {
            trim++;
        }
        if (*trim == '\0') {
            continue;
        }
        if (trim[0] == '[') {
            char *end = strchr(trim, ']');
            if (!end) {
                snprintf(err, err_len, "invalid section");
                return false;
            }
            *end = '\0';
            snprintf(section, sizeof(section), "%s", trim + 1);
            if (strcmp(section, "Interface") == 0) {
                saw_interface = true;
            } else if (strcmp(section, "Peer") == 0) {
                saw_peer = true;
            }
            continue;
        }
        char *eq = strchr(trim, '=');
        if (!eq) {
            continue;
        }
        *eq = '\0';
        char *key = trim;
        char *val = eq + 1;
        while (*key && isspace((unsigned char)key[strlen(key) - 1])) {
            key[strlen(key) - 1] = '\0';
        }
        while (*val && isspace((unsigned char)*val)) {
            val++;
        }
        if (strcmp(section, "Interface") == 0) {
            if (strcmp(key, "PrivateKey") == 0) {
                trim_copy(cfg->wg_private, sizeof(cfg->wg_private), val);
            } else if (strcmp(key, "Address") == 0) {
                if (!parse_address(val, cfg)) {
                    snprintf(err, err_len, "Address must be an IPv4 CIDR, for example 10.8.0.2/32");
                    return false;
                }
            } else if (strcmp(key, "DNS") == 0) {
                char dns[64];
                if (first_ipv4_token(val, dns, sizeof(dns)) && strlen(dns) < sizeof(cfg->upstream_dns)) {
                    char *slash = strchr(dns, '/');
                    if (slash) {
                        *slash = '\0';
                    }
                    if (dns[0] && strlen(dns) < sizeof(cfg->upstream_dns)) {
                        memcpy(cfg->upstream_dns, dns, strlen(dns) + 1);
                    }
                }
            }
        } else if (strcmp(section, "Peer") == 0) {
            if (strcmp(key, "PublicKey") == 0) {
                trim_copy(cfg->wg_public, sizeof(cfg->wg_public), val);
            } else if (strcmp(key, "PresharedKey") == 0) {
                trim_copy(cfg->wg_psk, sizeof(cfg->wg_psk), val);
            } else if (strcmp(key, "Endpoint") == 0) {
                if (!parse_endpoint(val, cfg)) {
                    snprintf(err, err_len, "Endpoint must be host:port (IPv4 or hostname)");
                    return false;
                }
            } else if (strcmp(key, "PersistentKeepalive") == 0) {
                int keep = atoi(val);
                if (keep < 0 || keep > 65535) {
                    snprintf(err, err_len, "bad PersistentKeepalive");
                    return false;
                }
                cfg->wg_keepalive = (uint16_t)keep;
            }
        }
    }

    if (!saw_interface || !saw_peer) {
        snprintf(err, err_len, "need [Interface] and [Peer] sections");
        return false;
    }
    if (!key_ok(cfg->wg_private)) {
        snprintf(err, err_len, "PrivateKey must be a 44-character WireGuard key");
        return false;
    }
    if (!key_ok(cfg->wg_public)) {
        snprintf(err, err_len, "PublicKey must be a 44-character WireGuard key");
        return false;
    }
    if (cfg->wg_psk[0] && !key_ok(cfg->wg_psk)) {
        snprintf(err, err_len, "PresharedKey must be a 44-character key or omitted");
        return false;
    }
    if (cfg->wg_endpoint[0] == '\0' || cfg->wg_address[0] == '\0') {
        snprintf(err, err_len, "Address and Endpoint are required");
        return false;
    }
    cfg->wg_enabled = true;
    snprintf(err, err_len, "ok");
    return true;
}

static bool host_equals_or_child(const char *host, const char *rule)
{
    const char *suffix = rule;
    if (suffix[0] == '*' && suffix[1] == '.') {
        suffix += 2;
    } else if (suffix[0] == '.') {
        suffix += 1;
    }
    size_t hl = strlen(host);
    size_t sl = strlen(suffix);
    if (sl == 0 || hl < sl) {
        return false;
    }
    if (strcasecmp(host + hl - sl, suffix) != 0) {
        return false;
    }
    if (hl == sl) {
        return true;
    }
    if (rule[0] == '*' || rule[0] == '.') {
        return host[hl - sl - 1] == '.';
    }
    return false;
}

static bool list_has(char list[][CFG_DOMAIN_MAX + 1], int count, const char *domain, bool suffix_ok)
{
    for (int i = 0; i < count; i++) {
        if (list[i][0] == '\0') {
            continue;
        }
        if (strcasecmp(list[i], domain) == 0) {
            return true;
        }
        if (suffix_ok && (list[i][0] == '*' || list[i][0] == '.') && host_equals_or_child(domain, list[i])) {
            return true;
        }
    }
    return false;
}

bool config_block_enabled(void)
{
    return s_cfg.block_enabled;
}

bool config_domain_blocked(const char *domain)
{
    if (!domain || !domain[0]) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool allowed = list_has(s_cfg.custom_allow, s_cfg.custom_allow_n, domain, true);
    bool custom_block = list_has(s_cfg.custom_block, s_cfg.custom_block_n, domain, true);
    bool enabled = s_cfg.block_enabled;
    xSemaphoreGive(s_lock);
    if (allowed) {
        return false;
    }
    if (custom_block) {
        return true;
    }
    if (!enabled) {
        return false;
    }
    return blocklist_match(domain);
}

static bool domain_chars_ok(const char *domain)
{
    size_t n = strlen(domain);
    if (n == 0 || n > CFG_DOMAIN_MAX) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)domain[i];
        if (!(isalnum(c) || c == '.' || c == '-' || c == '*' )) {
            return false;
        }
    }
    return true;
}

int config_custom_add(bool allow, const char *domain)
{
    char norm[CFG_DOMAIN_MAX + 1];
    trim_copy(norm, sizeof(norm), domain);
    for (char *p = norm; *p; p++) {
        *p = (char)tolower((unsigned char)*p);
    }
    if (!domain_chars_ok(norm)) {
        return -1;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    char (*list)[CFG_DOMAIN_MAX + 1] = allow ? s_cfg.custom_allow : s_cfg.custom_block;
    int *count = allow ? &s_cfg.custom_allow_n : &s_cfg.custom_block_n;
    for (int i = 0; i < *count; i++) {
        if (strcmp(list[i], norm) == 0) {
            xSemaphoreGive(s_lock);
            return 0;
        }
    }
    if (*count >= CFG_CUSTOM_MAX) {
        xSemaphoreGive(s_lock);
        return -2;
    }
    snprintf(list[*count], CFG_DOMAIN_MAX + 1, "%s", norm);
    (*count)++;
    app_config_t copy = s_cfg;
    xSemaphoreGive(s_lock);
    config_save(&copy);
    return 0;
}

void config_custom_clear(bool allow)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (allow) {
        memset(s_cfg.custom_allow, 0, sizeof(s_cfg.custom_allow));
        s_cfg.custom_allow_n = 0;
    } else {
        memset(s_cfg.custom_block, 0, sizeof(s_cfg.custom_block));
        s_cfg.custom_block_n = 0;
    }
    app_config_t copy = s_cfg;
    xSemaphoreGive(s_lock);
    config_save(&copy);
}
