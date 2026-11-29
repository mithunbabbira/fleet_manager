# Field LTE + GNSS Auto-Recovery Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Trucks auto-recover from telemetry silence and GNSS wedge (session restart → shared-gated soft reset → ESP reboot) without a laptop, without thrashing CFUN during OTA.

**Architecture:** Two detectors (`uplink_recovery` silence + `gnss_recovery` no-fix) request heavy actions through one host-testable `lte_recovery_gate` (30 min soft-reset cooldown, deny while OTA busy). Light GNSS session restart stays local to `gps_task`. Revise uncommitted draft on `feat/gnss-nofix-recovery` to match the spec — do not ship the 10/15 draft as-is.

**Tech Stack:** ESP-IDF 5.2.x, Quectel EC200U AT (`QGPS` / `QGPSLOC` / `CFUN=1,1`), existing `uplink_recovery`, host C tests under `tests/host/`.

**Spec:** `docs/superpowers/specs/2026-11-29-field-lte-gnss-recovery-design.md`

## Global Constraints

- Uplink silence: soft reset at **15 min**, ESP reboot at **30 min**.
- GNSS no-fix: session restart at **15 min**, soft reset at **30 min**, ESP reboot at **45 min**.
- CME **505** → immediate session restart; CME **516** → wait (no per-poll `QGPSEND`).
- Shared soft-reset cooldown across both ladders: **30 min**.
- Deny soft reset and ESP reboot while OTA busy / `s_suspend_bg_at`.
- Soft-reset attempt (OK or fail) consumes attempt and starts cooldown.
- Do not change QHTTP, OTA download logic, or uplink envelope/batch schemas.
- Before editing symbols: run `gitnexus_impact` (repo `ELM327_esp`); warn on HIGH/CRITICAL.
- After first-party code edits: Aikido scan when available.
- Ship with `firmware_v2/master/VERSION` = `1.0.42`.

## File map

| File | Role |
|------|------|
| `firmware_v2/master/components/lte/include/lte_recovery_gate.h` | Shared gate API |
| `firmware_v2/master/components/lte/lte_recovery_gate.c` | Cooldown + OTA deny logic |
| `firmware_v2/master/components/lte/include/gnss_recovery.h` | Pure GNSS ladder evaluate API |
| `firmware_v2/master/components/lte/gnss_recovery.c` | No-fix timers → action |
| `firmware_v2/master/components/lte/lte.c` | Wire GNSS ladder + gate in `gps_task`; discard draft timings |
| `firmware_v2/master/components/lte/CMakeLists.txt` | Add new `.c` sources |
| `firmware_v2/master/components/lte/Kconfig` | GNSS no-fix + gate cooldown mins |
| `firmware_v2/master/components/uplink/Kconfig` | Defaults 15 / 30 |
| `firmware_v2/master/sdkconfig.defaults` | `CONFIG_UPLINK_RECOVERY_*` 15 / 30 |
| `firmware_v2/master/components/uplink/uplink.c` | `recovery_task` consults gate before soft/reboot |
| `firmware_v2/master/VERSION` | `1.0.42` |
| `tests/host/test_lte_recovery_gate_v2.c` | Gate unit tests |
| `tests/host/test_gnss_recovery_v2.c` | GNSS ladder unit tests |
| `tests/host/test_uplink_recovery_v2.c` | Retarget assertions to 15 / 30 |
| `tests/host/CMakeLists.txt` | Register new host binaries |

---

### Task 1: Shared `lte_recovery_gate` (TDD)

**Files:**
- Create: `firmware_v2/master/components/lte/include/lte_recovery_gate.h`
- Create: `firmware_v2/master/components/lte/lte_recovery_gate.c`
- Create: `tests/host/test_lte_recovery_gate_v2.c`
- Modify: `tests/host/CMakeLists.txt`
- Modify: `firmware_v2/master/components/lte/CMakeLists.txt`

**Interfaces:**
- Produces:
  - `typedef enum { LTE_RECOVERY_GATE_DENY = 0, LTE_RECOVERY_GATE_ALLOW } lte_recovery_gate_result_t;`
  - `typedef enum { LTE_RECOVERY_REQ_SOFT_RESET = 1, LTE_RECOVERY_REQ_ESP_REBOOT } lte_recovery_request_t;`
  - `typedef struct { uint64_t last_soft_reset_ms; uint64_t soft_reset_cooldown_ms; } lte_recovery_gate_t;`
  - `void lte_recovery_gate_init(lte_recovery_gate_t *g, uint64_t soft_reset_cooldown_ms);`
  - `lte_recovery_gate_result_t lte_recovery_gate_evaluate(const lte_recovery_gate_t *g, lte_recovery_request_t req, uint64_t now_ms, bool ota_busy);`
  - `void lte_recovery_gate_note_soft_reset(lte_recovery_gate_t *g, uint64_t now_ms);`
- Consumes: nothing (pure C, no ESP headers)

- [ ] **Step 1: Write failing host test**

Create `tests/host/test_lte_recovery_gate_v2.c`:

```c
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

    if (fails) { printf("%d failures\n", fails); return 1; }
    printf("ok\n");
    return 0;
}
```

- [ ] **Step 2: Register host binary in `tests/host/CMakeLists.txt`**

```cmake
add_executable(test_lte_recovery_gate_v2
    test_lte_recovery_gate_v2.c
    ${V2_MASTER}/components/lte/lte_recovery_gate.c
)
target_include_directories(test_lte_recovery_gate_v2 PRIVATE
    ${V2_MASTER}/components/lte/include
)
add_test(NAME test_lte_recovery_gate_v2 COMMAND test_lte_recovery_gate_v2)
```

- [ ] **Step 3: Run test — expect link/compile FAIL**

```bash
cmake -S tests/host -B build-host-tests && cmake --build build-host-tests --target test_lte_recovery_gate_v2
```

Expected: missing `lte_recovery_gate.c` / header.

- [ ] **Step 4: Implement gate**

`lte_recovery_gate.h` + `lte_recovery_gate.c`:

```c
void lte_recovery_gate_init(lte_recovery_gate_t *g, uint64_t soft_reset_cooldown_ms)
{
    if (g == NULL) return;
    g->last_soft_reset_ms = 0;
    g->soft_reset_cooldown_ms = soft_reset_cooldown_ms;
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
        if (g->last_soft_reset_ms != 0 && now_ms >= g->last_soft_reset_ms &&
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

void lte_recovery_gate_note_soft_reset(lte_recovery_gate_t *g, uint64_t now_ms)
{
    if (g == NULL) return;
    g->last_soft_reset_ms = now_ms;
}
```

Add `lte_recovery_gate.c` to `firmware_v2/master/components/lte/CMakeLists.txt` `SRCS`.

- [ ] **Step 5: Run test — expect PASS**

```bash
cmake --build build-host-tests --target test_lte_recovery_gate_v2 && ./build-host-tests/test_lte_recovery_gate_v2
```

Expected: `ok`

- [ ] **Step 6: Commit**

```bash
git add firmware_v2/master/components/lte/include/lte_recovery_gate.h \
        firmware_v2/master/components/lte/lte_recovery_gate.c \
        firmware_v2/master/components/lte/CMakeLists.txt \
        tests/host/test_lte_recovery_gate_v2.c tests/host/CMakeLists.txt
git commit -m "$(cat <<'EOF'
feat(lte): add shared recovery gate for soft-reset cooldown

EOF
)"
```

---

### Task 2: Pure `gnss_recovery` ladder (TDD)

**Files:**
- Create: `firmware_v2/master/components/lte/include/gnss_recovery.h`
- Create: `firmware_v2/master/components/lte/gnss_recovery.c`
- Create: `tests/host/test_gnss_recovery_v2.c`
- Modify: `tests/host/CMakeLists.txt`
- Modify: `firmware_v2/master/components/lte/CMakeLists.txt`

**Interfaces:**
- Produces:
  - `typedef enum { GNSS_RECOVERY_NONE=0, GNSS_RECOVERY_SESSION_RESTART, GNSS_RECOVERY_SOFT_RESET, GNSS_RECOVERY_ESP_REBOOT } gnss_recovery_action_t;`
  - `typedef struct { uint64_t nofix_since_ms; bool session_restart_done; bool soft_reset_done; } gnss_recovery_state_t;`
  - `void gnss_recovery_init(gnss_recovery_state_t *st);`
  - `void gnss_recovery_note_fix(gnss_recovery_state_t *st);`
  - `void gnss_recovery_note_nofix(gnss_recovery_state_t *st, uint64_t now_ms);` — starts timer if `nofix_since_ms==0`
  - `gnss_recovery_action_t gnss_recovery_evaluate(const gnss_recovery_state_t *st, uint64_t now_ms, uint64_t session_after_ms, uint64_t soft_after_ms, uint64_t reboot_after_ms);`
  - `void gnss_recovery_note_session_restart(gnss_recovery_state_t *st);`
  - `void gnss_recovery_note_soft_reset(gnss_recovery_state_t *st, uint64_t now_ms);` — sets `soft_reset_done`, clears `session_restart_done`, sets `nofix_since_ms=now_ms` (fresh acquire window)
- Consumes: nothing
- Note: CME 505 immediate restart stays in `gps_task` (not this evaluate)

- [ ] **Step 1: Write failing host test**

```c
#include <stdio.h>
#include "gnss_recovery.h"

static int fails;
static void expect_true(int cond, const char *msg)
{
    if (!cond) { printf("FAIL: %s\n", msg); fails++; }
}
#define MIN_MS(m) ((uint64_t)(m) * 60ULL * 1000ULL)

int main(void)
{
    const uint64_t sess = MIN_MS(15), soft = MIN_MS(30), reboot = MIN_MS(45);
    gnss_recovery_state_t st;
    gnss_recovery_init(&st);

    expect_true(gnss_recovery_evaluate(&st, 1000, sess, soft, reboot) == GNSS_RECOVERY_NONE,
                "no nofix yet");

    gnss_recovery_note_nofix(&st, 1000);
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(14), sess, soft, reboot) ==
                    GNSS_RECOVERY_NONE,
                "14m still wait");
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(15), sess, soft, reboot) ==
                    GNSS_RECOVERY_SESSION_RESTART,
                "15m session restart");

    gnss_recovery_note_session_restart(&st);
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(29), sess, soft, reboot) ==
                    GNSS_RECOVERY_NONE,
                "no soft before 30m");
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(30), sess, soft, reboot) ==
                    GNSS_RECOVERY_SOFT_RESET,
                "30m soft reset");

    gnss_recovery_note_soft_reset(&st, 1000 + MIN_MS(30));
    expect_true(st.session_restart_done == false, "soft clears session_restart_done");
    /* After soft, nofix_since resets; mid acquire may request another light session restart. */
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(30) + MIN_MS(15), sess, soft, reboot) ==
                    GNSS_RECOVERY_SESSION_RESTART,
                "15m after soft may session-restart again");
    gnss_recovery_note_session_restart(&st);
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(30) + MIN_MS(44), sess, soft, reboot) ==
                    GNSS_RECOVERY_NONE,
                "no reboot before 45m from post-soft nofix_since");
    expect_true(gnss_recovery_evaluate(&st, 1000 + MIN_MS(30) + MIN_MS(45), sess, soft, reboot) ==
                    GNSS_RECOVERY_ESP_REBOOT,
                "reboot 45m after soft-reset acquire window start");

    gnss_recovery_note_fix(&st);
    expect_true(st.nofix_since_ms == 0 && !st.soft_reset_done, "fix clears outage");

    if (fails) { printf("%d failures\n", fails); return 1; }
    printf("ok\n");
    return 0;
}
```

**Evaluate rules (implement exactly):**
1. If `nofix_since_ms == 0` → `NONE`
2. Else `nofix_ms = now - nofix_since`
3. If `soft_reset_done && nofix_ms >= reboot_after` → `ESP_REBOOT`  
   (check reboot before session so a pending light restart cannot starve reboot)
4. Else if `!session_restart_done && nofix_ms >= session_after` → `SESSION_RESTART`
5. Else if `session_restart_done && !soft_reset_done && nofix_ms >= soft_after` → `SOFT_RESET`
6. Else `NONE`

After `note_soft_reset(now)`: `soft_reset_done=true`, `session_restart_done=false`, `nofix_since_ms=now`.

- [ ] **Step 2: Register host test + add `gnss_recovery.c` to LTE `SRCS`**

- [ ] **Step 3: Run — expect FAIL, then implement, then PASS**

```bash
cmake --build build-host-tests --target test_gnss_recovery_v2 && ./build-host-tests/test_gnss_recovery_v2
```

- [ ] **Step 4: Commit**

```bash
git commit -m "$(cat <<'EOF'
feat(lte): add gnss no-fix recovery evaluate helper

EOF
)"
```

---

### Task 3: Retune uplink silence to 15/30 + wire gate

**Files:**
- Modify: `firmware_v2/master/components/uplink/Kconfig` (defaults 15 / 30)
- Modify: `firmware_v2/master/sdkconfig.defaults`
- Modify: `firmware_v2/master/components/uplink/uplink.c` (`recovery_task`)
- Modify: `tests/host/test_uplink_recovery_v2.c` (use 15/30 in assertions)
- Modify: `firmware_v2/master/components/uplink/uplink.c` fallbacks `#ifndef CONFIG_UPLINK_RECOVERY_SOFT_RESET_MIN` → 15, reboot → 30

**Interfaces:**
- Consumes: `lte_recovery_gate_*` from Task 1
- Produces: uplink soft/reboot only when gate allows; on allow soft → `lte_recovery_gate_note_soft_reset` **and** `uplink_recovery_note_soft_reset`

- [ ] **Step 1: Update host test thresholds to 15/30**

In `test_uplink_recovery_v2.c`, set `soft_ms = MIN_MS(15)`, `reboot_ms = MIN_MS(30)` and rename assertion strings (10→15, 20→30). Keep grace-window behavior unchanged.

- [ ] **Step 2: Run host test with old defaults still in product — test should still pass** (pure evaluate uses passed-in thresholds)

```bash
cmake --build build-host-tests --target test_uplink_recovery_v2 && ./build-host-tests/test_uplink_recovery_v2
```

Expected: `ok`

- [ ] **Step 3: Change Kconfig + sdkconfig.defaults**

```
default 15  # UPLINK_RECOVERY_SOFT_RESET_MIN
default 30  # UPLINK_RECOVERY_REBOOT_MIN
CONFIG_UPLINK_RECOVERY_SOFT_RESET_MIN=15
CONFIG_UPLINK_RECOVERY_REBOOT_MIN=30
```

Update `#ifndef` fallbacks in `uplink.c` to 15 and 30.

- [ ] **Step 4: Add process-wide gate state in `uplink.c`**

Near `s_rec`:

```c
#include "lte_recovery_gate.h"
static lte_recovery_gate_t s_gate;
```

In `uplink_init` (with recovery enabled):  
`lte_recovery_gate_init(&s_gate, 30ULL * 60ULL * 1000ULL);`  
(or `CONFIG_LTE_RECOVERY_SOFT_RESET_COOLDOWN_MIN` once Task 4 adds Kconfig — until then hardcode 30 min matching spec).

- [ ] **Step 5: Gate soft reset / reboot in `recovery_task`**

Replace direct actuator calls:

```c
if (act == UPLINK_RECOVERY_MODEM_SOFT_RESET) {
    if (lte_recovery_gate_evaluate(&s_gate, LTE_RECOVERY_REQ_SOFT_RESET, t_now, ota_busy) !=
        LTE_RECOVERY_GATE_ALLOW) {
        ESP_LOGW(TAG, "uplink soft reset denied by recovery gate");
        continue;
    }
    /* note uplink + gate, then lte_modem_soft_reset() — same as today */
    ...
    lte_recovery_gate_note_soft_reset(&s_gate, t_now);
    (void)lte_modem_soft_reset();
} else if (act == UPLINK_RECOVERY_ESP_REBOOT) {
    if (lte_recovery_gate_evaluate(&s_gate, LTE_RECOVERY_REQ_ESP_REBOOT, t_now, ota_busy) !=
        LTE_RECOVERY_GATE_ALLOW) {
        ESP_LOGW(TAG, "uplink ESP reboot denied by recovery gate");
        continue;
    }
    ...
    esp_restart();
}
```

**Important:** on gate DENY for soft reset, do **not** call `uplink_recovery_note_soft_reset` (so evaluate keeps requesting soft until allowed).

Ensure uplink `CMakeLists.txt` / component `REQUIRES` includes `lte` if not already (it already calls `lte_modem_soft_reset`).

- [ ] **Step 6: Commit**

```bash
git commit -m "$(cat <<'EOF'
feat(uplink): retune silence recovery 15/30 and consult shared gate

EOF
)"
```

---

### Task 4: Wire GNSS ladder into `gps_task` + Kconfig

**Files:**
- Modify: `firmware_v2/master/components/lte/Kconfig`
- Modify: `firmware_v2/master/components/lte/lte.c` (`gps_task` — replace draft)
- Optionally: `firmware_v2/master/sdkconfig.defaults` for new GNSS keys

**Interfaces:**
- Consumes: `gnss_recovery_*`, `lte_recovery_gate_*`, `gps_enable_once`, `lte_modem_soft_reset`, `esp_restart`
- Produces: field GNSS auto-recovery matching spec

- [ ] **Step 1: Add Kconfig**

Under `LTE_GPS_ENABLE`:

```
config LTE_GPS_NOFIX_SESSION_MIN
    int "Minutes of GNSS no-fix before QGPSEND+QGPS=1"
    default 15
    range 5 120

config LTE_GPS_NOFIX_SOFT_RESET_MIN
    int "Minutes of GNSS no-fix before modem soft reset"
    default 30
    range 6 180

config LTE_GPS_NOFIX_REBOOT_MIN
    int "Minutes of GNSS no-fix before ESP reboot"
    default 45
    range 10 240

config LTE_RECOVERY_SOFT_RESET_COOLDOWN_MIN
    int "Shared cooldown between modem soft resets (minutes)"
    default 30
    range 5 120
    depends on LTE_ENABLE
```

- [ ] **Step 2: Impact analysis**

```
gitnexus_impact({target: "gps_task", direction: "upstream", repo: "ELM327_esp"})
```

Expected: LOW. Warn user if HIGH/CRITICAL before editing.

- [ ] **Step 3: Replace draft `gps_task` recovery block**

Remove the uncommitted 10/15-only draft logic. Include headers:

```c
#include "gnss_recovery.h"
#include "lte_recovery_gate.h"
#include "esp_system.h"
```

Use a **file-scope** gate shared with uplink if possible. Prefer one static in `lte_recovery_gate.c`:

```c
/* In lte_recovery_gate.c */
static lte_recovery_gate_t s_shared_gate;
lte_recovery_gate_t *lte_recovery_gate_shared(void);
void lte_recovery_gate_shared_init(uint64_t cooldown_ms);
```

Call `lte_recovery_gate_shared_init` once from `lte` bring-up / first GPS start **and** from `uplink_init` (idempotent init). Both ladders must share the same `last_soft_reset_ms`.

Refactor Task 3 to use `lte_recovery_gate_shared()` instead of a private `s_gate` in uplink — do this in the same commit if Task 3 already landed with a private gate.

`gps_task` loop sketch:

```c
gnss_recovery_state_t gr;
gnss_recovery_init(&gr);
const uint64_t sess_ms = (uint64_t)CONFIG_LTE_GPS_NOFIX_SESSION_MIN * 60ULL * 1000ULL;
const uint64_t soft_ms = (uint64_t)CONFIG_LTE_GPS_NOFIX_SOFT_RESET_MIN * 60ULL * 1000ULL;
const uint64_t reboot_ms = (uint64_t)CONFIG_LTE_GPS_NOFIX_REBOOT_MIN * 60ULL * 1000ULL;

for (;;) {
    while (s_suspend_bg_at) { vTaskDelay(...); }
    /* existing need_reenable / enable path */

    bool got_fix = false;
    if (at_transact("AT+QGPSLOC=2", ...) == ESP_OK) {
        if (parse_qgpsloc(...)) {
            got_fix = true;
            /* update cache as today */
        } else if (strstr(resp, "505") != NULL) {
            ESP_LOGW(TAG, "GNSS session inactive; re-enabling");
            gps_enabled = gps_enable_once(...);
        }
        /* 516: wait */
    }

    uint64_t now = esp_timer_get_time() / 1000;
    if (got_fix) {
        gnss_recovery_note_fix(&gr);
    } else {
        gnss_recovery_note_nofix(&gr, now);
        gnss_recovery_action_t gact =
            gnss_recovery_evaluate(&gr, now, sess_ms, soft_ms, reboot_ms);
        bool ota_busy = s_suspend_bg_at; /* UART owned; treat as busy */
        if (gact == GNSS_RECOVERY_SESSION_RESTART) {
            ESP_LOGW(TAG, "GNSS no fix — session restart");
            gps_enabled = gps_enable_once(...);
            gnss_recovery_note_session_restart(&gr);
        } else if (gact == GNSS_RECOVERY_SOFT_RESET) {
            lte_recovery_gate_t *gate = lte_recovery_gate_shared();
            if (lte_recovery_gate_evaluate(gate, LTE_RECOVERY_REQ_SOFT_RESET, now, ota_busy) ==
                LTE_RECOVERY_GATE_ALLOW) {
                ESP_LOGW(TAG, "GNSS no fix — modem soft reset");
                lte_recovery_gate_note_soft_reset(gate, now);
                gnss_recovery_note_soft_reset(&gr, now);
                gps_enabled = false;
                (void)lte_modem_soft_reset();
            }
        } else if (gact == GNSS_RECOVERY_ESP_REBOOT) {
            lte_recovery_gate_t *gate = lte_recovery_gate_shared();
            if (lte_recovery_gate_evaluate(gate, LTE_RECOVERY_REQ_ESP_REBOOT, now, ota_busy) ==
                LTE_RECOVERY_GATE_ALLOW) {
                ESP_LOGE(TAG, "GNSS no fix — rebooting ESP");
                vTaskDelay(pdMS_TO_TICKS(300));
                esp_restart();
            }
        }
    }
    time_maintain_cclk();
    vTaskDelay(pdMS_TO_TICKS(CONFIG_LTE_GPS_REFRESH_S * 1000));
}
```

- [ ] **Step 4: Build firmware (optional if IDF env present)**

```bash
# from repo root / usual CI path
./tools/ci/build_firmware.sh
```

Expected: compile success.

- [ ] **Step 5: Commit**

```bash
git commit -m "$(cat <<'EOF'
feat(lte): wire GNSS no-fix ladder through shared recovery gate

EOF
)"
```

---

### Task 5: VERSION bump + verify host suite

**Files:**
- Modify: `firmware_v2/master/VERSION` → `1.0.42`

- [ ] **Step 1: Set VERSION to `1.0.42`**

- [ ] **Step 2: Run full host test suite**

```bash
cmake -S tests/host -B build-host-tests
cmake --build build-host-tests
ctest --test-dir build-host-tests --output-on-failure
```

Expected: all tests PASS (including new gate + gnss + updated uplink recovery).

- [ ] **Step 3: Aikido scan** modified first-party paths when MCP auth available.

- [ ] **Step 4: Commit**

```bash
git commit -m "$(cat <<'EOF'
chore: bump firmware to 1.0.42 for field recovery release

EOF
)"
```

---

### Task 6: Field soak checklist (manual)

**Files:** none (manual)

- [ ] **Step 1: Flash 1.0.42** to balcony/test board; confirm GPS fix outdoors once.

- [ ] **Step 2: Induce no-fix** (cover antenna / indoor). Confirm logs:
  - ~15 min: `GNSS no fix — session restart`
  - ~30 min: `GNSS no fix — modem soft reset` (and uplink still OK / OTA still works beforehand)
  - ~45 min: `GNSS no fix — rebooting ESP` if still no fix

- [ ] **Step 3: During OTA download**, confirm gate denies soft/reboot (log `denied by recovery gate` / no CFUN mid-OTA).

- [ ] **Step 4: Telemetry silence** (block server or APN) — confirm soft ~15 / reboot ~30 still work, and a GNSS soft within 30 min blocks a second soft via gate.

---

## Spec coverage (self-review)

| Spec requirement | Task |
|------------------|------|
| Uplink 15 / 30 | Task 3 |
| GNSS 15 / 30 / 45 | Tasks 2, 4 |
| 505 immediate / 516 wait | Task 4 |
| Shared 30 min soft cooldown | Tasks 1, 3, 4 |
| OTA deny heavy actions | Tasks 1, 3, 4 |
| ESP reboot after soft | Tasks 2–4 |
| Indoor still runs ladder | Task 4 (no sky exception code) |
| No QHTTP/OTA/envelope changes | All tasks avoid those files |
| Revise draft timings | Task 4 |
| Host tests | Tasks 1–3, 5 |
| VERSION 1.0.42 | Task 5 |
| Field soak | Task 6 |

## Placeholder scan

No TBD/TODO left in task steps. Shared gate must be **process-global** (`lte_recovery_gate_shared`) so uplink and GNSS share cooldown — if Task 3 lands a private uplink gate first, Task 4 must merge them before release.
