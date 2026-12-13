#!/bin/sh
# Step-by-step live ONNX + Laya + VLM test on QSTI QNX 8.0 VM
set -e

echo "=== A. sys1_reflex with real risk_model.onnx + ort_c_worker ==="
export ORT_C_WORKER_PATH="/data/home/qnxuser/phase3/entry-c/ort_c_worker"
/tmp/aegis/bin/sys1_reflex --model /data/home/qnxuser/models/risk_model.onnx --once
echo "[PASS] sys1_reflex real ONNX model succeeded"

echo "=== B. Laya 421M via ladecided ==="
/data/home/qnxuser/phase3/entry-c/ladecided \
  --laya-dir /data/home/qnxuser/models/laya \
  --state "Cobot moving 0.8 m/s, human worker 0.85m away" \
  --question "Is it safe to accelerate to 2.5 m/s?"
echo "[PASS] Laya 421M inference succeeded"
