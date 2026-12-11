# Phase-Wise Implementation Plan — QNX-Aegis (`qnx-aegis`)

> **Repository:** `https://github.com/KhyatiNinad/qnx-aegis`  
> **Source Spec:** [`../IMPLEMENTATION-PLAN-AGENT-RUNTIME-QNX-AEGIS.md`](../IMPLEMENTATION-PLAN-AGENT-RUNTIME-QNX-AEGIS.md)  
> **Timing Caveat:** All QNX QEMU measurements are **Grade C — QEMU Emulated** (relative only).

---

## 1. Architectural Corrections & QNX OS 8.0 API Hygiene

Before writing code, the draft LLD in `IMPLEMENTATION-PLAN-AGENT-RUNTIME-QNX-AEGIS.md` is updated to **strictly use current QNX OS 8.0 APIs** and **compose our existing QNX repositories** rather than re-implementing them:

| Area | Draft LLD Item | QNX 8.0 & Ecosystem Resolution |
|---|---|---|
| **VLM Inference (Tier 2)** | Custom `llama.cpp` runner in `vlm_advisor` | **Reuse `deps/qnx-vlm-pipeline`:** Use `FrameQueue`, `VlmPipeline` (24-bit BMP + Base64 + CRLF guard), and `vlm_ipc.h` talking to the official QNX `llama.cpp` (`0.0.9006-r1`) APK `llama-server --mmproj`. Never compile `llama.cpp` from source. |
| **Risk Scoring / System 1** | Custom ML glue in `sys1_reflex` | **Reuse `deps/qnx-decision-inference`:** Link `libladecide` + `ort_c_worker` (pure-C ABI isolation for `onnxruntime 1.24.4-r0` APK) when ONNX scoring/triage is enabled, alongside deterministic geometric proximity in `sys1_reflex`. |
| **Bounds & Safe-Stop Latch** | Standalone bounds logic in `aegis_gate` | **Reuse `deps/qnx-agent-runtime`:** Link `actuard` (`Checker`, `ModeMachine` `SAFE_STOP`) and `ApprovalVerifier` / `AuditLogger` patterns for Tier 0 actuation latching and signed cartridge/command verification. |
| **Resource Managers** | Generic RM boilerplate | Use modern QNX 8.0 `dispatch_create_channel(chid, DISPATCH_FLAG_NOLOCK)` / `resmgr_attach()` / `iofunc_func_init()` (`<sys/resmgr.h>`, `<sys/dispatch.h>`, `<sys/iofunc.h>`), `devctl()` (`_DCMD_MISC`), and `ChannelCreate(_NTO_CHF_FIXED_PRIORITY \| _NTO_CHF_DISCONNECT \| _NTO_CHF_COID_DISCONNECT)`. |
| **Priority Inheritance Trap** | Default `MsgReceive()` inherits client priority | When `vlm_advisor` (`SCHED_RR` prio `10`) sends `DCMD_AEGIS_VLM_PROPOSAL` to `/dev/aegis_gate` (prio `50`), default QNX IPC would temporarily drop the handler thread to prio `10`. Fix both ways: create the channel with **`_NTO_CHF_FIXED_PRIORITY`** (`0x0001u`) **and** run the 100 Hz `PULSE_TICK_100HZ` control loop on a dedicated `SCHED_FIFO` prio `50` thread on Core `0`, decoupled from `devctl()` ingress via an atomic double-buffer. |
| **Logging** | Legacy `slogf` / static `slog2c` | Use **`slog2_register()` / `slog2f()`** (`<sys/slog2.h>`) so runtime values (velocity, human distance, cartridge name) are logged to `slog2info` on every veto and cartridge swap. |
| **Clock Math** | Raw `ClockCycles()` subtraction | Use `ClockCycles()` + `SYSPAGE_ENTRY(qtime)->cycles_per_sec` with **`__uint128_t`** intermediate arithmetic (prevents 32-bit/overflow wrap bugs). |
| **CPU & Priority Isolation** | QNX 7.x Adaptive Partitioning (`aps` / `SCHED_APS_*`) | **QNX 8.0 Native RT Isolation:** `sys/sched_aps.h` and `aps` are removed/not present in QNX SDP 8.0. Use **`SCHED_FIFO`** (Tier 0 prio `50`, Tier 1 prio `40/38`) vs. **`SCHED_RR`** (Tier 2 prio `10`) paired with **dynamic `ThreadCtl(_NTO_TCTL_RUNMASK)`** in C (reading `_syspage_ptr->num_cpu` so `-smp 4` or `-smp 6` never fails with `EINVAL`: Core `0` for `aegis_gate`, Core `1` for `sys1_reflex` + `aegis_recorderd`, Cores `2..(N-1)` for `vlm_advisor`) and `on -C <cpu>` / `on -R <hex_mask>` (e.g., `on -R 0x3C` for cores `2–5`) in `init_aegis_rt.sh`. |
| **Privilege Dropping** | `setuid` + `secpol` required | Use **`procmgr_ability()`** (`<sys/procmgr.h>`) at startup inside `vlm_advisor` as primary, guaranteed enforcement on stock QNX 8.0 QEMU images, plus `mlockall(MCL_CURRENT \| MCL_FUTURE)` for `aegis_gate`. Keep `qnx_runtime/configs/aegis.secpol` as optional production IFS hardening (when `secpolpush` is active). |
| **WebSocket Bridge** | Overlapping QNX + Python WS relays | Strict boundary: **`aegis_recorderd`** serves `:9090` directly to the browser in live QNX QEMU mode; **`scripts/aegis_bridge.py`** serves **only** as the `--offline-mock` simulator for host UI preview without QEMU. |

---

## 2. Phase-Wise Implementation Plan

### Phase 0 — Repository Bootstrap & Submodule Wiring
**Goal:** Establish `entry-06-qnx-aegis` build skeleton and link sibling QNX submodules.
- **Deliverables:**
  - `CMakeLists.txt`, `CMakePresets.json` (`host-release`, `host-asan`, `qnx-x86_64`, `qnx-aarch64le`), `cmake/qnx-toolchain.cmake`.
  - Git submodules (with `AEGIS_FETCH_DEPS` fallback): `deps/qnx-decision-inference`, `deps/qnx-vlm-pipeline`, `deps/qnx-agent-runtime`.
  - `qnx_runtime/configs/proposal.gbnf`, `aegis.secpol`, and the 3 domain Policy Cartridges (`robotics_iso10218.json`, `automotive_rss.json`, `medical_interlock.json`).
- **Exit Criteria:** `cmake --preset host-release` configures cleanly with all 3 submodules resolved.

### Phase 1 — Pure C Deterministic Core (`libaegis_core`) & Host Unit Tests
**Goal:** Build and test the zero-malloc, side-effect-free safety core shared by live Tier 0 and QNX-Aegis Counterfactual Replay.
- **Deliverables:**
  - `common/include/aegis_ipc.h`, `aegis_policy.h`, `aegis_record.h` (512-byte cache-aligned `aegis_record_t`).
  - `common/src/sha256.c` (zero-dependency SHA-256), `jsmn_validator.c` (zero-malloc strict JSON schema validator rejecting `NaN`/`Inf`, missing keys, oversize payloads), `aegis_core.c` (`aegis_eval_tick()`, ISO 10218 SSM, Automotive RSS, Medical Interlock, Cross-Modal Contradiction Matrix).
  - `tests/unit/` covering `TC-01`, `TC-02`, `TC-03` logic, `TC-05` SHA-256 tamper detection, and `TC-06` cartridge math.
- **Exit Criteria:** `ctest --test-dir build-host` passes 100% under `host-asan` with zero heap allocations inside `aegis_eval_tick()`.

### Phase 2 — QNX 8.0 Resource Managers, SHM Rings & RT Isolation
**Goal:** Implement the native QNX OS 8.0 processes and IPC fabric.
- **Deliverables:**
  - `qnx_runtime/aegis_gate/`: `/dev/aegis_gate` Resource Manager (`DCMD_AEGIS_SYS1_UPDATE`, `DCMD_AEGIS_VLM_PROPOSAL`, `DCMD_AEGIS_LOAD_CARTRIDGE`), channel created with `_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT | _NTO_CHF_COID_DISCONNECT`, dedicated 100 Hz `PULSE_TICK_100HZ` `SCHED_FIFO` prio 50 thread on Core 0 decoupled via atomic double-buffer, `slog2f()` logging, `mlockall`, and `actuard` `ModeMachine` bridge.
  - `qnx_runtime/aegis_recorderd/`: `/dev/aegis_recorder` Resource Manager (`DCMD_AEGIS_START_REPLAY`), `/dev/shmem/aegis_rec_ring` SPSC drainer, `.aegis` writer & SHA-256 verifier, deterministic Counterfactual Replay worker calling `aegis_eval_tick()`, and native RFC 6455 WebSocket server (`:9090`).
  - `qnx_runtime/sim_plant/`: `/dev/plant_sim` 100 Hz deterministic Robotics/Auto/Med plant writing frames to `/dev/shmem/aegis_frame_ring` and receiving wrist-cam uplinks (`:9091`).
  - `qnx_runtime/configs/init_aegis_rt.sh` (`SCHED_FIFO`/`SCHED_RR` + `on -C` / `on -R` dynamic CPU core pinning bootstrap).
- **Exit Criteria:** Cross-compiles cleanly with `cmake --preset qnx-x86_64`; `/dev/aegis_gate`, `/dev/aegis_recorder`, `/dev/plant_sim` mount and pass `devctl()` integration tests on QNX QEMU.

### Phase 3 — Tier 1 (`sys1_reflex`) & Tier 2 (`vlm_advisor`) Integration
**Goal:** Wire real multimodal VLM (`qnx-vlm-pipeline`) and language-immune perception (`qnx-decision-inference`) into `/dev/aegis_gate`.
- **Deliverables:**
  - `qnx_runtime/sys1_reflex/`: 100 Hz language-immune geometric detector reading `/dev/shmem/aegis_frame_ring` (read-only), optionally invoking `libladecide` (`deps/qnx-decision-inference`) for calibrated risk scoring, and sending `sys1_telemetry_t` to `/dev/aegis_gate`.
  - `qnx_runtime/vlm_advisor/`: Isolated Tier 2 process (`procmgr_ability` restricted, `SCHED_RR` prio 10, pinned to AI cores `2–5`) wrapping `deps/qnx-vlm-pipeline` (`FrameQueue` + `VlmPipeline` → `llama-server --mmproj` with `--grammar proposal.gbnf`), submitting `vlm_proposal_msg_t` to `/dev/aegis_gate`.
- **Exit Criteria:** Live QNX QEMU run with `Qwen3.5-2B-UD-Q4_K_XL.gguf` + `mmproj-F16.gguf` catches a real visual prompt-injection frame in `< 1 ms` gate time (`TC-03`) and survives `SIGKILL` on `vlm_advisor` (`TC-04`).

### Phase 4 — Host 3D Forensic Console (`ui/`), Bridge & Intro/Outro Slides
**Goal:** Build the unified React + Vite + Three.js 3D workstation and presentation assets.
- **Deliverables:**
  - `ui/`: React + TypeScript + Vite + `@react-three/fiber` + `@react-three/drei` implementing `CobotArm6DOF.tsx` (solid metallic real arm + translucent red Ghost Arm), `WorkspaceActors.tsx` (movable worker hand + ISO 10218 dome + toggleable 3D adversarial sticky note), `WristCameraCapturer.tsx` (320×240 layer-isolated JPEG uplink), `TriTierInspector.tsx`, `QnxOscilloscope.tsx`, and `AegisScrubber.tsx` (SHA-256 verify + Counterfactual Replay toggle + Cartridge Hot-Swap).
  - `scripts/aegis_bridge.py`: Offline-only `--offline-mock` WebSocket simulator for host UI preview without QEMU (`aegis_recorderd` serves `:9090` directly in live QEMU mode).
  - `scripts/intro_outro_slides.html`: 1920×1080 animated HTML intro/outro deck for Scenes S1 and S7.
- **Exit Criteria:** `ui/` builds cleanly (`npm run build`) and runs end-to-end in both `--offline-mock` mode and live QNX QEMU mode (`:9090` / `:9091`).

### Phase 5 — Verification (`TC-01`–`TC-06`), Media Capture & Submission Packaging
**Goal:** Execute full verification matrix on QNX QEMU, capture 6 submission images + 2:55 demo video, and push to `https://github.com/KhyatiNinad/qnx-aegis`.
- **Deliverables:**
  - Verified logs for `TC-01` through `TC-06` and NFR latency histograms (**Grade C — QEMU Emulated**).
  - 6 screenshots/diagrams in `submissions/images/` per [`submission-images.md`](submission-images.md).
  - Final `2:55` 1080p60 demo video in `submissions/video/` per [`demo-video.md`](demo-video.md).
- **Exit Criteria:** Clean-room clone & build check passes; all submission assets complete.
