# `qnx-aegis` Architecture & QNX OS 8.0 Design Notes

> **Timing Caveat:** All QNX QEMU latency figures are **Grade C — QEMU Emulated** (relative software-emulation measurements only).

---

## 1. Tri-Tier Trust Isolation & IPC Topology

**QNX-Aegis** isolates untrusted multimodal VLM reasoning from language-immune perception and hard real-time deterministic actuation at the QNX OS 8.0 microkernel boundary:

- **Tier 0 — Hard-RT Safety Gate (`/dev/aegis_gate`, `aegis_gate`):**
  - Runs on dedicated **RT Core 0** (`ThreadCtl(_NTO_TCTL_RUNMASK)`) at **`SCHED_FIFO` priority 50** with `mlockall(MCL_CURRENT | MCL_FUTURE)`.
  - Dedicated 100 Hz `PULSE_TICK_100HZ` thread (`timer_create(CLOCK_MONOTONIC)` + `SIGEV_PULSE_INIT` + `MsgReceivePulse`) decoupled from `devctl()` ingress via an atomic double-buffer (zero `malloc`/`free` in the hot loop).
  - Channel created with `_NTO_CHF_DISCONNECT | _NTO_CHF_COID_DISCONNECT` for instant `_PULSE_CODE_DISCONNECT` fallback if `vlm_advisor` crashes or is `SIGKILL`ed.
  - Executes `aegis_eval_tick()` (`libaegis_core`), zero-malloc `jsmn_validator.c`, ISO 10218 SSM / Automotive RSS / Medical Interlock invariants, Cross-Modal Contradiction Firewall, and `slog2_register()` / `slog2f()` security logging.

- **Tier 1 — Language-Immune Reflex & Plant (`sys1_reflex` + `/dev/plant_sim`):**
  - Runs on **Core 1** at **`SCHED_FIFO` priority 40 / 38**.
  - `sim_plant` (`/dev/plant_sim`) updates 100 Hz kinematics and writes 320×240 RGB888 frames to triple-buffered `/dev/shmem/aegis_frame_ring`.
  - `sys1_reflex` maps `/dev/shmem/aegis_frame_ring` `PROT_READ` only (zero OCR/text parsing), runs `laya::Decider` (`qnx-decision-inference` + `ort_c_worker` + `onnxruntime 1.24.4-r0` APK), and sends `sys1_telemetry_t` via `DCMD_AEGIS_SYS1_UPDATE`.

- **Tier 2 — Isolated Multimodal VLM (`vlm_advisor` + `aegis_agent`):**
  - `vlm_advisor` drops privileges at startup via `procmgr_ability()` (`PROCMGR_AID_PRIORITY`, `PROCMGR_AID_MEM_LOCK`, `PROCMGR_AID_PATHSPACE`, `PROCMGR_AID_IO` denied) and pins itself to **AI Cores 2..(N-1)** (`aegis_pin_ai_cores()`) at **`SCHED_RR` priority 10**.
  - Wraps `vlm::FrameQueue` + `vlm::VlmPipeline` (`qnx-vlm-pipeline`) to encode RGB frames into 24-bit BMP + Base64 and query out-of-process `llama-server --mmproj` (`llama.cpp 0.0.9006-r1` QNX APK) over `127.0.0.1:8080`, submitting `vlm_proposal_msg_t` via `DCMD_AEGIS_VLM_PROPOSAL`.
  - `aegis_agent` composes an `L2` YAML supervisor (`aegis-supervisor.yaml`) + `L0` sub-agent (`sys1-diag.yaml`) via `qnx-agent-runtime` (`AgentRunner`, `ToolBroker`, `ActuationChecker`).

- **Black-Box Flight Recorder & Counterfactual Engine (`/dev/aegis_recorder`, `aegis_recorderd`):**
  - Runs on **Core 1** (`SCHED_FIFO` priority 30 collector / 15 WebSocket).
  - Drains `/dev/shmem/aegis_rec_ring` (4096-slot lock-free SPSC ring), computes SHA-256 chain hashes (`aegis_record_finalize_hash()`), persists 512-byte `.aegis` records, runs deterministic Counterfactual Replay (`DCMD_AEGIS_START_REPLAY` calling the exact same `aegis_eval_tick()`), and serves live 20 Hz telemetry over RFC 6455 WebSocket (`:9090`) to the React + Three.js 3D Forensic Console (`ui/`).

---

## 2. Ecosystem Composition

| Sibling Repository | Consumed Targets | Role in `qnx-aegis` |
|---|---|---|
| [`qnx-decision-inference`](https://github.com/KhyatiNinad/qnx-decision-inference) | `ladecide`, `ort_c_worker` | Calibrated ONNX risk scoring (`risk_model.onnx`) & Laya 421M FP16 typed triage |
| [`qnx-vlm-pipeline`](https://github.com/KhyatiNinad/qnx-vlm-pipeline) | `vlm_core` (`FrameQueue`, `VlmPipeline`) | Bounded frame queue & out-of-process `llama-server --mmproj` HTTP/1.1 bridge |
| [`qnx-agent-runtime`](https://github.com/KhyatiNinad/qnx-agent-runtime) | `agentd_lib`, `agent_gwd_lib`, `actuard_lib` | Composable YAML supervisor/sub-agent, HMAC approval gate, and actuation bounds |
| [`qnx-agentic-kit`](https://github.com/KhyatiNinad/qnx-agentic-kit) | Engineering Harness (`qak`, `qnx_rt_lint`) | R01–R09 real-time linting, QNX 8.0 API grounding, and QEMU target verification |

---

> **Trademark Notice:** `"QNX"` is a descriptive term only. This project is not affiliated with, sponsored by, or endorsed by BlackBerry Limited or QNX Software Systems.
