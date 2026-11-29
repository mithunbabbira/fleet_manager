#ifndef LTE_RECOVERY_GATE_H
#define LTE_RECOVERY_GATE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    LTE_RECOVERY_GATE_DENY = 0,
    LTE_RECOVERY_GATE_ALLOW
} lte_recovery_gate_result_t;

typedef enum {
    LTE_RECOVERY_REQ_SOFT_RESET = 1,
    LTE_RECOVERY_REQ_ESP_REBOOT
} lte_recovery_request_t;

typedef struct {
    uint64_t last_soft_reset_ms;
    uint64_t soft_reset_cooldown_ms;
    bool has_last_soft_reset;
} lte_recovery_gate_t;

void lte_recovery_gate_init(lte_recovery_gate_t *g, uint64_t soft_reset_cooldown_ms);
lte_recovery_gate_result_t lte_recovery_gate_evaluate(const lte_recovery_gate_t *g,
                                                      lte_recovery_request_t req,
                                                      uint64_t now_ms,
                                                      bool ota_busy);
void lte_recovery_gate_note_soft_reset(lte_recovery_gate_t *g, uint64_t now_ms);

/** Process-wide gate shared by uplink and GNSS recovery. Idempotent: first call wins. */
void lte_recovery_gate_shared_init(uint64_t soft_reset_cooldown_ms);
lte_recovery_gate_t *lte_recovery_gate_shared(void);

/**
 * Thread-safe wrappers for the shared gate (gps_task + uplink recovery_task). Each takes the
 * gate mutex around evaluate (+ note for soft reset). On host builds the lock is a no-op.
 * Return false (deny) if the shared gate is not initialised or the lock times out.
 */

/** Evaluate soft reset; if allowed, atomically records it (starts cooldown) and returns true. */
bool lte_recovery_gate_shared_try_soft_reset(uint64_t now_ms, bool ota_busy);
/** Evaluate ESP reboot against the shared gate. */
bool lte_recovery_gate_shared_allow_reboot(uint64_t now_ms, bool ota_busy);

/**
 * OTA-busy hook. The lte component cannot depend on ota (ota REQUIRES lte), so the uplink
 * component registers a callback (ota_cloud_is_busy() || ota_flash_is_busy()) at init.
 */
typedef bool (*lte_recovery_ota_busy_fn_t)(void);
void lte_recovery_gate_set_ota_busy_cb(lte_recovery_ota_busy_fn_t cb);
/** True if a registered OTA-busy callback reports busy; false if none registered. */
bool lte_recovery_gate_external_ota_busy(void);

#endif
