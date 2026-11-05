#pragma once

/* Platform-independent parts of the admin login: constant-time comparison
   and the failed-login rate limiter. Host-testable. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Compares n bytes without an early exit. Returns true when equal. */
bool auth_ct_equal(const void *a, const void *b, size_t n);

/* Per-client limits. */
#define RL_SLOTS 8
#define RL_FREE_FAILS 5               /* failures allowed before a lockout */
#define RL_BASE_LOCK_MS 30000         /* first lockout */
#define RL_MAX_LOCK_MS (15 * 60000)   /* longest lockout */
#define RL_FORGET_MS (60 * 60000)     /* a quiet client is forgotten after this */
/* Whole-router limit, so changing address does not help an attacker. */
#define RL_GLOBAL_WINDOW_MS 60000
#define RL_GLOBAL_MAX_FAILS 20
#define RL_GLOBAL_LOCK_MS 60000

typedef struct {
    bool used;
    uint32_t ip;
    uint32_t fails;
    int64_t locked_until_ms;
    int64_t last_ms;
} rl_slot_t;

typedef struct {
    rl_slot_t slot[RL_SLOTS];
    int64_t window_start_ms;
    uint32_t window_fails;
    int64_t global_locked_until_ms;
} ratelimit_t;

void rl_init(ratelimit_t *rl);
/* Milliseconds the client must wait before another attempt, 0 if allowed. */
int64_t rl_wait_ms(ratelimit_t *rl, uint32_t ip, int64_t now_ms);
void rl_fail(ratelimit_t *rl, uint32_t ip, int64_t now_ms);
void rl_success(ratelimit_t *rl, uint32_t ip);
