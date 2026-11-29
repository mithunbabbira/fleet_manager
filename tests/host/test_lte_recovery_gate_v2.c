#include <stdio.h>
#include "lte_recovery_gate.h"

static int fails;
static void expect_true(int cond, const char *msg)
{
    if (!cond) { printf("FAIL: %s\n", msg); fails++; }
}
#define MIN_MS(m) ((uint64_t)(m) * 60ULL * 1000ULL)

int main(void)
{
    lte_recovery_gate_t g;
    lte_recovery_gate_init(&g, MIN_MS(30));

    expect_true(lte_recovery_gate_evaluate(&g, LTE_RECOVERY_REQ_SOFT_RESET, 1000, false) ==
                    LTE_RECOVERY_GATE_ALLOW,
                "first soft allowed");
    expect_true(lte_recovery_gate_evaluate(&g, LTE_RECOVERY_REQ_ESP_REBOOT, 1000, false) ==
                    LTE_RECOVERY_GATE_ALLOW,
                "reboot allowed when not ota");
    expect_true(lte_recovery_gate_evaluate(&g, LTE_RECOVERY_REQ_SOFT_RESET, 1000, true) ==
                    LTE_RECOVERY_GATE_DENY,
                "ota denies soft");
    expect_true(lte_recovery_gate_evaluate(&g, LTE_RECOVERY_REQ_ESP_REBOOT, 1000, true) ==
                    LTE_RECOVERY_GATE_DENY,
                "ota denies reboot");

    lte_recovery_gate_note_soft_reset(&g, 0);
    expect_true(lte_recovery_gate_evaluate(&g, LTE_RECOVERY_REQ_SOFT_RESET, MIN_MS(1), false) ==
                    LTE_RECOVERY_GATE_DENY,
                "cooldown denies soft when reset was noted at timestamp zero");

    lte_recovery_gate_init(&g, MIN_MS(30));
    lte_recovery_gate_note_soft_reset(&g, 1000);
    expect_true(lte_recovery_gate_evaluate(&g, LTE_RECOVERY_REQ_SOFT_RESET, 1000 + MIN_MS(29), false) ==
                    LTE_RECOVERY_GATE_DENY,
                "cooldown denies soft at 29m");
    expect_true(lte_recovery_gate_evaluate(&g, LTE_RECOVERY_REQ_SOFT_RESET, 1000 + MIN_MS(30), false) ==
                    LTE_RECOVERY_GATE_ALLOW,
                "soft allowed after 30m cooldown");
    /* Reboot is not blocked by soft-reset cooldown (only by ota_busy). */
    expect_true(lte_recovery_gate_evaluate(&g, LTE_RECOVERY_REQ_ESP_REBOOT, 1000 + MIN_MS(1), false) ==
                    LTE_RECOVERY_GATE_ALLOW,
                "reboot not gated by soft cooldown");

    /* Shared gate: idempotent init keeps state and first cooldown. */
    lte_recovery_gate_shared_init(MIN_MS(30));
    lte_recovery_gate_t *sg = lte_recovery_gate_shared();
    expect_true(sg != NULL, "shared gate non-null");
    expect_true(sg->soft_reset_cooldown_ms == MIN_MS(30), "shared cooldown set");
    lte_recovery_gate_note_soft_reset(sg, 5000);
    lte_recovery_gate_shared_init(MIN_MS(5));
    expect_true(lte_recovery_gate_shared() == sg, "shared pointer stable");
    expect_true(sg->has_last_soft_reset && sg->last_soft_reset_ms == 5000,
                "second shared_init does not reset state");
    expect_true(sg->soft_reset_cooldown_ms == MIN_MS(30), "second shared_init keeps cooldown");
    expect_true(lte_recovery_gate_evaluate(sg, LTE_RECOVERY_REQ_SOFT_RESET, 5000 + MIN_MS(1),
                                           false) == LTE_RECOVERY_GATE_DENY,
                "shared gate cooldown denies soft");

    if (fails) { printf("%d failures\n", fails); return 1; }
    printf("ok\n");
    return 0;
}
