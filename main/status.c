#include "status.h"

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static router_status_t s_status;
static SemaphoreHandle_t s_lock;

void status_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    memset(&s_status, 0, sizeof(s_status));
    snprintf(s_status.sta_ip, sizeof(s_status.sta_ip), "-");
    s_status.wg_age_s = -1;
}

void status_get(router_status_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_lock);
}

void status_set_sta(bool connected, bool got_ip, int rssi, const char *ip)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.sta_connected = connected;
    s_status.sta_got_ip = got_ip;
    s_status.rssi = rssi;
    snprintf(s_status.sta_ip, sizeof(s_status.sta_ip), "%s", (ip && ip[0]) ? ip : "-");
    if (!got_ip) {
        s_status.wg_up = false;
        s_status.napt_on = false;
    }
    xSemaphoreGive(s_lock);
}

void status_set_clients(int clients)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.clients = clients;
    xSemaphoreGive(s_lock);
}

void status_set_wg(bool up, bool time_synced, const char *error)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.wg_up = up;
    s_status.time_synced = time_synced;
    snprintf(s_status.wg_error, sizeof(s_status.wg_error), "%s", error ? error : "");
    xSemaphoreGive(s_lock);
}

void status_set_napt(bool on)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.napt_on = on;
    xSemaphoreGive(s_lock);
}

void status_set_oled(bool ok)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.oled_ok = ok;
    xSemaphoreGive(s_lock);
}

void status_add_dns(bool blocked, bool forwarded, bool failed, const char *name)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.dns_queries++;
    if (blocked) {
        s_status.dns_blocked++;
        if (name && name[0]) {
            memmove(&s_status.dns_recent[1], &s_status.dns_recent[0], 7 * sizeof(s_status.dns_recent[0]));
            snprintf(s_status.dns_recent[0], sizeof(s_status.dns_recent[0]), "%s", name);
            if (s_status.dns_recent_n < 8) {
                s_status.dns_recent_n++;
            }
        }
    }
    if (forwarded) {
        s_status.dns_forwarded++;
    }
    if (failed) {
        s_status.dns_failed++;
    }
    xSemaphoreGive(s_lock);
}

void status_note_bypass(void)
{
    __atomic_fetch_add(&s_status.dns_bypass, 1, __ATOMIC_RELAXED);
}

void status_note_killed(void)
{
    __atomic_fetch_add(&s_status.fwd_killed, 1, __ATOMIC_RELAXED);
}

void status_note_inbound_drop(void)
{
    __atomic_fetch_add(&s_status.inbound_dropped, 1, __ATOMIC_RELAXED);
}

void status_set_wg_age(int32_t seconds)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.wg_age_s = seconds;
    xSemaphoreGive(s_lock);
}
