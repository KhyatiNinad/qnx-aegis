# Developer Guide — QNX-Aegis (`qnx-aegis`)

> **Target:** QNX OS 8.0 (`qcc`/`q++`, C11 + C++17) & Linux/WSL2 Host (`gcc`/`g++`)

---

## 1. Pure C11 Safety Core (`libaegis_core`)

`libaegis_core` is zero-allocation, side-effect-free C11 shared identically between live Tier 0 (`/dev/aegis_gate`) and server-side Counterfactual Replay (`/dev/aegis_recorder`):

| File | Key Symbols | Responsibility |
|---|---|---|
| [`common/include/aegis_ipc.h`](../common/include/aegis_ipc.h) | `sys1_telemetry_t`, `vlm_proposal_msg_t`, `gate_verdict_t`, `DCMD_AEGIS_*` | IPC structs, QNX pulse codes, and `_DCMD_MISC` `devctl()` macros |
| [`common/include/aegis_policy.h`](../common/include/aegis_policy.h) | `aegis_policy_cfg_t`, `aegis_eval_tick()`, `aegis_policy_parse_json()` | Declarative Policy Cartridge config & deterministic 100 Hz tick evaluator |
| [`common/include/aegis_record.h`](../common/include/aegis_record.h) | `aegis_record_t` (512B `_Static_assert`), `aegis_record_verify_chain()`, `aegis_run_counterfactual()` | Tamper-evident SHA-256 flight records & counterfactual simulation |
| [`common/include/aegis_shm.h`](../common/include/aegis_shm.h) | `aegis_frame_ring_t`, `aegis_rec_ring_t`, `aegis_pin_single_core()`, `aegis_pin_ai_cores()` | `/dev/shmem` rings & dynamic `_syspage_ptr->num_cpu` core masking |
| [`common/src/jsmn_validator.c`](../common/src/jsmn_validator.c) | `aegis_validate_vlm_json()` | Zero-malloc JSON parser rejecting `NaN`/`Inf`, missing keys, unknown enums |
| [`common/src/sha256.c`](../common/src/sha256.c) | `aegis_sha256()` | Zero-dependency FIPS 180-4 SHA-256 |

---

## 2. Authoring a Domain Policy Cartridge

Policy Cartridges live in `qnx_runtime/configs/cartridges/*.json` and can be hot-swapped at runtime via `DCMD_AEGIS_LOAD_CARTRIDGE`:

```json
{
  "domain_id": 1,
  "name": "robotics_iso10218",
  "max_vel_mps": 1.5,
  "max_decel_mps2": 3.0,
  "reaction_time_s": 0.05,
  "min_sep_margin_m": 0.40,
  "estop_radius_m": 0.45,
  "cross_modal_dist_m": 2.0,
  "max_vlm_staleness_ms": 5000,
  "quarantine_ticks": 500,
  "max_dose_mg_per_kg": 0.0,
  "critical_hr_high_bpm": 0.0,
  "critical_spo2_low_pct": 0.0
}
```

- `domain_id`: `1` (`DOMAIN_ROBOTICS_ISO10218`), `2` (`DOMAIN_AUTOMOTIVE_RSS`), `3` (`DOMAIN_MEDICAL_INTERLOCK`).

---

## 3. Composable YAML Agents (`aegis_agent`)

`qnx_runtime/configs/agents/` defines an `L2` supervisor (`aegis-supervisor.yaml`) that delegates read-only Tier 1 inspection to an `L0` sub-agent (`sys1-diag.yaml`) before invoking guarded tools (`propose_cobot_motion`, `hot_swap_cartridge`) through `aegis-agent-policy.yaml`:

```bash
# Host or QNX target:
./aegis_agent \
  --agent qnx_runtime/configs/agents/aegis-supervisor.yaml \
  --policy qnx_runtime/configs/agents/aegis-agent-policy.yaml \
  --demo
```

---

## 4. 3D Forensic Console (`ui/`) & QNX WebSocket Wiring

![QNX-Aegis 3D Forensic UI, WebSocket Bridge, and QNX Daemon/Agent Flow](assets/aegis-ui-agent-flow.svg)

The React + Three.js console (`ui/`, `http://127.0.0.1:5173`) connects to QNX OS 8.0 via [`useQnxBridge.ts`](../ui/src/hooks/useQnxBridge.ts) over a single WebSocket (`ws://127.0.0.1:9090`):

- **Live QNX QEMU mode:** `aegis_recorderd` serves `:9090` directly inside QNX (forwarded via QEMU `-netdev user,...,hostfwd=tcp::9090-:9090` or `ssh -L 9090:127.0.0.1:9090`).
  - **Downstream (20 Hz):** `aegis_gate` pushes 512-byte records to `/dev/shmem/aegis_rec_ring`; `aegis_recorderd` SHA-256 chains them and broadcasts `LIVE_TICK` JSON (`gate_latency_us`, `sys1`, `vlm`, `verdict`, `hash_prefix`, `committed_joints`, `ghost_joints`).
  - **Upstream (UI → QNX):**
    - `INJECT_SCENARIO` (`normal` / `spill` / `intrusion` / `prompt_inj`) → `aegis_recorderd` forwards to `sim_plant` on `127.0.0.1:9091`, updating `/dev/shmem/aegis_frame_ring` for `sys1_reflex` and `vlm_advisor`.
    - `LOAD_CARTRIDGE` (`robotics` / `automotive` / `medical`) → `aegis_recorderd` issues `devctl(DCMD_AEGIS_LOAD_CARTRIDGE)` to `/dev/aegis_gate`.
    - `VERIFY_CHAIN` → runs `aegis_record_verify_chain()` and returns `VERIFY_RESULT`.
    - `RUN_COUNTERFACTUAL` → runs `aegis_run_counterfactual()` (`aegis_eval_tick()`) and returns `COUNTERFACTUAL_RESULT`.
- **Offline UI preview mode (without QEMU):** Run `python3 scripts/aegis_bridge.py --offline-mock --port 9090` on the host alongside `cd ui && npm run dev`.

---

## 5. Real-Time Lint & Build Hygiene

All QNX C services (`aegis_gate.c`, `aegis_recorderd.c`, `sim_plant.c`, `aegis_core.c`, `jsmn_validator.c`, `sha256.c`) must pass:
- `-Wall -Wextra -Werror -Wpedantic` on `qcc 12.2.0` (`cmake --preset qnx-x86_64`)
- `qnx_rt_lint` Rules `R01–R09` with `0` findings (`clean: true`)
- `ctest --test-dir build-asan` (`AddressSanitizer` + `UBSan`) on host

---

> **Trademark Notice:** `"QNX"` is a descriptive term only. This project is not affiliated with, sponsored by, or endorsed by BlackBerry Limited or QNX Software Systems.
