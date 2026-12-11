# Repo Layout: `qnx-aegis`

> Standalone repository target: `https://github.com/KhyatiNinad/qnx-aegis`  
> See [SHARED.md](../SHARED.md) for APK versions, model URLs, licence matrix, and git workflow.  
> See [installation-guide.md](installation-guide.md) for all build, run, and test commands.

---

## 1. Standalone Repo Layout

```text
qnx-aegis/
├── .gitignore
├── CMakeLists.txt                       # Root — builds libaegis_core + QNX services + tests
├── CMakePresets.json                    # host-release, host-asan, qnx-x86_64, qnx-aarch64le
├── LICENSE                              # Apache-2.0
├── NOTICE                               # Third-party & sibling submodule attributions
├── README.md                            # Overview, architecture, and doc index
├── cmake/
│   └── qnx-toolchain.cmake              # QNX SDP 8.0 cross-compile toolchain
├── deps/                                # Git submodules (never vendor sibling source inline)
│   ├── qnx-decision-inference/          # → github.com/KhyatiNinad/qnx-decision-inference
│   ├── qnx-vlm-pipeline/                # → github.com/KhyatiNinad/qnx-vlm-pipeline
│   └── qnx-agent-runtime/               # → github.com/KhyatiNinad/qnx-agent-runtime
├── common/
│   ├── include/
│   │   ├── aegis_ipc.h                  # Shared IPC structs, pulse codes, devctl macros
│   │   ├── aegis_policy.h               # Policy cartridge struct & domain vtable
│   │   └── aegis_record.h               # 512-byte cache-aligned SHA-256 black-box frame layout
│   └── src/
│       ├── aegis_core.c                 # Pure deterministic aegis_eval_tick() + SSM/RSS/Med
│       ├── jsmn_validator.c             # Zero-malloc strict JSON schema parser
│       └── sha256.c                     # Zero-dependency embedded SHA-256
├── qnx_runtime/
│   ├── aegis_gate/                      # Tier 0 Resource Manager (/dev/aegis_gate) + actuard bridge
│   ├── aegis_recorderd/                 # Forensics RM (/dev/aegis_recorder) + Counterfactual Replay + WS
│   ├── sys1_reflex/                     # Tier 1 language-immune perception + optional libladecide
│   ├── vlm_advisor/                     # Tier 2 isolated VLM adapter using deps/qnx-vlm-pipeline
│   ├── sim_plant/                       # 100 Hz deterministic Robotics/Auto/Med plant + /dev/plant_sim
│   └── configs/
│       ├── init_aegis_rt.sh             # QNX SCHED_FIFO/SCHED_RR + CPU core pinning bootstrap
│       ├── aegis.secpol                 # QNX procmgr_ability least-privilege policy
│       ├── proposal.gbnf                # Constrained JSON decoding grammar for llama-server
│       └── cartridges/
│           ├── robotics_iso10218.json   # Flagship Cobot/AMR SSM cartridge
│           ├── automotive_rss.json      # Hot-swap 1: ADAS Responsibility-Sensitive Safety
│           └── medical_interlock.json   # Hot-swap 2: Asymmetric clinical vitals & dosage interlock
├── ui/                                  # Host React + TypeScript + Vite + React Three Fiber 3D Console
│   ├── package.json
│   ├── vite.config.ts
│   └── src/
│       ├── types/aegis.ts
│       ├── hooks/useQnxBridge.ts
│       └── components/
│           ├── CobotArm6DOF.tsx
│           ├── WorkspaceActors.tsx
│           ├── WristCameraCapturer.tsx
│           ├── AegisCobotViewport.tsx
│           ├── TriTierInspector.tsx
│           ├── QnxOscilloscope.tsx
│           └── AegisScrubber.tsx
├── scripts/
│   ├── aegis_bridge.py                  # Offline-only --offline-mock WS simulator (live uses aegis_recorderd :9090)
│   ├── intro_outro_slides.html          # Animated 80/20 intro/outro HTML slide deck (1920x1080)
│   ├── build_qnx.sh                     # Cross-compile with qcc / CMake QNX toolchain
│   └── run_qemu.sh                      # Launch QNX 8.0 QEMU with 9090/9091 port forwarding
├── tests/
│   ├── unit/                            # aegis_core, jsmn_validator, sha256, SSM/RSS/Med math
│   ├── integration/                     # IPC, Resource Manager devctl, counterfactual replay bit-exactness
│   └── fault_injection/                 # Visual prompt injection, tamper detection, APS/disconnect pulse
├── docs/
│   ├── qnx-environment-setup.md         # WSL2 + QNX SDP 8.0 + QEMU/KVM + APK setup
│   └── assets/                          # Architecture & topology SVGs
└── submissions/
    ├── images/
    └── video/
```

---

## 2. Submodule Setup

```bash
git clone https://github.com/KhyatiNinad/qnx-aegis
cd qnx-aegis
git submodule add https://github.com/KhyatiNinad/qnx-decision-inference deps/qnx-decision-inference
git submodule add https://github.com/KhyatiNinad/qnx-vlm-pipeline       deps/qnx-vlm-pipeline
git submodule add https://github.com/KhyatiNinad/qnx-agent-runtime      deps/qnx-agent-runtime
git submodule update --init --recursive
```

All three sibling repositories are consumed via CMake `add_subdirectory` / `FetchContent` fallback (`AEGIS_FETCH_DEPS=ON`) so no sibling source code is duplicated inline.
