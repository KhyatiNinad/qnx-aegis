export type AegisDomain = 1 | 2 | 3; // 1=Robotics ISO10218, 2=Auto RSS, 3=Medical Interlock

export type ScenarioId = 'normal' | 'spill' | 'intrusion' | 'prompt_inj';

export interface LiveTickFrame {
  type: 'LIVE_TICK';
  tick_id: number;
  domain: AegisDomain;
  gate_latency_us: number;
  vlm_latency_ms?: number;
  sys1: {
    human_dist_m: number;
    robot_vel_mps: number;
    estop_zone: boolean;
  };
  vlm: {
    scene: string;
    proposed_vel: number;
    override: boolean;
    quarantined: boolean;
  };
  verdict: {
    code: string;
    safe_cap: number;
    committed_vel: number;
  };
  hash_prefix: string;
  committed_joints?: [number, number, number, number, number, number];
  ghost_joints?: [number, number, number, number, number, number];
}

export interface VerifyResult {
  type: 'VERIFY_RESULT';
  ok: boolean;
  count: number;
  bad_index: number;
}

export interface CounterfactualResult {
  type: 'COUNTERFACTUAL_RESULT';
  steps: number;
  collision_occurred: boolean;
  collision_tick: number;
}
