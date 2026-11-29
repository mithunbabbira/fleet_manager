# Field LTE + GNSS auto-recovery — Design

Device: ESP32-C6 + Quectel EC200U (fleet_v2_master)  
Date: 2026-11-29  
Status: approved (brainstorm)  
Branch intent: `feat/gnss-nofix-recovery` (revise any draft to match this spec)

## Goal

Trucks recover from **LTE/telemetry silence** and **GNSS wedge** without a laptop on site.
OTA must remain safe (no heavy modem actions while OTA owns the UART).
Heavy actions must not thrash (no double soft-reset / reboot storms).

## Problem

- Quectel CME **516** = “Not fixed now” (not a crash). CME **505** = session not active.
- Balcony/field failure: **OTA/LTE OK**, GPS stuck on 516; manual `AT+CFUN=1,1` restored GNSS.
- Existing **uplink silence** recovery (soft reset → ESP reboot) does not cover GPS-only failure.
- Treating every 516 as a session fault thrashing `QGPSEND` is wrong vs Quectel docs.

## Decisions (locked)

| Topic | Choice |
|--------|--------|
| Scope | Full field recovery: uplink silence + GNSS no-fix + ESP reboot policy |
| Approach | Hybrid: two detectors + **one shared escalate gate** |
| ESP reboot | Yes, after soft reset + grace (both ladders may request it) |
| No sky / indoor | Still run full GNSS ladder (accept occasional soft reset / reboot cost) |
| Timings | Slower/safer (see policy table) |
| OTA | Skip soft reset and ESP reboot while OTA busy / `s_suspend_bg_at` |
| Out of scope | NMEA/`nsat` diagnostics, antenna hardware fixes, QHTTP/OTA download changes, envelope schema changes |

## Architecture

```text
                    ┌─────────────────────┐
  last telemetry OK │ uplink_recovery     │──request──┐
                    └─────────────────────┘           │
                                                      ▼
                    ┌─────────────────────┐   ┌──────────────────┐
  last QGPSLOC fix  │ gnss no-fix ladder  │──request──►│ lte_recovery_gate │
                    └─────────────────────┘           └────────┬─────────┘
                                                               │ allow/deny
                               ┌───────────────────────────────┼──────────────┐
                               ▼                               ▼              ▼
                        QGPSEND+QGPS=1              lte_modem_soft_reset   esp_restart
                        (GNSS only; no gate)        (shared cooldown)      (shared)
```

1. **Uplink silence detector** — existing `uplink_recovery` (retimed).
2. **GNSS no-fix detector** — in/near `gps_task` (or extracted pure evaluate helper).
3. **Shared escalate gate** — `lte_recovery_gate`: cooldown, OTA busy, “already tried this window”.
4. **Actuators** — reuse `gps_enable_once`, `lte_modem_soft_reset`, `esp_restart`.

Does **not** change: QHTTP path, OTA download logic, uplink envelope/batch schemas, CI publish rules (aside from VERSION when shipping).

## Recovery policy

### Uplink ladder

Trigger: no successful **telemetry** POST for the silence window. OTA busy → no action.

| Silence | Action |
|--------:|--------|
| 15 min | Request modem soft reset (`AT+CFUN=1,1`) once per outage |
| 30 min | Request ESP reboot (after post-soft-reset grace) |

Successful telemetry POST clears uplink outage flags.

### GNSS ladder

Trigger: continuous period with no successful `QGPSLOC` parse (no fix).

| Condition | Action |
|-----------|--------|
| CME **505** | Immediate session restart (`QGPSEND` + `QGPS=1`) |
| CME **516** | Wait — do **not** restart every poll |
| No fix ≥ **15 min** | Session restart once (`QGPSEND` + `QGPS=1`) |
| No fix ≥ **30 min** | Request soft reset via shared gate (once per outage) |
| No fix ≥ **45 min** (measured from the soft reset) | Request ESP reboot via shared gate |

**Timeline note.** A successful soft reset restarts the no-fix clock (`nofix_since_ms` is reset to the soft-reset time) and re-arms the session restart. The 45 min reboot threshold therefore counts **45 min of continued no-fix *after* the soft reset** (including the post-reset acquire window), not 45 min from the first no-fix. Worst-case ladder from outage start: ~15 min session restart → ~30 min soft reset → ~75 min ESP reboot (30 + 45). Fix at any point clears all GNSS flags.

Successful fix clears GNSS outage flags.

### Shared gate rules

- Minimum spacing between soft resets across **both** ladders (default **30 min** cooldown).
- Deny soft reset / ESP reboot while OTA owns UART (`s_suspend_bg_at` / ota busy).
- Soft-reset attempt (success or fail) consumes the attempt and starts cooldown (no thrash).
- Deny → log and wait for next evaluate tick.

## Components

| Piece | Role |
|-------|------|
| `uplink_recovery` | Silence evaluate; defaults/Kconfig → 15 / 30 min |
| `gps_task` / GNSS helper | No-fix counters; 505/516 policy; escalate requests |
| `lte_recovery_gate` (new) | Host-testable allow/deny for soft reset & ESP reboot |
| `lte_modem_soft_reset` | Existing actuator; flags GNSS re-enable |
| CLI `lte reset` | Keep manual path |
| `VERSION` | Bump when shipping (e.g. 1.0.42) |

Optional (not required for v1): surface last recovery reason in status/CLI.

## Draft on branch

Uncommitted draft on `feat/gnss-nofix-recovery` (inline 10/15 min GNSS soft reset, no ESP reboot, no shared gate) is **not** the final design. Implementation must revise it to match this spec (timings, ESP reboot at 45 min, shared gate, uplink 15/30).

## Testing

- Host tests for `lte_recovery_gate` (cooldown, OTA busy, double-request deny).
- Host tests for GNSS evaluate helper if extracted (505 vs 516; 15/30/45 thresholds).
- Update existing `test_uplink_recovery_v2.c` for 15/30 defaults.
- Field soak on balcony board: log lines at session / soft / reboot thresholds; confirm OTA mid-download is not interrupted by gate denies.

## Success criteria

- GPS-only wedge with live OTA/LTE recovers without USB laptop (session → soft → reboot ladder).
- Telemetry silence still recovers via uplink ladder.
- No back-to-back soft resets from the two ladders within cooldown.
- OTA download is not aborted by GNSS/uplink escalate while UART is suspended.
