# Installation & Build Guide — QNX-Aegis (`qnx-aegis`)

> **Target:** QNX OS 8.0 (SDP 8.0.0) on QEMU `x86_64` KVM (`QSTI` image) or `aarch64le`  
> **Prerequisites:** See [`docs/qnx-environment-setup.md`](docs/qnx-environment-setup.md) for WSL2, QNX SDP 8.0, QEMU/KVM, and APK installation.

---

## 1. Clone with Submodules

```bash
git clone --recurse-submodules https://github.com/KhyatiNinad/qnx-aegis.git
cd qnx-aegis
```

*(If already cloned without submodules: `git submodule update --init --recursive`.)*

---

## 2. QNX Target Prerequisites (Inside QNX OS 8.0 QEMU)

Install the official QNX 8.0 APKs (never compile `llama.cpp` or `onnxruntime` from source):

```sh
# On QNX OS 8.0 target
apk update && apk add llama.cpp onnxruntime
```

Download quantized multimodal GGUF weights onto QNX target storage (`/data/models/`, never committed to git):
- `Qwen3.5-2B-UD-Q4_K_XL.gguf`
- `mmproj-F16.gguf`

---

## 3. Host Build & Unit/Integration Tests (`g++` / `gcc`)

```bash
cmake --preset host-release
cmake --build build-host -j
ctest --test-dir build-host --output-on-failure
```

*(Run `cmake --preset host-asan` for AddressSanitizer + UBSan verification.)*

---

## 4. QNX OS 8.0 Cross-Compile (`x86_64` & `aarch64le`)

```bash
source ~/qnx800/qnxsdp-env.sh

cmake --preset qnx-x86_64
cmake --build build-qnx -j
```

*(Use `--preset qnx-aarch64le` for Raspberry Pi 4/5 / ARM64 targets.)*

---

## 5. Launch QNX QEMU with Port Forwarding

Forward the Recorder WebSocket (`9090`) and Virtual Wrist Camera uplink (`9091`) alongside SSH (`2222`):

```bash
./scripts/run_qemu.sh
# Includes: -netdev user,id=net0,hostfwd=tcp::2222-:22,hostfwd=tcp::9090-:9090,hostfwd=tcp::9091-:9091
```

Inside QNX QEMU, start `llama-server` and the QNX-Aegis RT runtime:

```sh
# 1. Start out-of-process multimodal VLM server
llama-server -m /data/models/Qwen3.5-2B-UD-Q4_K_XL.gguf \
  --mmproj /data/models/mmproj-F16.gguf \
  --jinja -c 8192 -t 4 -np 1 --image-max-tokens 256 \
  --host 127.0.0.1 --port 8080 &

# 2. Launch Tri-Tier + Flight Recorder services with SCHED_FIFO & CPU core isolation
/opt/aegis/configs/init_aegis_rt.sh
```

---

## 6. Launch Host 3D Forensic Console (`ui/`)

```bash
cd ui
npm install
npm run dev
# Open http://127.0.0.1:5173
```

### Optional Offline Preview (Without QEMU)

```bash
# Terminal 1: Host mock WebSocket bridge
python3 scripts/aegis_bridge.py --offline-mock --port 9090

# Terminal 2: 3D Forensic Console
cd ui && npm run dev
```
