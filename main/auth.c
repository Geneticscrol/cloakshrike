#include "auth.h"

#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "nvs.h"

#include "auth_core.h"

static const char *TAG = "auth";
static const char *NS = "shrike";

#define SALT_LEN 16
#define HASH_LEN 32

typedef struct {
    bool used;
    uint8_t token[AUTH_TOKEN_HEX / 2];
    int64_t created_ms;
} session_t;

static SemaphoreHandle_t s_lock;
static bool s_have_hash;
static uint8_t s_salt[SALT_LEN];
static uint8_t s_hash[HASH_LEN];
static uint32_t s_iterations = AUTH_PBKDF2_ITERATIONS;
static session_t s_sessions[AUTH_SESSIONS];
static ratelimit_t s_rl;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static bool derive(const char *password, const uint8_t *salt, uint32_t iterations, uint8_t out[HASH_LEN])
{
    int rc = mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,
                                           (const unsigned char *)password, strlen(password),
                                           salt, SALT_LEN, iterations, HASH_LEN, out);
    return rc == 0;
}

void auth_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    rl_init(&s_rl);
    memset(s_sessions, 0, sizeof(s_sessions));
    s_have_hash = false;

    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGW(TAG, "no admin password yet, first-run setup required");
        return;
    }
    size_t salt_len = sizeof(s_salt);
    size_t hash_len = sizeof(s_hash);
    uint32_t iter = AUTH_PBKDF2_ITERATIONS;
    if (nvs_get_blob(h, "adm_salt", s_salt, &salt_len) == ESP_OK && salt_len == SALT_LEN &&
        nvs_get_blob(h, "adm_hash", s_hash, &hash_len) == ESP_OK && hash_len == HASH_LEN) {
        nvs_get_u32(h, "adm_iter", &iter);
        s_iterations = (iter >= 1000 && iter <= 1000000) ? iter : AUTH_PBKDF2_ITERATIONS;
        s_have_hash = true;
    }
    nvs_close(h);
    if (!s_have_hash) {
        ESP_LOGW(TAG, "no admin password yet, first-run setup required");
    }
}

bool auth_password_set(void)
{
    return s_have_hash;
}

esp_err_t auth_set_password(const char *password)
{
    size_t n = password ? strlen(password) : 0;
    if (n < AUTH_PASS_MIN || n > AUTH_PASS_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t salt[SALT_LEN];
    uint8_t hash[HASH_LEN];
    esp_fill_random(salt, sizeof(salt));
    if (!derive(password, salt, AUTH_PBKDF2_ITERATIONS, hash)) {
        return ESP_FAIL;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(h, "adm_salt", salt, sizeof(salt));
    if (err == ESP_OK) err = nvs_set_blob(h, "adm_hash", hash, sizeof(hash));
    if (err == ESP_OK) err = nvs_set_u32(h, "adm_iter", AUTH_PBKDF2_ITERATIONS);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) {
        return err;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_salt, salt, sizeof(salt));
    memcpy(s_hash, hash, sizeof(hash));
    s_iterations = AUTH_PBKDF2_ITERATIONS;
    s_have_hash = true;
    memset(s_sessions, 0, sizeof(s_sessions));
    xSemaphoreGive(s_lock);
    memset(hash, 0, sizeof(hash));
    ESP_LOGI(TAG, "admin password set");
    return ESP_OK;
}

bool auth_check_password(const char *password)
{
    if (!password || !s_have_hash) {
        return false;
    }
    uint8_t salt[SALT_LEN];
    uint8_t want[HASH_LEN];
    uint32_t iter;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(salt, s_salt, sizeof(salt));
    memcpy(want, s_hash, sizeof(want));
    iter = s_iterations;
    xSemaphoreGive(s_lock);

    uint8_t got[HASH_LEN];
    /* Long inputs are still hashed so timing does not reveal the length rule. */
    bool ok = derive(password, salt, iter, got) && auth_ct_equal(got, want, HASH_LEN) &&
              strlen(password) <= AUTH_PASS_MAX;
    memset(got, 0, sizeof(got));
    memset(want, 0, sizeof(want));
    return ok;
}

int64_t auth_wait_ms(uint32_t ip)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int64_t w = rl_wait_ms(&s_rl, ip, now_ms());
    xSemaphoreGive(s_lock);
    return w;
}

void auth_record(uint32_t ip, bool success)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (success) {
        rl_success(&s_rl, ip);
    } else {
        rl_fail(&s_rl, ip, now_ms());
    }
    xSemaphoreGive(s_lock);
    if (!success) {
        ESP_LOGW(TAG, "failed login from " "%u.%u.%u.%u", (unsigned)(ip & 0xff), (unsigned)((ip >> 8) & 0xff),
                 (unsigned)((ip >> 16) & 0xff), (unsigned)(ip >> 24));
    }
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static bool parse_token(const char *hex, uint8_t out[AUTH_TOKEN_HEX / 2])
{
    if (!hex || strlen(hex) != AUTH_TOKEN_HEX) {
        return false;
    }
    for (int i = 0; i < AUTH_TOKEN_HEX / 2; i++) {
        int a = hexval(hex[2 * i]);
        int b = hexval(hex[2 * i + 1]);
        if (a < 0 || b < 0) {
            return false;
        }
        out[i] = (uint8_t)((a << 4) | b);
    }
    return true;
}

bool auth_session_create(char token[AUTH_TOKEN_HEX + 1])
{
    uint8_t raw[AUTH_TOKEN_HEX / 2];
    esp_fill_random(raw, sizeof(raw));
    int64_t now = now_ms();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    session_t *slot = NULL;
    for (int i = 0; i < AUTH_SESSIONS; i++) {
        session_t *s = &s_sessions[i];
        if (!s->used || now - s->created_ms > AUTH_SESSION_MS) {
            slot = s;
            break;
        }
        if (!slot || s->created_ms < slot->created_ms) {
            slot = s; /* replace the oldest session */
        }
    }
    slot->used = true;
    memcpy(slot->token, raw, sizeof(raw));
    slot->created_ms = now;
    xSemaphoreGive(s_lock);
    for (int i = 0; i < AUTH_TOKEN_HEX / 2; i++) {
        snprintf(token + 2 * i, 3, "%02x", raw[i]);
    }
    memset(raw, 0, sizeof(raw));
    return true;
}

bool auth_session_valid(const char *token)
{
    uint8_t raw[AUTH_TOKEN_HEX / 2];
    if (!parse_token(token, raw)) {
        return false;
    }
    int64_t now = now_ms();
    bool ok = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < AUTH_SESSIONS; i++) {
        session_t *s = &s_sessions[i];
        bool live = s->used && now - s->created_ms <= AUTH_SESSION_MS;
        /* Compare every slot so the time taken does not depend on which matched. */
        bool same = auth_ct_equal(s->token, raw, sizeof(raw));
        ok |= (live && same);
    }
    xSemaphoreGive(s_lock);
    return ok;
}

void auth_session_end(const char *token)
{
    uint8_t raw[AUTH_TOKEN_HEX / 2];
    if (!parse_token(token, raw)) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < AUTH_SESSIONS; i++) {
        if (s_sessions[i].used && auth_ct_equal(s_sessions[i].token, raw, sizeof(raw))) {
            memset(&s_sessions[i], 0, sizeof(s_sessions[i]));
        }
    }
    xSemaphoreGive(s_lock);
}

void auth_forget(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(s_sessions, 0, sizeof(s_sessions));
    s_have_hash = false;
    xSemaphoreGive(s_lock);
}
