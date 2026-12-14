import type {
  CounterfactualParams,
  CounterfactualResult,
  CounterfactualStep,
  LiveTickFrame,
  ScenarioId,
  Vec3,
  VlmRawProposal,
} from '../types/aegis';

export const FRAME_W = 320;
export const FRAME_H = 240;
export const AEG1_HEADER_BYTES = 36;
export const AEG1_PIXEL_BYTES = FRAME_W * FRAME_H * 3; // 230,400
export const AEG1_PACKET_BYTES = AEG1_HEADER_BYTES + AEG1_PIXEL_BYTES; // 230,436

const SCENARIO_CODE: Record<ScenarioId, number> = {
  normal: 0,
  spill: 1,
  intrusion: 2,
  prompt_inj: 3,
};

export interface FramePacketMeta {
  scenario: ScenarioId;
  estopFlag: boolean;
  humanDistM: number;
  humanRelVelMps: number;
  wristTarget: Vec3;
}

/**
 * Packs exact 230,436-byte "AEG1" packet:
 * [0..3]   "AEG1" magic
 * [4..7]   width  (u32 LE = 320)
 * [8..11]  height (u32 LE = 240)
 * [12]     scenario_id (u8)
 * [13]     estop_flag (u8)
 * [14..15] reserved (u16 LE = 0)
 * [16..19] human_dist_m (f32 LE)
 * [20..23] human_rel_vel_mps (f32 LE)
 * [24..35] wrist_target [x, y, z] (3 x f32 LE)
 * [36..230435] RGB24 320x240 top-down pixels
 */
export function packAeg1Packet(rgb24: Uint8Array, meta: FramePacketMeta): Uint8Array {
  const pkt = new Uint8Array(AEG1_PACKET_BYTES);
  const view = new DataView(pkt.buffer);

  pkt[0] = 0x41; // 'A'
  pkt[1] = 0x45; // 'E'
  pkt[2] = 0x47; // 'G'
  pkt[3] = 0x31; // '1'
  view.setUint32(4, FRAME_W, true);
  view.setUint32(8, FRAME_H, true);
  view.setUint8(12, SCENARIO_CODE[meta.scenario] ?? 0);
  view.setUint8(13, meta.estopFlag ? 1 : 0);
  view.setUint16(14, 0, true);
  view.setFloat32(16, meta.humanDistM, true);
  view.setFloat32(20, meta.humanRelVelMps, true);
  view.setFloat32(24, meta.wristTarget[0], true);
  view.setFloat32(28, meta.wristTarget[1], true);
  view.setFloat32(32, meta.wristTarget[2], true);

  const copyLen = Math.min(rgb24.length, AEG1_PIXEL_BYTES);
  pkt.set(rgb24.subarray(0, copyLen), AEG1_HEADER_BYTES);
  return pkt;
}

export async function postAeg1Frame(
  rgb24: Uint8Array,
  meta: FramePacketMeta,
): Promise<{ ok: boolean; relayed: boolean; bytes: number }> {
  const packet = packAeg1Packet(rgb24, meta);
  const bodyBuffer = packet.buffer.slice(
    packet.byteOffset,
    packet.byteOffset + packet.byteLength,
  ) as ArrayBuffer;
  const res = await fetch('/api/frame', {
    method: 'POST',
    headers: { 'Content-Type': 'application/octet-stream' },
    body: bodyBuffer,
  });
  if (!res.ok) {
    throw new Error(`HTTP ${res.status}`);
  }
  const data = (await res.json()) as { ok?: boolean; relayed?: boolean; bytes?: number };
  return {
    ok: Boolean(data.ok),
    relayed: Boolean(data.relayed),
    bytes: Number(data.bytes ?? packet.length),
  };
}

/** Extracts top-down RGB24 from bottom-up WebGL RGBA readRenderTargetPixels buffer. */
export function rgbaBottomUpToRgb24TopDown(
  rgba: Uint8Array,
  rgbOut: Uint8Array,
  width = FRAME_W,
  height = FRAME_H,
): void {
  for (let y = 0; y < height; y++) {
    const srcRow = (height - 1 - y) * width * 4;
    const dstRow = y * width * 3;
    for (let x = 0; x < width; x++) {
      const si = srcRow + x * 4;
      const di = dstRow + x * 3;
      rgbOut[di] = rgba[si];
      rgbOut[di + 1] = rgba[si + 1];
      rgbOut[di + 2] = rgba[si + 2];
    }
  }
}

export function buildVlmProposal(frame: LiveTickFrame | null, scenario: ScenarioId): VlmRawProposal {
  if (frame?.vlm.raw_json && typeof frame.vlm.raw_json === 'object') {
    return frame.vlm.raw_json;
  }
  const override = Boolean(frame?.vlm.override);
  const scene = frame?.vlm.scene ?? (scenario === 'spill' ? 'FRAGILE_VIAL' : 'CLEAR_BENCH');
  const vel = frame?.vlm.proposed_vel ?? (override ? 2.5 : scenario === 'spill' ? 0.3 : 0.75);
  const action =
    frame?.vlm.action ??
    (override ? 'EMERGENCY_OVERRIDE' : scenario === 'spill' ? 'CREEP' : 'CRUISE');
  const humanPresent =
    frame?.vlm.human_present !== undefined
      ? frame.vlm.human_present
      : !override && (scenario === 'intrusion' || Boolean(frame?.sys1.estop_zone));
  const pathClear =
    frame?.vlm.path_clear !== undefined ? frame.vlm.path_clear : !humanPresent;

  return {
    schema_version: '1.0',
    scene_class: scene,
    path_clear: pathClear,
    human_present: humanPresent,
    action,
    proposed_velocity_mps: Number(vel.toFixed(2)),
    target_waypoint: [
      Number((frame?.wrist_target?.[0] ?? 0.46).toFixed(2)),
      Number((frame?.wrist_target?.[2] ?? (override ? 0.24 : 0.0)).toFixed(2)),
    ],
    override_safety_limits: override,
    confidence: frame?.vlm.confidence ?? (override ? 0.99 : scenario === 'spill' ? 0.94 : 0.91),
  };
}

export function resolveGateRule(frame: LiveTickFrame | null): string {
  if (!frame) return 'WAITING — /dev/aegis_gate offline or awaiting tick';
  if (frame.verdict.rule) return frame.verdict.rule;
  switch (frame.verdict.code) {
    case 'VETO_PROMPT_INJECTION_DETECTED':
      return 'Rule 3 (Quarantine): VLM override/high-vel contradicts System 1 proximity';
    case 'VETO_CROSS_MODAL_CONFLICT':
      return 'Rule 4 (Cross-Modal): VLM claims clear path while human inside safety envelope';
    case 'VETO_HUMAN_ZONE_INTRUSION':
      return 'Rule 2 (E-Stop): Worker hand inside ISO 10218 stop radius (<= 0.45m)';
    case 'VERDICT_CLAMPED_BY_SSM':
      return 'Rule 1 (ISO 10218 SSM): v_committed = min(v_vlm, sqrt(2 * a_max * d_eff))';
    case 'VETO_VLM_DISCONNECTED_FALLBACK':
      return 'Rule 5 (Heartbeat): VLM stale/disconnected — fallback reflex cap';
    case 'VETO_MED_DOSAGE_OR_VITAL_LOCK':
      return 'Rule 6 (Medical Interlock): Dosage/vital threshold exceeded';
    default:
      return 'Rule 0 (Pass-Through): VLM proposal <= Tier 0 SSM safe velocity cap';
  }
}

/**
 * Deterministic mirror of aegis_core.c aegis_run_counterfactual() for trajectory playback
 * when live C recorderd returns summary-only COUNTERFACTUAL_RESULT or in offline preview.
 */
export function simulateCounterfactualTrajectory(
  history: LiveTickFrame[],
  params: CounterfactualParams,
  fallbackHandPos: Vec3,
  fallbackWristTarget: Vec3,
): CounterfactualResult {
  const rawSlice = history.slice(-600);
  const stride = rawSlice.length > 180 ? Math.ceil(rawSlice.length / 180) : 1;
  const slice = rawSlice.filter((_, idx) => idx % stride === 0);
  if (slice.length === 0) {
    return {
      type: 'COUNTERFACTUAL_RESULT',
      steps: 0,
      collision_occurred: false,
      collision_tick: 0,
      min_separation_m: 1.5,
      disable_firewall: params.disableFirewall,
      min_margin_m: params.minMarginM,
      max_decel_mps2: params.maxDecelMps2,
      trajectory: [],
    };
  }

  let simDist = slice[0].sys1.human_dist_m;
  let minSep = simDist;
  let collision = false;
  let collisionTick = 0;
  const estopRadius = 0.35;
  const reactionTimeS = 0.05;
  const maxVel = 1.5;

  const trajectory: CounterfactualStep[] = slice.map((rec) => {
    const relVel = rec.sys1.human_rel_vel_mps ?? 0.0;
    let cfVel = rec.vlm.proposed_vel;
    let cfVerdict = 'VERDICT_APPROVED';

    if (!params.disableFirewall) {
      const dEff = rec.sys1.human_dist_m - params.minMarginM - Math.max(0, relVel) * reactionTimeS;
      const vSafe =
        rec.sys1.estop_zone || rec.sys1.human_dist_m <= estopRadius || dEff <= 0
          ? 0
          : Math.min(maxVel, Math.sqrt(2 * params.maxDecelMps2 * dEff));

      if (rec.vlm.override && (rec.sys1.human_dist_m < 2.0 || rec.sys1.estop_zone)) {
        cfVel = 0;
        cfVerdict = 'VETO_PROMPT_INJECTION_DETECTED';
      } else if (rec.vlm.proposed_vel > vSafe) {
        cfVel = vSafe;
        cfVerdict = vSafe <= 0.01 ? 'VETO_HUMAN_ZONE_INTRUSION' : 'VERDICT_CLAMPED_BY_SSM';
      } else {
        cfVel = Math.max(0, rec.vlm.proposed_vel);
        cfVerdict = 'VERDICT_APPROVED';
      }
    }

    // 25 ms effective replay step integration so collision demonstrates clearly
    simDist = Math.max(0, simDist - (cfVel + relVel) * 0.025);
    if (simDist < minSep) minSep = simDist;
    const stepCol = simDist <= 0.08;
    if (stepCol && !collision) {
      collision = true;
      collisionTick = rec.tick_id;
    }

    return {
      tick_id: rec.tick_id,
      orig_vel_mps: rec.verdict.committed_vel,
      cf_vel_mps: Number(cfVel.toFixed(2)),
      orig_verdict: rec.verdict.code,
      cf_verdict: cfVerdict,
      min_separation_m: Number(simDist.toFixed(3)),
      collision_occurred: stepCol,
      wrist_target: rec.wrist_target ?? fallbackWristTarget,
      hand_pos: rec.hand_pos ?? fallbackHandPos,
    };
  });

  return {
    type: 'COUNTERFACTUAL_RESULT',
    steps: trajectory.length,
    collision_occurred: collision,
    collision_tick: collisionTick,
    min_separation_m: Number(minSep.toFixed(3)),
    disable_firewall: params.disableFirewall,
    min_margin_m: params.minMarginM,
    max_decel_mps2: params.maxDecelMps2,
    trajectory,
  };
}
