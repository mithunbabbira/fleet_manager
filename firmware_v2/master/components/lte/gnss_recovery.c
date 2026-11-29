#include <stddef.h>

#include "gnss_recovery.h"

void gnss_recovery_init(gnss_recovery_state_t *st)
{
    if (st == NULL) return;
    st->nofix_since_ms = 0;
    st->session_restart_done = false;
    st->soft_reset_done = false;
}

void gnss_recovery_note_fix(gnss_recovery_state_t *st)
{
    gnss_recovery_init(st);
}

void gnss_recovery_note_nofix(gnss_recovery_state_t *st, uint64_t now_ms)
{
    if (st == NULL || st->nofix_since_ms != 0) return;
    st->nofix_since_ms = now_ms;
}

gnss_recovery_action_t gnss_recovery_evaluate(const gnss_recovery_state_t *st,
                                              uint64_t now_ms,
                                              uint64_t session_after_ms,
                                              uint64_t soft_after_ms,
                                              uint64_t reboot_after_ms)
{
    if (st == NULL || st->nofix_since_ms == 0) {
        return GNSS_RECOVERY_NONE;
    }

    const uint64_t nofix_ms = now_ms - st->nofix_since_ms;
    if (st->soft_reset_done && nofix_ms >= reboot_after_ms) {
        return GNSS_RECOVERY_ESP_REBOOT;
    }
    if (!st->session_restart_done && nofix_ms >= session_after_ms) {
        return GNSS_RECOVERY_SESSION_RESTART;
    }
    if (st->session_restart_done && !st->soft_reset_done && nofix_ms >= soft_after_ms) {
        return GNSS_RECOVERY_SOFT_RESET;
    }
    return GNSS_RECOVERY_NONE;
}

void gnss_recovery_note_session_restart(gnss_recovery_state_t *st)
{
    if (st == NULL) return;
    st->session_restart_done = true;
}

void gnss_recovery_note_soft_reset(gnss_recovery_state_t *st, uint64_t now_ms)
{
    if (st == NULL) return;
    st->soft_reset_done = true;
    st->session_restart_done = false;
    st->nofix_since_ms = now_ms;
}
