#!/bin/sh
# End-to-end QNX OS 8.0 QEMU verification script (Phase 5)
# Run over SSH: ssh -i ~/.ssh/qnx-target -p 2222 root@127.0.0.1 sh < scripts/e2e_verify_qnx.sh
set -e

slay -f aegis_gate aegis_recorderd sim_plant sys1_reflex vlm_advisor 2>/dev/null || true
rm -f /tmp/aegis_flight.aegis

echo "=== 1. QNX OS 8.0 PROOF ==="
uname -a
/tmp/aegis/bin/test_aegis_core
/tmp/aegis/bin/aegis_agent --demo

echo "=== 2. LAUNCH TRI-TIER + RECORDER ==="
on -C 0 -p 50f /tmp/aegis/bin/aegis_gate --cartridge /tmp/aegis/configs/cartridges/robotics_iso10218.json &
sleep 1
on -C 1 -p 30f /tmp/aegis/bin/aegis_recorderd --port 9090 --trace /tmp/aegis_flight.aegis &
on -C 1 -p 38f /tmp/aegis/bin/sim_plant --cam-port 9091 &
on -C 1 -p 40f /tmp/aegis/bin/sys1_reflex --allow-synthetic &
on -p 10r /tmp/aegis/bin/vlm_advisor --allow-stub &
sleep 2

echo "=== 3. RESOURCE MANAGERS & PIDIN ==="
ls -l /dev/aegis_gate /dev/aegis_recorder /dev/plant_sim
pidin -F "%a %b %N %p %r" | grep -E "aegis|sys1|vlm|sim_plant"

echo "=== 4. FLIGHT TRACE (.aegis) ==="
ls -lh /tmp/aegis_flight.aegis

echo "=== 5. TC-04 SIGKILL vlm_advisor -> _PULSE_CODE_DISCONNECT ==="
slay -f vlm_advisor || true
sleep 1
pidin -F "%a %b %N %p %r" | grep aegis_gate

echo "=== 6. SLOG2 SECURITY & AUDIT LOGS ==="
slog2info | grep -E "aegis_gate|aegis_recorderd|sim_plant" | tail -n 12

slay -f aegis_gate aegis_recorderd sim_plant sys1_reflex 2>/dev/null || true
echo "=== E2E VERIFICATION COMPLETE ==="
