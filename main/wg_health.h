#pragma once

/* Liveness arithmetic for the WireGuard peer. Header-only so it can be
   unit-tested on a host. Times are lwIP sys_now() milliseconds, which wrap. */

#include <stdbool.h>
#include <stdint.h>

#define WG_AGE_UNKNOWN UINT32_MAX

/*
 * Age in ms of the most recent sign of life from the peer: a decrypted data or
 * keepalive packet (last_rx) or the completion of a handshake (the current
 * keypair's creation time). WG_AGE_UNKNOWN when neither exists.
 */
static inline uint32_t wg_life_age_ms(uint32_t now, uint32_t last_rx, bool keypair_valid,
                                      uint32_t keypair_ms)
{
    uint32_t age = WG_AGE_UNKNOWN;
    if (last_rx != 0) {
        age = now - last_rx;
    }
    if (keypair_valid) {
        uint32_t k = now - keypair_ms;
        if (k < age) {
            age = k;
        }
    }
    return age;
}

/*
 * Timeout actually applied. A healthy tunnel hears from the peer at least once
 * per rekey: the first packet sent after 120 s starts a handshake, and with a
 * persistent keepalive of K seconds that send happens by 120 + K. Allow 30 s
 * more for handshake retries, so a long keepalive never trips the check.
 */
static inline uint32_t wg_effective_timeout_s(uint32_t configured_s, uint32_t keepalive_s)
{
    uint32_t floor_s = 150u + keepalive_s;
    return configured_s > floor_s ? configured_s : floor_s;
}

static inline bool wg_is_stale(uint32_t age_ms, uint32_t timeout_s)
{
    return age_ms == WG_AGE_UNKNOWN || age_ms > timeout_s * 1000u;
}
