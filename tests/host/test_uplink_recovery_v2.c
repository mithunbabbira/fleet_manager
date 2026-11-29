#include <stdio.h>

#include "uplink_recovery.h"

static int fails;

static void expect_true(int cond, const char *msg)
{
    if (!cond) {
        printf("FAIL: %s\n", msg);
        fails++;
    }
}

#define MIN_MS(m) ((uint64_t)(m) * 60ULL * 1000ULL)

int main(void)
{
    const uint64_t soft_ms = MIN_MS(15);
    const uint64_t reboot_ms = MIN_MS(30);

    uplink_recovery_state_t st;
    uplink_recovery_init(&st, 1000);

    expect_true(uplink_recovery_silent_ms(&st, 1000) == 0, "silent 0 right after init");
    expect_true(uplink_recovery_evaluate(&st, 1000 + MIN_MS(5), soft_ms, reboot_ms, true, false) ==
                    UPLINK_RECOVERY_NONE,
                "no action at 5m");

    /* Healthy telemetry every 5m never triggers recovery. */
    uint64_t t = 1000;
    for (int i = 0; i < 12; ++i) {
        t += MIN_MS(5);
        expect_true(uplink_recovery_evaluate(&st, t, soft_ms, reboot_ms, true, false) ==
                        UPLINK_RECOVERY_NONE,
                    "healthy cadence stays NONE");
        uplink_recovery_note_success(&st, t);
    }

    /* Silence reaches 15m -> modem soft reset once. */
    uint64_t t_ok = t;
    expect_true(uplink_recovery_evaluate(&st, t_ok + MIN_MS(14), soft_ms, reboot_ms, true, false) ==
                    UPLINK_RECOVERY_NONE,
                "no action at 14m");
    expect_true(uplink_recovery_evaluate(&st, t_ok + MIN_MS(15), soft_ms, reboot_ms, true, false) ==
                    UPLINK_RECOVERY_MODEM_SOFT_RESET,
                "soft reset at 15m");

    uplink_recovery_note_soft_reset(&st, t_ok + MIN_MS(15));
    expect_true(st.soft_reset_count == 1, "soft_reset_count increments");

    /* After soft reset, stay NONE until 30m reboot threshold. */
    expect_true(uplink_recovery_evaluate(&st, t_ok + MIN_MS(20), soft_ms, reboot_ms, true, false) ==
                    UPLINK_RECOVERY_NONE,
                "no duplicate soft reset at 20m");
    expect_true(uplink_recovery_evaluate(&st, t_ok + MIN_MS(29), soft_ms, reboot_ms, true, false) ==
                    UPLINK_RECOVERY_NONE,
                "no reboot at 29m");

    /* OTA busy defers reboot even past 30m. */
    expect_true(uplink_recovery_evaluate(&st, t_ok + MIN_MS(35), soft_ms, reboot_ms, true, true) ==
                    UPLINK_RECOVERY_NONE,
                "ota_busy defers reboot");

    /* Disabled uplink never triggers recovery. */
    expect_true(uplink_recovery_evaluate(&st, t_ok + MIN_MS(35), soft_ms, reboot_ms, false,
                                         false) == UPLINK_RECOVERY_NONE,
                "disabled defers reboot");

    /* Once OTA clears at 30m+, trigger ESP reboot. */
    expect_true(uplink_recovery_evaluate(&st, t_ok + MIN_MS(30), soft_ms, reboot_ms, true, false) ==
                    UPLINK_RECOVERY_ESP_REBOOT,
                "reboot at 30m");

    /* Success clears escalation so a future outage runs soft reset first again. */
    uint64_t t2 = t_ok + MIN_MS(31);
    uplink_recovery_note_success(&st, t2);
    expect_true(st.soft_reset_tried == false, "success clears soft_reset_tried");
    expect_true(uplink_recovery_evaluate(&st, t2 + MIN_MS(15), soft_ms, reboot_ms, true, false) ==
                    UPLINK_RECOVERY_MODEM_SOFT_RESET,
                "next outage escalates through soft reset again");

    /* If OTA delayed soft reset past 30m, run soft reset first and honor 2m grace before reboot. */
    uplink_recovery_init(&st, 0);
    expect_true(uplink_recovery_evaluate(&st, MIN_MS(31), soft_ms, reboot_ms, true, false) ==
                    UPLINK_RECOVERY_MODEM_SOFT_RESET,
                "delayed outage still tries soft reset before reboot");
    uplink_recovery_note_soft_reset(&st, MIN_MS(31));
    expect_true(uplink_recovery_evaluate(&st, MIN_MS(32), soft_ms, reboot_ms, true, false) ==
                    UPLINK_RECOVERY_NONE,
                "grace window holds reboot for 2m after soft reset");
    expect_true(uplink_recovery_evaluate(&st, MIN_MS(33), soft_ms, reboot_ms, true, false) ==
                    UPLINK_RECOVERY_ESP_REBOOT,
                "reboot fires once 2m grace window elapses");

    /* reboot_after_ms == 0 disables recovery. */
    expect_true(uplink_recovery_evaluate(&st, MIN_MS(100), soft_ms, 0, true, false) ==
                    UPLINK_RECOVERY_NONE,
                "zero reboot threshold disables recovery");

    if (fails) {
        printf("%d failures\n", fails);
        return 1;
    }
    printf("ok\n");
    return 0;
}
