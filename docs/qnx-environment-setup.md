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

## 3. Official QNX APKs vs. Native AVX2 QNX Build (`llama.cpp b9006`)

Inside QNX OS 8.0 (`ssh -p 2222 qnxuser@127.0.0.1`):

```sh
sudo apk update
sudo apk add llama.cpp onnxruntime
```

Pinned APK versions tested:
- `llama.cpp`: `0.0.9006-r1` (`/system/bin/llama-server`) — built with baseline **SSE2 only** (`0` `vfmadd` instructions)
- `onnxruntime`: `1.24.4-r0` (consumed via `ort_c_worker` pure-C ABI isolation)

### Optional (Recommended for ~2.8–3.1 s VLM Latency on QNX QEMU): QNX AVX2+FMA+F16C+AVX-VNNI Build

On KVM `--cpu host` CPUs supporting AVX2/FMA/F16C/AVX-VNNI, cross-compiling upstream `ggml-org/llama.cpp` tag **`b9006`** with QNX SDP 8.0 (`qcc`/`q++`) keeps inference **100% native inside QNX OS 8.0** while eliminating the stock APK's SSE2 bottleneck (`15,042 ms` -> `512 ms` vision encode with `LFM2.5-VL-450M`):

1. Clone tag `b9006` in WSL2 (`git clone --depth 1 --branch b9006 https://github.com/ggml-org/llama.cpp /tmp/llama-b9006`).
2. Apply three QNX 8.0 `<limits.h>` / POSIX platform guards:
   - `common/arg.cpp` & `common/download.cpp`: add `#elif defined(__QNX__)` -> `#include <limits.h>` ahead of `#elif defined(_AIX)` (QNX has `<limits.h>`, not `<sys/syslimits.h>`).
   - `common/common.cpp`: add `defined(__QNX__) ||` in `fs_get_cache_directory()` alongside `defined(__linux__)`.
3. Configure & build statically with QNX SDP 8.0 (`-j2`/`-j3` alongside `-m 5G` QEMU so WSL2 RAM never thrashes):
   ```sh
   source ~/qnx800/qnxsdp-env.sh
   cmake -S /tmp/llama-b9006 -B /tmp/llama-b9006-build \
     -DCMAKE_SYSTEM_NAME=QNX -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
     -DCMAKE_C_COMPILER=qcc -DCMAKE_CXX_COMPILER=q++ \
     -DCMAKE_C_FLAGS_INIT="-Vgcc_ntox86_64 -D_QNX_SOURCE" \
     -DCMAKE_CXX_FLAGS_INIT="-Vgcc_ntox86_64_cxx -D_QNX_SOURCE" \
     -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DGGML_NATIVE=OFF \
     -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON -DGGML_AVX_VNNI=ON \
     -DGGML_LLAMAFILE=ON -DGGML_OPENMP=OFF -DGGML_BLAS=OFF -DLLAMA_CURL=OFF \
     -DCMAKE_EXE_LINKER_FLAGS="-lsocket -lm"
   cmake --build /tmp/llama-b9006-build --target llama-server llama-mtmd-cli -j3
   ```
4. Copy binaries onto QNX (`scp -P 2222 /tmp/llama-b9006-build/bin/llama-{server,mtmd-cli} qnxuser@127.0.0.1:/data/home/qnxuser/llama_avx2/`) and confirm SIMD emission (`objdump -d /data/home/qnxuser/llama_avx2/llama-mtmd-cli | grep -c vfmadd` -> `1003`).

---

## 4. Model Weights (Stored in `/data/home/qnxuser/models/`, Never Committed)

- **Fast ~3 s Local VLM (Recommended — Dynamic Resolution + `Q8_0` Vision):** `LFM2.5-VL-450M-Q4_0.gguf` (`209 MB`) + `mmproj-LFM2.5-VL-450m-Q8_0.gguf` (`98 MB`) from `LiquidAI/LFM2.5-VL-450M-GGUF` (run with `--image-min-tokens 64 --image-max-tokens 64`). Measured **2.77–3.11 s/frame** with AVX2 (`~2.1 s` vision slice on stock SSE2 APK).
- **Compact Alternative VLM:** `SmolVLM-256M-Instruct-Q8_0.gguf` + `mmproj-SmolVLM-256M-Instruct-f16.gguf` (`~3.6 s` with AVX2; `16.9–19.7 s` on stock SSE2 APK due to fixed `512×512` F16 SigLIP encoding).
- **Higher-Capacity VLM:** `Qwen3.5-2B-UD-Q4_K_XL.gguf` + `mmproj-F16.gguf`
- **ONNX Risk & Typed Decision Models:** `risk_model.onnx` + `laya/` (`Laya 421M FP16`)

---

> **Trademark Notice:** `"QNX"` is a descriptive term only. This project is not affiliated with, sponsored by, or endorsed by BlackBerry Limited or QNX Software Systems.  
> **Timing Caveat:** All QNX QEMU latency figures are **Grade C — QEMU Emulated** (`TIMING_CAVEAT: QEMU timing is relative only`).
