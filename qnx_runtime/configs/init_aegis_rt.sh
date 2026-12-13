#!/bin/sh
# QNX OS 8.0 Real-Time Core-Isolation Bootstrap for QNX-Aegis
# Uses SCHED_FIFO / SCHED_RR + dynamic CPU core pinning (on -C / on -R).
# QNX is a descriptor only. Not affiliated with BlackBerry/QNX.

set -e

BIN_DIR="${AEGIS_BIN_DIR:-/opt/aegis/bin}"
CFG_DIR="${AEGIS_CFG_DIR:-/opt/aegis/configs}"

# Compute AI core runmask dynamically from pidin info Processor count
NCPUS=$(pidin info | awk '/^Processor/{c++} END{print (c>0?c:1)}')
if [ "$NCPUS" -ge 6 ]; then
    AI_MASK="0x3C"   # Cores 2..5
    RT_SYS1_CPU=1
elif [ "$NCPUS" -ge 4 ]; then
    AI_MASK="0x0C"   # Cores 2..3
    RT_SYS1_CPU=1
elif [ "$NCPUS" -ge 2 ]; then
    AI_MASK="0x02"   # Core 1
    RT_SYS1_CPU=1
else
    AI_MASK="0x01"
    RT_SYS1_CPU=0
fi

echo "[init_aegis_rt] Detected CPUs=$NCPUS -> Tier0=CPU0(50f), Tier1/Rec=CPU${RT_SYS1_CPU}, Tier2=mask ${AI_MASK}(10r)"

# Tier 0: Hard-RT Safety Gate (/dev/aegis_gate)
on -C 0 -p 50f "$BIN_DIR/aegis_gate" --cartridge "$CFG_DIR/cartridges/robotics_iso10218.json" &
sleep 1

# Forensics: Flight Recorder + WebSocket (:9090)
on -C "$RT_SYS1_CPU" -p 30f "$BIN_DIR/aegis_recorderd" --port 9090 --trace /tmp/aegis_flight.aegis &

# Tier 1: Plant Simulator (/dev/plant_sim) + System 1 Reflex
on -C "$RT_SYS1_CPU" -p 38f "$BIN_DIR/sim_plant" --cam-port 9091 &
if [ -x "$BIN_DIR/sys1_reflex" ]; then
    on -C "$RT_SYS1_CPU" -p 40f "$BIN_DIR/sys1_reflex" &
fi

# Tier 2: Untrusted VLM Advisor (self-pins to AI cores 2..N-1 via aegis_pin_ai_cores(), SCHED_RR prio 10)
if [ -x "$BIN_DIR/vlm_advisor" ]; then
    on -p 10r "$BIN_DIR/vlm_advisor" --server http://127.0.0.1:8080 --grammar "$CFG_DIR/proposal.gbnf" &
fi

echo "[init_aegis_rt] QNX-Aegis services launched. Verify with: pidin -F \"%a %b %N %p %r\""
