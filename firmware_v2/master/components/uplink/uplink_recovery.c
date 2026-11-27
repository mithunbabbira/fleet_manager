#include "uplink_recovery.h"

#include <stddef.h>
#include <string.h>

void uplink_recovery_init(uplink_recovery_state_t *st, uint64_t now_ms)
{
    if (st == NULL) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->last_ok_ms = now_ms;
}

void uplink_recovery_note_success(uplink_recovery_state_t *st, uint64_t now_ms)
{
    if (st == NULL) {
        return;
    }
    st->last_ok_ms = now_ms;
    st->soft_reset_tried = false;
    st->soft_reset_ms = 0;
}

void uplink_recovery_note_soft_reset(uplink_recovery_state_t *st, uint64_t now_ms)
{
    if (st == NULL) {
        return;
    }
    st->soft_reset_tried = true;
    st->soft_reset_ms = now_ms;
    st->soft_reset_count++;
}

uint64_t uplink_recovery_silent_ms(const uplink_recovery_state_t *st, uint64_t now_ms)
{
    if (st == NULL || now_ms < st->last_ok_ms) {
        return 0;
    }
    return now_ms - st->last_ok_ms;
}

uplink_recovery_action_t uplink_recovery_evaluate(const uplink_recovery_state_t *st,
                                                  uint64_t now_ms,
                                                  uint64_t soft_reset_after_ms,
                                                  uint64_t reboot_after_ms,
                                                  bool enabled,
                                                  bool ota_busy)
{
    if (st == NULL || !enabled || ota_busy || reboot_after_ms == 0) {
        return UPLINK_RECOVERY_NONE;
    }

    uint64_t silent = uplink_recovery_silent_ms(st, now_ms);
    bool use_soft_reset = (soft_reset_after_ms > 0 && soft_reset_after_ms < reboot_after_ms);

    if (use_soft_reset && !st->soft_reset_tried && silent >= soft_reset_after_ms) {
        return UPLINK_RECOVERY_MODEM_SOFT_RESET;
    }

    if (silent >= reboot_after_ms) {
        if (st->soft_reset_tried && now_ms >= st->soft_reset_ms &&
            (now_ms - st->soft_reset_ms) < UPLINK_RECOVERY_POST_RESET_GRACE_MS) {
            return UPLINK_RECOVERY_NONE;
        }
        return UPLINK_RECOVERY_ESP_REBOOT;
    }

    return UPLINK_RECOVERY_NONE;
}
