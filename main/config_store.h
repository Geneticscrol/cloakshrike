#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CFG_SSID_MAX 32
#define CFG_PASS_MAX 63
#define CFG_KEY_MAX 44
#define CFG_HOST_MAX 120
#define CFG_DOMAIN_MAX 63
#define CFG_CUSTOM_MAX 16

/* Seconds without a sign of life from the WireGuard peer before the tunnel is
   declared dead. WireGuard rejects a session 180 s after its handshake. */
#define CFG_WG_STALE_DEFAULT 180
#define CFG_WG_STALE_MIN 150
#define CFG_WG_STALE_MAX 3600

typedef struct {
    char sta_ssid[CFG_SSID_MAX + 1];
    char sta_pass[CFG_PASS_MAX + 1];
    char ap_ssid[CFG_SSID_MAX + 1];
    char ap_pass[CFG_PASS_MAX + 1];
    char wg_private[CFG_KEY_MAX + 1];
    char wg_public[CFG_KEY_MAX + 1];
    char wg_psk[CFG_KEY_MAX + 1];
    char wg_endpoint[CFG_HOST_MAX + 1];
    char wg_address[16];
    char wg_netmask[16];
    uint16_t wg_port;
    uint16_t wg_keepalive;
    uint16_t wg_stale_s;
    bool wg_enabled;
    bool block_enabled;
    bool kill_switch;
    char upstream_dns[16];
    char custom_block[CFG_CUSTOM_MAX][CFG_DOMAIN_MAX + 1];
    char custom_allow[CFG_CUSTOM_MAX][CFG_DOMAIN_MAX + 1];
    int custom_block_n;
    int custom_allow_n;
} app_config_t;

void config_load(void);
const app_config_t *config_get(void);
void config_save(const app_config_t *cfg);
void config_update(const app_config_t *cfg);
void config_factory_reset(void);

bool config_wg_ready(const app_config_t *cfg);
bool config_import_wg_quick(const char *text, app_config_t *cfg, char *err, size_t err_len);

bool config_block_enabled(void);
bool config_domain_blocked(const char *domain);
int config_custom_add(bool allow, const char *domain);
void config_custom_clear(bool allow);
