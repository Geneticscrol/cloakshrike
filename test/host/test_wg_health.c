#include "check.h"
#include "wg_health.h"

int main(void)
{
    /* Nothing heard yet: unknown, and that counts as stale. */
    CHECK(wg_life_age_ms(5000, 0, false, 0) == WG_AGE_UNKNOWN);
    CHECK(wg_is_stale(WG_AGE_UNKNOWN, 180));

    /* The newer of last_rx and the current handshake wins. */
    CHECK(wg_life_age_ms(100000, 90000, true, 40000) == 10000);
    CHECK(wg_life_age_ms(100000, 20000, true, 95000) == 5000);
    CHECK(wg_life_age_ms(100000, 0, true, 70000) == 30000);
    CHECK(wg_life_age_ms(100000, 60000, false, 99000) == 40000);

    /* Threshold: stale only once strictly past the timeout. */
    CHECK(!wg_is_stale(180000, 180));
    CHECK(wg_is_stale(180001, 180));
    CHECK(!wg_is_stale(25000, 180));

    /* The applied timeout never drops below 150 s plus the keepalive. */
    CHECK(wg_effective_timeout_s(180, 25) == 180);
    CHECK(wg_effective_timeout_s(150, 25) == 175);
    CHECK(wg_effective_timeout_s(180, 120) == 270);
    CHECK(wg_effective_timeout_s(3600, 25) == 3600);

    /* sys_now() wraps after about 49.7 days; ages stay right across the wrap. */
    CHECK(wg_life_age_ms(1000, 0xFFFFF000u, false, 0) == 1000 + 0x1000);

    TEST_MAIN_END("wg_health");
}
