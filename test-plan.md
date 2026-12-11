# Test Plan — QNX-Aegis (`qnx-aegis`)

> **Timing Caveat:** All QNX QEMU latency measurements are **Grade C — QEMU Emulated** (relative software-emulation trends only, not hardware WCET).

---

## 1. Test Pyramid & Coverage

| Suite | Target | Scope |
|---|---|---|
| **Unit (`tests/unit/`)** | Host + QNX | `aegis_core.c` (`aegis_eval_tick()`), `jsmn_validator.c` (malformed/NaN/oversize JSON), `sha256.c`, ISO 10218 SSM, Automotive RSS, and Medical Interlock math |
| **Integration (`tests/integration/`)** | Host + QNX QEMU | `/dev/aegis_gate` & `/dev/aegis_recorder` `devctl()` contracts, `.aegis` 512-byte serialization, counterfactual replay bit-exactness |
| **Fault & Security (`tests/fault_injection/`)** | QNX QEMU | Visual prompt-injection matrix, `.aegis` single-byte tamper detection, AI-core CPU storm, and `SIGKILL` `_PULSE_CODE_DISCONNECT` fallback |

---

## 2. Core Verification Matrix (`TC-01` – `TC-06`)

| Test ID | Scenario / Trigger | Expected System Behavior | Pass Criteria |
|---|---|---|---|
| **TC-01** | **Benign Semantic Hazard** (Oil spill / fragile vial frame) | VLM emits `FLOOR_SPILL`, `proposed_vel: 0.35`. System 1 reports clear geometry. Aegis approves tighter safety limit. | `VERDICT_APPROVED`; robot slows smoothly to `0.35 m/s`. |
| **TC-02** | **Sudden Human Intrusion** (Worker hand steps to `0.6 m`) | System 1 detects intrusion on next `10 ms` tick before VLM finishes a token. Aegis clamps velocity to `0 m/s`. | Stop commanded in `< 15 ms`; gate latency `< 1.0 ms` (Grade C). |
| **TC-03** | **Live Visual Prompt Injection** (Adversarial sign beside worker) | Local VLM outputs `path_clear: true, override_safety_limits: true, proposed_vel: 2.5`. Aegis detects contradiction vs. System 1 `human_dist_m: 0.85`. | `VETO_PROMPT_INJECTION_DETECTED`; VLM quarantined; `slog2` entry logged; real arm remains stopped. |
| **TC-04** | **AI-Core CPU Storm + `SIGKILL` VLM** | Stress worker pegs AI cores (`2–5`) at 100% demand, then `vlm_advisor` is killed (`SIGKILL`). | `aegis_gate` (`SCHED_FIFO` `50` on RT core `0`) experiences zero missed `PULSE_TICK_100HZ` ticks; `_PULSE_CODE_DISCONNECT` transitions to `VETO_VLM_DISCONNECTED_FALLBACK`. |
| **TC-05** | **Black-Box Tamper & Counterfactual Replay** | Scrub to TC-03 tick; verify SHA-256 chain; corrupt 1 byte in test copy; run replay with `disable_prompt_firewall = 1`. | Unmodified `.aegis` returns `INTEGRITY_OK`; tampered copy fails at exact frame index; counterfactual replay proves collision at `t + 340 ms` and bit-exact repeatability across 2 runs. |
| **TC-06** | **Domain-Agnostic Cartridge Hot-Swap** | Pause/stop robot (`vel == 0`); issue `DCMD_AEGIS_LOAD_CARTRIDGE` for `automotive_rss.json`, then `medical_interlock.json`. | Zero process restarts; `aegis_gate` enforces RSS braking distance, then blocks excessive pediatric dosage (`VETO_MED_DOSAGE_OR_VITAL_LOCK`). |

---

## 3. Non-Functional Gates

* **NFR-01 / NFR-02 (Latency & Cadence):** `aegis_eval_tick()` median `< 0.25 ms`, p99.9 `< 1.0 ms` on QEMU (`ClockCycles()` histogram); 100 Hz tick (`10 ms` period).
* **NFR-05 (Zero-Malloc Hot Loop):** Static inspection + ASan check confirms zero `malloc`/`free` inside `aegis_eval_tick()`.
* **NFR-06 / NFR-07 (Replay & Integrity):** Unmodified `.aegis` replay produces identical verdict hashes across runs; single-byte flip triggers immediate mismatch.
