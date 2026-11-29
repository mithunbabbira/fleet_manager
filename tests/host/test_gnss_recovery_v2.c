#include <stdio.h>
#include "gnss_recovery.h"

static int fails;
static void expect_true(int cond, const char *msg)
{
    if (!cond) { printf("FAIL: %s\n", msg); fails++; }
}
#define MIN_MS(m) ((uint64_t)(m) * 60ULL * 1000ULL)

int main(void)
{
    const uint64_t sess = MIN_MS(15), soft = MIN_MS(30), reboot = MIN_MS(45);
    gnss_recovery_state_t st;
    gnss_recovery_init(&st);

    expect_true(gnss_recovery_evaluate(&st, 1000, sess, soft, reboot) == GNSS_RECOVERY_NONE,
                "no nofix yet");

    gnss_recovery_note_nofix(&st, 1000);
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(14), sess, soft, reboot) ==
                    GNSS_RECOVERY_NONE,
                "14m still wait");
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(15), sess, soft, reboot) ==
                    GNSS_RECOVERY_SESSION_RESTART,
                "15m session restart");

    gnss_recovery_note_session_restart(&st);
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(29), sess, soft, reboot) ==
                    GNSS_RECOVERY_NONE,
                "no soft before 30m");
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(30), sess, soft, reboot) ==
                    GNSS_RECOVERY_SOFT_RESET,
                "30m soft reset");

    gnss_recovery_note_soft_reset(&st, 1000 + MIN_MS(30));
    expect_true(st.session_restart_done == false, "soft clears session_restart_done");
    /* After soft, nofix_since resets; mid acquire may request another light session restart. */
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(30) + MIN_MS(15), sess, soft, reboot) ==
                    GNSS_RECOVERY_SESSION_RESTART,
                "15m after soft may session-restart again");
    gnss_recovery_note_session_restart(&st);
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(30) + MIN_MS(44), sess, soft, reboot) ==
                    GNSS_RECOVERY_NONE,
                "no reboot before 45m from post-soft nofix_since");
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(30) + MIN_MS(45), sess, soft, reboot) ==
                    GNSS_RECOVERY_ESP_REBOOT,
                "reboot 45m after soft-reset acquire window start");

    gnss_recovery_note_fix(&st);
    expect_true(st.nofix_since_ms == 0 && !st.soft_reset_done, "fix clears outage");

    if (fails) { printf("%d failures\n", fails); return 1; }
    printf("ok\n");
    return 0;
}
