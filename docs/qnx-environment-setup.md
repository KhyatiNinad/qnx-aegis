# QNX OS 8.0 Environment Setup Guide — QNX-Aegis (`qnx-aegis`)

> **Target:** QNX OS 8.0 (SDP 8.0.0 `qnx800`) on QEMU `x86_64` KVM (`QSTI`)  
> **Host:** Windows 11 + WSL2 Ubuntu 24.04

---

## 1. Host Prerequisites (WSL2 Ubuntu 24.04)

- **QNX SDP 8.0** installed at `~/qnx800` (`source ~/qnx800/qnxsdp-env.sh` provides `qcc` / `q++` `12.2.0`).
- **Build tools:** `cmake` (>= 3.20), `g++`, `qemu-system-x86_64` with KVM (`/dev/kvm`), `python3` (+ `websockets` for `--offline-mock`).
- **UI tools (Windows or WSL2 Node >= 18):** Node.js 18+/20+ (`npm install && npm run dev` in `ui/`).

---

## 2. Booting the QSTI QEMU Image (`run-qsti-8g-fast.sh`)

In `~/qnx800/images/qemu/qemu/run-qsti-8g-fast.sh`, forward SSH (`2222`), `llama-server` (`8080`), `aegis_recorderd` WebSocket (`9090`), and `sim_plant` camera uplink (`9091`):

```bash
#!/usr/bin/env bash
qemu-system-x86_64 \
  -smp 6,sockets=1,cores=6,threads=1 \
  --enable-kvm \
  --cpu host,host-phys-bits-limit=39 \
  -m 8G \
  -drive file=output/disk-qemu.vmdk,if=ide,id=drv0,cache=writeback,aio=threads \
  -netdev user,id=net0,hostfwd=tcp::2222-:22,hostfwd=tcp::8080-:8080,hostfwd=tcp::9090-:9090,hostfwd=tcp::9091-:9091 \
  -device virtio-net-pci,netdev=net0,mac=52:54:00:cf:bf:ed \
  -pidfile output/qemu.pid \
  -kernel output/ifs.bin \
  -serial mon:stdio \
  -object rng-random,filename=/dev/urandom,id=rng0 \
  -device virtio-rng-pci,rng=rng0 \
  -vga none \
  -device virtio-vga-gl \
  -display sdl,gl=on
```

---

## 3. Official QNX APKs on Target (Never Compile from Source)

Inside QNX OS 8.0 (`ssh -p 2222 qnxuser@127.0.0.1`):

```sh
sudo apk update
sudo apk add llama.cpp onnxruntime
```

Pinned versions tested:
- `llama.cpp`: `0.0.9006-r1` (`/system/bin/llama-server`)
- `onnxruntime`: `1.24.4-r0` (consumed via `ort_c_worker` pure-C ABI isolation)

---

## 4. Model Weights (Stored in `/data/home/qnxuser/models/`, Never Committed)

- **Fast <5s CPU VLM (Recommended for Live Demo):** `SmolVLM-256M-Instruct-Q8_0.gguf` + `mmproj-SmolVLM-256M-Instruct-f16.gguf`
- **Alternative Multimodal VLM:** `Qwen3.5-2B-UD-Q4_K_XL.gguf` + `mmproj-F16.gguf`
- **ONNX Risk & Typed Decision Models:** `risk_model.onnx` + `laya/` (`Laya 421M FP16`)

---

> **Trademark Notice:** `"QNX"` is a descriptive term only. This project is not affiliated with, sponsored by, or endorsed by BlackBerry Limited or QNX Software Systems.  
> **Timing Caveat:** All QNX QEMU latency figures are **Grade C — QEMU Emulated** (`TIMING_CAVEAT: QEMU timing is relative only`).
