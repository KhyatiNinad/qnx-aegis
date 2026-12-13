# Codelab: Build & Run QNX-Aegis on QNX OS 8.0

> **Time:** ~30 minutes | **Target:** Host (Ubuntu/WSL2) & QNX OS 8.0 (`x86_64` QEMU)  
> **Timing Caveat:** All QNX QEMU latency figures are **Grade C — QEMU Emulated** (relative only).

---

## Step 1: Host Build, ASan & Unit Tests

```bash
cd /mnt/c/SKAN/qnx-harness-adapter/hackathon-entry/entry-06-qnx-aegis
cmake --preset host-release
cmake --build build-host -j
ctest --test-dir build-host --output-on-failure

# AddressSanitizer + UBSan verification
cmake --preset host-asan
cmake --build build-asan -j
ctest --test-dir build-asan --output-on-failure
```

Verify `test_aegis_core` passes **6/6** (`schema_validation`, `tc01_benign_semantic_hazard`, `tc02_sudden_human_intrusion`, `tc03_visual_prompt_injection`, `tc05_chain_tamper_and_counterfactual`, `tc06_cartridges_rss_and_medical`).

---

## Step 2: Cross-Compile for QNX OS 8.0 (`x86_64`)

```bash
source ~/qnx800/qnxsdp-env.sh
cmake --preset qnx-x86_64
cmake --build build-qnx -j
```

This builds `aegis_core`, `test_aegis_core`, `aegis_gate`, `aegis_recorderd`, `sim_plant`, `sys1_reflex`, `vlm_advisor`, and `aegis_agent` with `qcc` / `q++` (`12.2.0`).

---

## Step 3: Deploy & Run on QNX OS 8.0 QEMU

Boot your QSTI QEMU VM (with `2222`, `8080`, `9090`, `9091` forwarded), then deploy:

```bash
ssh -p 2222 qnxuser@127.0.0.1 "mkdir -p /tmp/aegis/bin /tmp/aegis/configs"
scp -P 2222 build-qnx/tests/unit/test_aegis_core build-qnx/aegis_gate build-qnx/aegis_recorderd build-qnx/sim_plant build-qnx/sys1_reflex build-qnx/vlm_advisor build-qnx/aegis_agent qnxuser@127.0.0.1:/tmp/aegis/bin/
scp -P 2222 -r qnx_runtime/configs/* qnxuser@127.0.0.1:/tmp/aegis/configs/
```

Run the automated QNX verification script:
```bash
tr -d '\r' < scripts/e2e_verify_qnx.sh | ssh -p 2222 qnxuser@127.0.0.1 sh
```

You will observe:
1. `test_aegis_core` **6/6 PASSED** natively on `QNX qnxqemu 8.0.0`.
2. `aegis_agent --demo` delegating `sys1-diag` (`L0`) and fail-closing `propose_cobot_motion` (`APPROVAL_TOKEN_MISSING`).
3. `/dev/aegis_gate`, `/dev/aegis_recorder`, and `/dev/plant_sim` mounted with `SCHED_FIFO` (`50f`/`40f`/`38f`/`30f`) vs `SCHED_RR` (`10r`).
4. `/tmp/aegis_flight.aegis` recording 512-byte SHA-256 hash-chained frames.
5. `slay -f vlm_advisor` leaving `aegis_gate` unperturbed on Core 0.

---

## Step 4: Test Live ONNX + Laya + Multimodal VLM on QNX

```sh
# On QNX QEMU SSH:
# 1. Test sys1_reflex against real risk_model.onnx + ort_c_worker (onnxruntime 1.24.4-r0)
ORT_C_WORKER_PATH=/data/home/qnxuser/phase3/entry-c/ort_c_worker \
  /tmp/aegis/bin/sys1_reflex --model /data/home/qnxuser/models/risk_model.onnx --once

# 2. Start fast <5s multimodal VLM (SmolVLM-256M-Instruct)
/system/bin/llama-server \
  -m /data/home/qnxuser/models/SmolVLM-256M-Instruct-Q8_0.gguf \
  --mmproj /data/home/qnxuser/models/mmproj-SmolVLM-256M-Instruct-f16.gguf \
  --no-mmap --no-warmup --jinja -c 1024 -t 4 -np 1 --image-max-tokens 64 \
  --host 127.0.0.1 --port 8080 &

# 3. Launch Tri-Tier + WebSocket (:9090)
export AEGIS_BIN_DIR=/tmp/aegis/bin
export AEGIS_CFG_DIR=/tmp/aegis/configs
/tmp/aegis/configs/init_aegis_rt.sh
```

---

## Step 5: Launch the 3D Cobot Forensic Console

On your host machine:
```bash
cd ui
npm install
npm run dev
# Open http://127.0.0.1:5173
```

*(For offline preview without QEMU, run `python3 scripts/aegis_bridge.py --offline-mock --port 9090` alongside `npm run dev`.)*

---

> **Trademark Notice:** `"QNX"` is a descriptive term only. This project is not affiliated with, sponsored by, or endorsed by BlackBerry Limited or QNX Software Systems.
