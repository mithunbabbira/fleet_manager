#ifndef GNSS_RECOVERY_H
#define GNSS_RECOVERY_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    GNSS_RECOVERY_NONE = 0,
    GNSS_RECOVERY_SESSION_RESTART,
    GNSS_RECOVERY_SOFT_RESET,
    GNSS_RECOVERY_ESP_REBOOT
} gnss_recovery_action_t;

typedef struct {
    uint64_t nofix_since_ms;
    bool session_restart_done;
    bool soft_reset_done;
} gnss_recovery_state_t;

void gnss_recovery_init(gnss_recovery_state_t *st);
void gnss_recovery_note_fix(gnss_recovery_state_t *st);
void gnss_recovery_note_nofix(gnss_recovery_state_t *st, uint64_t now_ms);
gnss_recovery_action_t gnss_recovery_evaluate(const gnss_recovery_state_t *st,
                                              uint64_t now_ms,
                                              uint64_t session_after_ms,
                                              uint64_t soft_after_ms,
                                              uint64_t reboot_after_ms);
void gnss_recovery_note_session_restart(gnss_recovery_state_t *st);
void gnss_recovery_note_soft_reset(gnss_recovery_state_t *st, uint64_t now_ms);

#endif
