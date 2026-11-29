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

#endif
