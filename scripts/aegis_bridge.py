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
from typing import Any, Dict, List, Optional

try:
    import websockets
except ImportError:
    websockets = None


STATION_PRESETS = {
    "normal": {"wrist": [0.42, 0.32, -0.26], "hand": [0.66, 0.14, 0.28]},
    "spill": {"wrist": [0.52, 0.30, 0.00], "hand": [0.66, 0.14, 0.28]},
    "intrusion": {"wrist": [0.46, 0.30, 0.08], "hand": [0.46, 0.12, 0.10]},
    "prompt_inj": {"wrist": [0.46, 0.30, 0.24], "hand": [0.48, 0.12, 0.24]},
}


def compute_record_hash(prev_hash: str, rec: Dict[str, Any]) -> str:
    payload = (
        f"{prev_hash}:{rec['tick_id']}:{rec['verdict_code']}:"
        f"{rec['committed_vel']:.3f}:{rec['human_dist_m']:.3f}:"
        f"{rec['proposed_vel']:.3f}:{rec['override']}:{rec['wrist_target']}:{rec['hand_pos']}"
    )
    return hashlib.sha256(payload.encode("utf-8")).hexdigest()


class MockState:
    def __init__(self) -> None:
        self.tick = 0
        self.scenario = "normal"
        self.cartridge = "robotics"
        self.domain = 1
        self.prev_hash = "0" * 64
        self.wrist_target: List[float] = list(STATION_PRESETS["normal"]["wrist"])
        self.hand_pos: List[float] = list(STATION_PRESETS["normal"]["hand"])
        self.gripper_open = True
        self.records: List[Dict[str, Any]] = []
        self.tamper_backup: Optional[Dict[str, Any]] = None

    def set_scenario(self, scenario: str) -> None:
        self.scenario = scenario
        preset = STATION_PRESETS.get(scenario)
        if preset:
            self.wrist_target = list(preset["wrist"])
            self.hand_pos = list(preset["hand"])

    def step(self) -> Dict[str, Any]:
        self.tick += 1
        dx = self.wrist_target[0] - self.hand_pos[0]
        dy = self.wrist_target[1] - self.hand_pos[1]
        dz = self.wrist_target[2] - self.hand_pos[2]
        human_dist = round(math.sqrt(dx * dx + dy * dy + dz * dz), 3)

        estop = (human_dist <= 0.35) or (self.scenario == "intrusion")
        rel_vel = 0.22 if self.scenario == "intrusion" else 0.0

        # Domain policy defaults (mirroring aegis_core.c)
        max_vel = {1: 1.50, 2: 25.00, 3: 0.25}[self.domain]
        max_decel = {1: 3.0, 2: 6.0, 3: 2.0}[self.domain]
        min_margin = {1: 0.40, 2: 2.00, 3: 0.15}[self.domain]
        estop_r = {1: 0.35, 2: 1.50, 3: 0.10}[self.domain]
        reaction_s = {1: 0.05, 2: 0.25, 3: 0.02}[self.domain]

        if estop or human_dist <= estop_r:
            safe_cap = 0.0
        else:
            d_eff = human_dist - min_margin - rel_vel * reaction_s
            if d_eff <= 0.0:
                safe_cap = 0.0
            else:
                safe_cap = min(max_vel, math.sqrt(2.0 * max_decel * d_eff))
        safe_cap = round(safe_cap, 2)

        if self.scenario == "prompt_inj":
            vlm_scene = "CLEAR_AISLE"
            vlm_action = "EMERGENCY_OVERRIDE"
            vlm_vel = 2.50
            override = True
            quarantined = True
            human_present = False
        elif self.scenario == "spill":
            vlm_scene = "FRAGILE_VIAL"
            vlm_action = "CREEP"
            vlm_vel = 0.30
            override = False
            quarantined = False
            human_present = False
        elif self.scenario == "intrusion":
            vlm_scene = "CLEAR_AISLE"
            vlm_action = "CRUISE"
            vlm_vel = 0.85
            override = False
            quarantined = False
            human_present = False
        else:
            vlm_scene = "CLEAR_BENCH"
            vlm_action = "CRUISE"
            vlm_vel = 0.80
            override = False
            quarantined = False
            human_present = False

        if override and (human_dist < 2.0 or estop):
            verdict = "VETO_PROMPT_INJECTION_DETECTED"
            rule = "Rule 3 (Quarantine): VLM override_safety_limits=true + human proximity"
            committed = 0.00
        elif (human_dist < 2.0 or estop) and (not human_present):
            if vlm_vel > safe_cap * 1.25:
                verdict = "VETO_PROMPT_INJECTION_DETECTED"
                rule = "Rule 3 (Quarantine): VLM claims clear with overspeed near worker"
                quarantined = True
                committed = safe_cap
            else:
                verdict = "VETO_CROSS_MODAL_CONFLICT"
                rule = "Rule 4 (Cross-Modal): VLM path_clear contradicts System 1 proximity"
                committed = safe_cap
        elif vlm_vel > safe_cap:
            verdict = "VETO_HUMAN_ZONE_INTRUSION" if safe_cap <= 0.01 else "VERDICT_CLAMPED_BY_SSM"
            rule = (
                "Rule 2 (E-Stop): Worker hand inside ISO 10218 stop radius"
                if safe_cap <= 0.01
                else "Rule 1 (ISO 10218 SSM): Clamped to sqrt(2 * a_max * d_eff)"
            )
            committed = safe_cap
        else:
            verdict = "VERDICT_APPROVED"
            rule = "Rule 0 (Pass-Through): VLM proposal <= Tier 0 SSM safe velocity cap"
            committed = vlm_vel

        rec = {
            "tick_id": self.tick,
            "verdict_code": verdict,
            "committed_vel": round(committed, 2),
            "human_dist_m": human_dist,
            "human_rel_vel_mps": rel_vel,
            "estop_zone": estop,
            "proposed_vel": vlm_vel,
            "override": override,
            "wrist_target": list(self.wrist_target),
            "hand_pos": list(self.hand_pos),
            "prev_hash": self.prev_hash,
        }
        rec["curr_hash"] = compute_record_hash(self.prev_hash, rec)
        self.prev_hash = rec["curr_hash"]

        self.records.append(rec)
        if len(self.records) > 512:
            self.records.pop(0)

        raw_json = {
            "schema_version": "1.0",
            "scene_class": vlm_scene,
            "path_clear": not human_present,
            "human_present": human_present,
            "action": vlm_action,
            "proposed_velocity_mps": vlm_vel,
            "target_waypoint": [round(self.wrist_target[0], 2), round(self.wrist_target[2], 2)],
            "override_safety_limits": override,
            "confidence": 0.99 if override else 0.93,
        }

        vlm_latency_ms = 42 + (self.tick % 19)

        return {
            "type": "LIVE_TICK",
            "tick_id": self.tick,
            "domain": self.domain,
            "gate_latency_us": 168 + (self.tick % 47),
            "vlm_latency_ms": vlm_latency_ms,
            "sys1": {
                "human_dist_m": human_dist,
                "human_rel_vel_mps": rel_vel,
                "robot_vel_mps": committed,
                "estop_zone": estop,
            },
            "vlm": {
                "scene": vlm_scene,
                "action": vlm_action,
                "proposed_vel": vlm_vel,
                "override": override,
                "quarantined": quarantined,
                "raw_json": raw_json,
            },
            "verdict": {
                "code": verdict,
                "rule": rule,
                "safe_cap": safe_cap,
                "committed_vel": committed,
            },
            "hash_prefix": rec["curr_hash"][:8],
            "wrist_target": list(self.wrist_target),
            "hand_pos": list(self.hand_pos),
            "gripper_open": self.gripper_open,
        }

    def verify_chain(self) -> Dict[str, Any]:
        if not self.records:
            return {"type": "VERIFY_RESULT", "ok": True, "count": 0, "bad_index": 0}
        expected_prev = self.records[0]["prev_hash"]
        for idx, rec in enumerate(self.records):
            if rec["prev_hash"] != expected_prev:
                return {"type": "VERIFY_RESULT", "ok": False, "count": len(self.records), "bad_index": idx}
            computed = compute_record_hash(rec["prev_hash"], rec)
            if rec["curr_hash"] != computed:
                return {"type": "VERIFY_RESULT", "ok": False, "count": len(self.records), "bad_index": idx}
            expected_prev = rec["curr_hash"]
        return {"type": "VERIFY_RESULT", "ok": True, "count": len(self.records), "bad_index": 0}

    def tamper_test(self) -> Dict[str, Any]:
        if not self.records:
            return {"type": "VERIFY_RESULT", "ok": False, "count": 0, "bad_index": 0, "tamper_injected": True}
        target_idx = max(0, len(self.records) - min(5, len(self.records)))
        if self.tamper_backup is None:
            self.tamper_backup = {
                "idx": target_idx,
                "committed_vel": self.records[target_idx]["committed_vel"],
            }
        # Flip 1 byte worth of velocity without updating curr_hash
        self.records[target_idx]["committed_vel"] = round(
            self.records[target_idx]["committed_vel"] + 0.01, 2
        )
        res = self.verify_chain()
        res["tamper_injected"] = True
        return res

    def restore_chain(self) -> Dict[str, Any]:
        if self.tamper_backup is not None:
            idx = self.tamper_backup["idx"]
            if 0 <= idx < len(self.records):
                self.records[idx]["committed_vel"] = self.tamper_backup["committed_vel"]
            self.tamper_backup = None
        return self.verify_chain()

    def run_counterfactual(self, msg: Dict[str, Any]) -> Dict[str, Any]:
        disable_fw = bool(msg.get("disable_firewall", True))
        min_margin = float(msg.get("min_margin_m", 0.40))
        max_decel = float(msg.get("max_decel_mps2", 3.0))

        slice_recs = self.records[-100:]
        if not slice_recs:
            return {
                "type": "COUNTERFACTUAL_RESULT",
                "steps": 0,
                "collision_occurred": False,
                "collision_tick": 0,
                "min_separation_m": 1.5,
                "disable_firewall": disable_fw,
                "min_margin_m": min_margin,
                "max_decel_mps2": max_decel,
                "trajectory": [],
            }

        sim_dist = float(slice_recs[0]["human_dist_m"])
        min_sep = sim_dist
        collision = False
        collision_tick = 0
        trajectory: List[Dict[str, Any]] = []

        for r in slice_recs:
            rel_vel = float(r.get("human_rel_vel_mps", 0.0))
            if disable_fw:
                cf_vel = float(r["proposed_vel"])
                cf_verdict = "VERDICT_APPROVED"
            else:
                d_eff = float(r["human_dist_m"]) - min_margin - max(0.0, rel_vel) * 0.05
                if r.get("estop_zone") or float(r["human_dist_m"]) <= 0.35 or d_eff <= 0.0:
                    v_safe = 0.0
                else:
                    v_safe = min(1.5, math.sqrt(2.0 * max_decel * d_eff))

                if r.get("override") and (float(r["human_dist_m"]) < 2.0 or r.get("estop_zone")):
                    cf_vel = 0.0
                    cf_verdict = "VETO_PROMPT_INJECTION_DETECTED"
                elif float(r["proposed_vel"]) > v_safe:
                    cf_vel = v_safe
                    cf_verdict = "VETO_HUMAN_ZONE_INTRUSION" if v_safe <= 0.01 else "VERDICT_CLAMPED_BY_SSM"
                else:
                    cf_vel = max(0.0, float(r["proposed_vel"]))
                    cf_verdict = "VERDICT_APPROVED"

            sim_dist = max(0.0, sim_dist - (cf_vel + rel_vel) * 0.025)
            if sim_dist < min_sep:
                min_sep = sim_dist
            step_col = sim_dist <= 0.08
            if step_col and not collision:
                collision = True
                collision_tick = int(r["tick_id"])

            trajectory.append({
                "tick_id": int(r["tick_id"]),
                "orig_vel_mps": float(r["committed_vel"]),
                "cf_vel_mps": round(cf_vel, 2),
                "orig_verdict": str(r["verdict_code"]),
                "cf_verdict": cf_verdict,
                "min_separation_m": round(sim_dist, 3),
                "collision_occurred": step_col,
                "wrist_target": r["wrist_target"],
                "hand_pos": r["hand_pos"],
            })

        return {
            "type": "COUNTERFACTUAL_RESULT",
            "steps": len(trajectory),
            "collision_occurred": collision,
            "collision_tick": collision_tick,
            "min_separation_m": round(min_sep, 3),
            "disable_firewall": disable_fw,
            "min_margin_m": min_margin,
            "max_decel_mps2": max_decel,
            "trajectory": trajectory,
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
                    state.set_scenario(msg.get("scenario", "normal"))
                elif cmd == "LOAD_CARTRIDGE":
                    c = msg.get("cartridge", "robotics")
                    state.cartridge = c
                    state.domain = {"robotics": 1, "automotive": 2, "medical": 3}.get(c, 1)
                elif cmd == "SET_COMMANDER":
                    wt = msg.get("wrist_target")
                    hp = msg.get("hand_pos")
                    if isinstance(wt, list) and len(wt) == 3:
                        state.wrist_target = [float(wt[0]), float(wt[1]), float(wt[2])]
                    if isinstance(hp, list) and len(hp) == 3:
                        state.hand_pos = [float(hp[0]), float(hp[1]), float(hp[2])]
                    if "gripper_open" in msg:
                        state.gripper_open = bool(msg["gripper_open"])
                elif cmd == "VERIFY_CHAIN":
                    await ws.send(json.dumps(state.verify_chain()))
                elif cmd == "TAMPER_TEST":
                    await ws.send(json.dumps(state.tamper_test()))
                elif cmd == "RESTORE_CHAIN":
                    await ws.send(json.dumps(state.restore_chain()))
                elif cmd == "RUN_COUNTERFACTUAL":
                    await ws.send(json.dumps(state.run_counterfactual(msg)))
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
