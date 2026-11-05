#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool sta_connected;
    bool sta_got_ip;
    bool wg_up;
    bool time_synced;
    bool napt_on;
    bool oled_ok;
    int rssi;
    int clients;
    uint32_t dns_queries;
    uint32_t dns_blocked;
    uint32_t dns_forwarded;
    uint32_t dns_failed;
    uint32_t dns_bypass;
    uint32_t fwd_killed;
    uint32_t inbound_dropped;
    int32_t wg_age_s;
    char dns_recent[8][48];
    int dns_recent_n;
    char sta_ip[16];
    char wg_error[64];
} router_status_t;

void status_init(void);
void status_get(router_status_t *out);

void status_set_sta(bool connected, bool got_ip, int rssi, const char *ip);
void status_set_clients(int clients);
void status_set_wg(bool up, bool time_synced, const char *error);
void status_set_napt(bool on);
void status_set_oled(bool ok);
void status_add_dns(bool blocked, bool forwarded, bool failed, const char *name);
void status_note_bypass(void);
void status_note_killed(void);
void status_note_inbound_drop(void);
void status_set_wg_age(int32_t seconds);
