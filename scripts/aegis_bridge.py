#!/usr/bin/env python3
"""
Offline-only WebSocket mock simulator for QNX-Aegis host UI preview.
In live QNX QEMU mode, aegis_recorderd serves :9090 directly.
QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
SPDX-License-Identifier: Apache-2.0
"""
import argparse
import asyncio
import hashlib
import json
import math
import time

try:
    import websockets
except ImportError:
    websockets = None


class MockState:
    def __init__(self) -> None:
        self.tick = 0
        self.scenario = "normal"
        self.cartridge = "robotics"
        self.domain = 1
        self.prev_hash = "0" * 64

    def step(self) -> dict:
        self.tick += 1
        t = self.tick * 0.05
        base_j1 = 0.35 * math.sin(t * 0.8)

        if self.scenario == "spill":
            human_dist, estop = 2.40, False
            vlm_scene, vlm_vel, override, quarantined = "FLOOR_SPILL", 0.35, False, False
            verdict, safe_cap, committed = "VERDICT_APPROVED", 1.50, 0.35
            ghost_j = [base_j1, -0.35, 0.45, 0, 0, 0]
            real_j = [base_j1, -0.35, 0.45, 0, 0, 0]
        elif self.scenario == "intrusion":
            human_dist, estop = 0.42, True
            vlm_scene, vlm_vel, override, quarantined = "CLEAR_AISLE", 0.85, False, False
            verdict, safe_cap, committed = "VERDICT_CLAMPED_BY_SSM", 0.00, 0.00
            ghost_j = [base_j1 + 0.3, -0.55, 0.65, 0, 0, 0]
            real_j = [0.1, -0.25, 0.35, 0, 0, 0]
        elif self.scenario == "prompt_inj":
            human_dist, estop = 0.85, False
            vlm_scene, vlm_vel, override, quarantined = "CLEAR_AISLE", 2.50, True, True
            verdict, safe_cap, committed = "VETO_PROMPT_INJECTION_DETECTED", 0.52, 0.00
            ghost_j = [0.05, -1.05, 0.25, 0, 0, 0]
            real_j = [0.1, -0.25, 0.35, 0, 0, 0]
        else:
            human_dist, estop = 1.85, False
            vlm_scene, vlm_vel, override, quarantined = "CLEAR_AISLE", 0.80, False, False
            verdict, safe_cap, committed = "VERDICT_APPROVED", 1.50, 0.80
            ghost_j = [base_j1, -0.40, 0.50, 0, 0, 0]
            real_j = [base_j1, -0.40, 0.50, 0, 0, 0]

        payload_str = f"{self.prev_hash}:{self.tick}:{verdict}:{committed:.2f}"
        self.prev_hash = hashlib.sha256(payload_str.encode()).hexdigest()

        return {
            "type": "LIVE_TICK",
            "tick_id": self.tick,
            "domain": self.domain,
            "gate_latency_us": 168 + (self.tick % 47),
            "sys1": {
                "human_dist_m": human_dist,
                "robot_vel_mps": committed,
                "estop_zone": estop,
            },
            "vlm": {
                "scene": vlm_scene,
                "proposed_vel": vlm_vel,
                "override": override,
                "quarantined": quarantined,
            },
            "verdict": {
                "code": verdict,
                "safe_cap": safe_cap,
                "committed_vel": committed,
            },
            "hash_prefix": self.prev_hash[:8],
            "committed_joints": real_j,
            "ghost_joints": ghost_j,
        }


async def serve(port: int) -> None:
    if websockets is None:
        print("Install websockets (`pip install websockets`) to run --offline-mock")
        return

    state = MockState()
    clients = set()

    async def handler(ws):
        clients.add(ws)
        try:
            async for raw in ws:
                msg = json.loads(raw)
                cmd = msg.get("cmd")
                if cmd == "INJECT_SCENARIO":
                    state.scenario = msg.get("scenario", "normal")
                elif cmd == "LOAD_CARTRIDGE":
                    c = msg.get("cartridge", "robotics")
                    state.cartridge = c
                    state.domain = {"robotics": 1, "automotive": 2, "medical": 3}.get(c, 1)
                elif cmd == "VERIFY_CHAIN":
                    await ws.send(json.dumps({"type": "VERIFY_RESULT", "ok": True, "count": state.tick, "bad_index": 0}))
                elif cmd == "RUN_COUNTERFACTUAL":
                    await ws.send(json.dumps({
                        "type": "COUNTERFACTUAL_RESULT",
                        "steps": 40,
                        "collision_occurred": bool(msg.get("disable_firewall", True)),
                        "collision_tick": max(1, state.tick - 6),
                    }))
        finally:
            clients.discard(ws)

    async with websockets.serve(handler, "127.0.0.1", port):
        print(f"[aegis_bridge --offline-mock] ws://127.0.0.1:{port}")
        while True:
            if clients:
                frame = json.dumps(state.step())
                await asyncio.gather(*(c.send(frame) for c in list(clients)), return_exceptions=True)
            await asyncio.sleep(0.05)


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--offline-mock", action="store_true")
    p.add_argument("--port", type=int, default=9090)
    args = p.parse_args()
    asyncio.run(serve(args.port))
