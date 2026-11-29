#include <stddef.h>

#include "lte_recovery_gate.h"

void lte_recovery_gate_init(lte_recovery_gate_t *g, uint64_t soft_reset_cooldown_ms)
{
    if (g == NULL) return;
    g->last_soft_reset_ms = 0;
    g->soft_reset_cooldown_ms = soft_reset_cooldown_ms;
    g->has_last_soft_reset = false;
}

lte_recovery_gate_result_t lte_recovery_gate_evaluate(const lte_recovery_gate_t *g,
                                                      lte_recovery_request_t req,
                                                      uint64_t now_ms,
                                                      bool ota_busy)
{
    if (g == NULL || ota_busy) {
        return LTE_RECOVERY_GATE_DENY;
    }
    if (req == LTE_RECOVERY_REQ_SOFT_RESET) {
        if (g->has_last_soft_reset && now_ms >= g->last_soft_reset_ms &&
            (now_ms - g->last_soft_reset_ms) < g->soft_reset_cooldown_ms) {
            return LTE_RECOVERY_GATE_DENY;
        }
        return LTE_RECOVERY_GATE_ALLOW;
    }
    if (req == LTE_RECOVERY_REQ_ESP_REBOOT) {
        return LTE_RECOVERY_GATE_ALLOW;
    }
    return LTE_RECOVERY_GATE_DENY;
}

static lte_recovery_gate_t s_shared_gate;
static bool s_shared_inited;

void lte_recovery_gate_shared_init(uint64_t soft_reset_cooldown_ms)
{
    if (s_shared_inited) return;
    lte_recovery_gate_init(&s_shared_gate, soft_reset_cooldown_ms);
    s_shared_inited = true;
}

lte_recovery_gate_t *lte_recovery_gate_shared(void)
{
    return &s_shared_gate;
}

void lte_recovery_gate_note_soft_reset(lte_recovery_gate_t *g, uint64_t now_ms)
{
    if (g == NULL) return;
    g->last_soft_reset_ms = now_ms;
    g->has_last_soft_reset = true;
}
