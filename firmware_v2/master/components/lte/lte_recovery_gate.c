#include <stddef.h>

#include "lte_recovery_gate.h"

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
static SemaphoreHandle_t s_shared_mu;
#define GATE_LOCK_CREATE() (s_shared_mu = xSemaphoreCreateMutex(), s_shared_mu != NULL)
#define GATE_LOCK()        (xSemaphoreTake(s_shared_mu, pdMS_TO_TICKS(1000)) == pdTRUE)
#define GATE_UNLOCK()      xSemaphoreGive(s_shared_mu)
#else
/* Host tests are single-threaded: locking is a no-op. */
#define GATE_LOCK_CREATE() (true)
#define GATE_LOCK()        (true)
#define GATE_UNLOCK()      ((void)0)
#endif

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
static lte_recovery_ota_busy_fn_t s_ota_busy_cb;

void lte_recovery_gate_shared_init(uint64_t soft_reset_cooldown_ms)
{
    if (s_shared_inited) return;
    if (!GATE_LOCK_CREATE()) return;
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

void lte_recovery_gate_set_ota_busy_cb(lte_recovery_ota_busy_fn_t cb)
{
    s_ota_busy_cb = cb;
}

bool lte_recovery_gate_external_ota_busy(void)
{
    lte_recovery_ota_busy_fn_t cb = s_ota_busy_cb;
    return cb != NULL && cb();
}

bool lte_recovery_gate_shared_try_soft_reset(uint64_t now_ms, bool ota_busy)
{
    if (!s_shared_inited || !GATE_LOCK()) return false;
    bool allow = lte_recovery_gate_evaluate(&s_shared_gate, LTE_RECOVERY_REQ_SOFT_RESET, now_ms,
                                            ota_busy) == LTE_RECOVERY_GATE_ALLOW;
    if (allow) {
        /* Evaluate + note are one critical section: a concurrent ladder sees the cooldown. */
        lte_recovery_gate_note_soft_reset(&s_shared_gate, now_ms);
    }
    GATE_UNLOCK();
    return allow;
}

bool lte_recovery_gate_shared_allow_reboot(uint64_t now_ms, bool ota_busy)
{
    if (!s_shared_inited || !GATE_LOCK()) return false;
    bool allow = lte_recovery_gate_evaluate(&s_shared_gate, LTE_RECOVERY_REQ_ESP_REBOOT, now_ms,
                                            ota_busy) == LTE_RECOVERY_GATE_ALLOW;
    GATE_UNLOCK();
    return allow;
}
