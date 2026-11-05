#include "auth_core.h"
#include "check.h"

int main(void)
{
    CHECK(auth_ct_equal("abcdef", "abcdef", 6));
    CHECK(!auth_ct_equal("abcdef", "abcdeg", 6));
    CHECK(!auth_ct_equal("xbcdef", "abcdef", 6));
    CHECK(auth_ct_equal("", "", 0));

    ratelimit_t rl;
    rl_init(&rl);
    const uint32_t a = 0x0204A8C0u, b = 0x0304A8C0u;
    int64_t t = 1000;

    /* Five free failures, then a 30 s lockout. */
    for (int i = 0; i < RL_FREE_FAILS - 1; i++) {
        CHECK(rl_wait_ms(&rl, a, t) == 0);
        rl_fail(&rl, a, t);
    }
    CHECK(rl_wait_ms(&rl, a, t) == 0);
    rl_fail(&rl, a, t);
    CHECK(rl_wait_ms(&rl, a, t) == RL_BASE_LOCK_MS);
    CHECK(rl_wait_ms(&rl, a, t + 10000) == RL_BASE_LOCK_MS - 10000);
    /* Another client is not affected. */
    CHECK(rl_wait_ms(&rl, b, t) == 0);

    /* The next failure after the lockout doubles it. */
    t += RL_BASE_LOCK_MS;
    CHECK(rl_wait_ms(&rl, a, t) == 0);
    rl_fail(&rl, a, t);
    CHECK(rl_wait_ms(&rl, a, t) == 2 * RL_BASE_LOCK_MS);

    /* The lockout is capped. */
    for (int i = 0; i < 12; i++) {
        t += RL_MAX_LOCK_MS;
        rl_fail(&rl, a, t);
    }
    CHECK(rl_wait_ms(&rl, a, t) == RL_MAX_LOCK_MS);

    /* Success clears the client. */
    t += RL_MAX_LOCK_MS;
    rl_success(&rl, a);
    CHECK(rl_wait_ms(&rl, a, t) == 0);
    rl_fail(&rl, a, t);
    CHECK(rl_wait_ms(&rl, a, t) == 0);

    /* A quiet client is forgotten after an hour. */
    rl_init(&rl);
    t = 0;
    for (int i = 0; i < RL_FREE_FAILS - 1; i++) rl_fail(&rl, a, t);
    t += RL_FORGET_MS + 1;
    rl_fail(&rl, a, t);
    CHECK(rl_wait_ms(&rl, a, t) == 0);

    /* Global limit: many addresses together trip the router-wide lock. */
    rl_init(&rl);
    t = 5000;
    for (uint32_t i = 0; i < RL_GLOBAL_MAX_FAILS; i++) {
        rl_fail(&rl, 0x0A04A8C0u + (i << 24), t);
    }
    CHECK(rl_wait_ms(&rl, 0x6404A8C0u, t) == RL_GLOBAL_LOCK_MS);
    CHECK(rl_wait_ms(&rl, 0x6404A8C0u, t + RL_GLOBAL_LOCK_MS) == 0);

    /* Locked clients are never evicted to make room for new ones. */
    rl_init(&rl);
    t = 0;
    for (uint32_t c = 0; c < RL_SLOTS; c++) {
        for (int i = 0; i < RL_FREE_FAILS; i++) rl_fail(&rl, 0x01000000u * (c + 1), t);
        t += 3001; /* keep under the global limit */
    }
    for (int i = 0; i < 10; i++) rl_fail(&rl, 0x7F000000u, t);
    CHECK(rl_wait_ms(&rl, 0x01000000u, t) > 0);
    CHECK(rl_wait_ms(&rl, 0x7F000000u, t) >= 1000);

    TEST_MAIN_END("auth_core");
}
