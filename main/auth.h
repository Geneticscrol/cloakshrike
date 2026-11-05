#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define AUTH_PASS_MIN 8
#define AUTH_PASS_MAX 64
#define AUTH_TOKEN_HEX 64
#define AUTH_SESSIONS 4
#define AUTH_SESSION_MS (12LL * 60 * 60 * 1000)
#define AUTH_PBKDF2_ITERATIONS 2000

void auth_init(void);
bool auth_password_set(void);
/* Stores a new salted PBKDF2-HMAC-SHA256 hash in NVS and ends every session. */
esp_err_t auth_set_password(const char *password);
/* Constant-time check against the stored hash. False when no password is set. */
bool auth_check_password(const char *password);

/* Rate limiting of password attempts, by client IPv4 (network order). */
int64_t auth_wait_ms(uint32_t ip);
void auth_record(uint32_t ip, bool success);

/* Sessions live in RAM only and end on reboot. */
bool auth_session_create(char token[AUTH_TOKEN_HEX + 1]);
bool auth_session_valid(const char *token);
void auth_session_end(const char *token);
/* Factory reset: forget the password and every session in RAM. */
void auth_forget(void);
