#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Minimum time to let a freshly soft-reset modem re-register before ESP reboot. */
#define UPLINK_RECOVERY_POST_RESET_GRACE_MS (2ULL * 60ULL * 1000ULL)

typedef enum {
    UPLINK_RECOVERY_NONE = 0,
    UPLINK_RECOVERY_MODEM_SOFT_RESET,
    UPLINK_RECOVERY_ESP_REBOOT,
} uplink_recovery_action_t;

typedef struct {
    uint64_t last_ok_ms;
    uint64_t soft_reset_ms;
    uint32_t soft_reset_count;
    bool soft_reset_tried;
} uplink_recovery_state_t;

/** @brief Initialize state anchored at boot time (prevents fast reboot loops). */
void uplink_recovery_init(uplink_recovery_state_t *st, uint64_t now_ms);

/** @brief Record a successful uplink POST; clears silence timer and escalation. */
void uplink_recovery_note_success(uplink_recovery_state_t *st, uint64_t now_ms);

/** @brief Record that a modem soft reset (AT+CFUN=1,1) was attempted. */
void uplink_recovery_note_soft_reset(uplink_recovery_state_t *st, uint64_t now_ms);

/** @brief Elapsed ms since last successful POST (or boot). */
uint64_t uplink_recovery_silent_ms(const uplink_recovery_state_t *st, uint64_t now_ms);

/**
 * @brief Decide next recovery step from silence duration and escalation state.
 *
 * Escalation:
 *   1. At @p soft_reset_after_ms: UPLINK_RECOVERY_MODEM_SOFT_RESET (once per outage).
 *   2. At @p reboot_after_ms (and at least UPLINK_RECOVERY_POST_RESET_GRACE_MS after
 *      any soft reset): UPLINK_RECOVERY_ESP_REBOOT.
 *
 * Defers all actions when !@p enabled, @p ota_busy, or @p reboot_after_ms == 0.
 */
uplink_recovery_action_t uplink_recovery_evaluate(const uplink_recovery_state_t *st,
                                                  uint64_t now_ms,
                                                  uint64_t soft_reset_after_ms,
                                                  uint64_t reboot_after_ms,
                                                  bool enabled,
                                                  bool ota_busy);

#ifdef __cplusplus
}
#endif
