#include "auth_core.h"

#include <string.h>

bool auth_ct_equal(const void *a, const void *b, size_t n)
{
    const volatile uint8_t *x = (const volatile uint8_t *)a;
    const volatile uint8_t *y = (const volatile uint8_t *)b;
    uint8_t diff = 0;
    for (size_t i = 0; i < n; i++) {
        diff |= (uint8_t)(x[i] ^ y[i]);
    }
    return diff == 0;
}

void rl_init(ratelimit_t *rl)
{
    memset(rl, 0, sizeof(*rl));
}

static rl_slot_t *find(ratelimit_t *rl, uint32_t ip, int64_t now_ms, bool create)
{
    rl_slot_t *free_slot = NULL;
    rl_slot_t *oldest = NULL;
    for (int i = 0; i < RL_SLOTS; i++) {
        rl_slot_t *s = &rl->slot[i];
        if (s->used && now_ms - s->last_ms > RL_FORGET_MS && now_ms >= s->locked_until_ms) {
            s->used = false;
        }
        if (s->used && s->ip == ip) {
            return s;
        }
        if (!s->used && !free_slot) {
            free_slot = s;
        }
        /* Never evict a client that is currently locked out. */
        if (s->used && now_ms >= s->locked_until_ms && (!oldest || s->last_ms < oldest->last_ms)) {
            oldest = s;
        }
    }
    if (!create) {
        return NULL;
    }
    rl_slot_t *s = free_slot ? free_slot : oldest;
    if (!s) {
        return NULL;
    }
    memset(s, 0, sizeof(*s));
    s->used = true;
    s->ip = ip;
    s->last_ms = now_ms;
    return s;
}

int64_t rl_wait_ms(ratelimit_t *rl, uint32_t ip, int64_t now_ms)
{
    int64_t wait = 0;
    if (now_ms < rl->global_locked_until_ms) {
        wait = rl->global_locked_until_ms - now_ms;
    }
    rl_slot_t *s = find(rl, ip, now_ms, false);
    if (s && now_ms < s->locked_until_ms && s->locked_until_ms - now_ms > wait) {
        wait = s->locked_until_ms - now_ms;
    }
    /* Table full of locked clients: refuse new clients until one expires. */
    if (!s) {
        bool all_locked = true;
        for (int i = 0; i < RL_SLOTS; i++) {
            if (!rl->slot[i].used || now_ms >= rl->slot[i].locked_until_ms) {
                all_locked = false;
                break;
            }
        }
        if (all_locked && wait < 1000) {
            wait = 1000;
        }
    }
    return wait;
}

void rl_fail(ratelimit_t *rl, uint32_t ip, int64_t now_ms)
{
    if (now_ms - rl->window_start_ms >= RL_GLOBAL_WINDOW_MS) {
        rl->window_start_ms = now_ms;
        rl->window_fails = 0;
    }
    rl->window_fails++;
    if (rl->window_fails >= RL_GLOBAL_MAX_FAILS) {
        rl->global_locked_until_ms = now_ms + RL_GLOBAL_LOCK_MS;
        rl->window_fails = 0;
        rl->window_start_ms = now_ms;
    }

    rl_slot_t *s = find(rl, ip, now_ms, true);
    if (!s) {
        return;
    }
    s->fails++;
    s->last_ms = now_ms;
    if (s->fails >= RL_FREE_FAILS) {
        uint32_t extra = s->fails - RL_FREE_FAILS;
        int64_t lock = RL_BASE_LOCK_MS;
        while (extra-- > 0 && lock < RL_MAX_LOCK_MS) {
            lock *= 2;
        }
        if (lock > RL_MAX_LOCK_MS) {
            lock = RL_MAX_LOCK_MS;
        }
        s->locked_until_ms = now_ms + lock;
    }
}

void rl_success(ratelimit_t *rl, uint32_t ip)
{
    for (int i = 0; i < RL_SLOTS; i++) {
        if (rl->slot[i].used && rl->slot[i].ip == ip) {
            rl->slot[i].used = false;
        }
    }
}
