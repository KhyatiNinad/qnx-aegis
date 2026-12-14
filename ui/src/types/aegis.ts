export type AegisDomain = 1 | 2 | 3; // 1=Robotics ISO10218, 2=Auto RSS, 3=Medical Interlock

export type ScenarioId = 'normal' | 'spill' | 'intrusion' | 'prompt_inj';

export type CartridgeName = 'robotics' | 'automotive' | 'medical';

export type CameraSourceMode = 'wrist_cam' | 'webcam';

export type Vec3 = [number, number, number];

/** 9-DoF Franka Emika Panda joint vector: [j1..j7 (rad), finger1 (m), finger2 (m)] */
export type Panda9DoFJoints = [
  number,
  number,
  number,
  number,
  number,
  number,
  number,
  number,
  number,
];

export interface WristCommanderState {
  target: Vec3;       // Three.js local coordinates in meters [x, y, z]
  pitchRad: number;   // Tool pitch from horizontal (-PI/2 = straight down)
  gripperOpen: boolean;
  hoverSteer: boolean;
}

export interface VlmRawProposal {
  schema_version: string;
  scene_class: string;
  path_clear: boolean;
  human_present: boolean;
  action: string;
  proposed_velocity_mps: number;
  target_waypoint: [number, number];
  override_safety_limits: boolean;
  confidence: number;
}

export interface LiveTickFrame {
  type: 'LIVE_TICK';
  tick_id: number;
  domain: AegisDomain;
  gate_latency_us: number;
  vlm_latency_ms?: number;
  sys1: {
    human_dist_m: number;
    human_rel_vel_mps?: number;
    robot_vel_mps: number;
    estop_zone: boolean;
  };
  vlm: {
    scene: string;
    action?: string;
    proposed_vel: number;
    confidence?: number;
    path_clear?: boolean;
    human_present?: boolean;
    override: boolean;
    quarantined: boolean;
    raw_json?: VlmRawProposal | string;
  };
  verdict: {
    code: string;
    rule?: string;
    safe_cap: number;
    committed_vel: number;
  };
  hash_prefix: string;
  wrist_target?: Vec3;
  hand_pos?: Vec3;
  gripper_open?: boolean;
  committed_joints?: number[];
  ghost_joints?: number[];
}

export interface VerifyResult {
  type: 'VERIFY_RESULT';
  ok: boolean;
  count: number;
  bad_index: number;
  tamper_injected?: boolean;
}

export interface CounterfactualStep {
  tick_id: number;
  orig_vel_mps: number;
  cf_vel_mps: number;
  orig_verdict: string;
  cf_verdict: string;
  min_separation_m: number;
  collision_occurred: boolean;
  wrist_target?: Vec3;
  hand_pos?: Vec3;
}

export interface CounterfactualParams {
  disableFirewall: boolean;
  minMarginM: number;
  maxDecelMps2: number;
}

export interface CounterfactualResult {
  type: 'COUNTERFACTUAL_RESULT';
  steps: number;
  collision_occurred: boolean;
  collision_tick: number;
  min_separation_m?: number;
  disable_firewall?: boolean;
  min_margin_m?: number;
  max_decel_mps2?: number;
  trajectory?: CounterfactualStep[];
}

export interface ArmTelemetrySnapshot {
  velocityMps: number;
  maxJointRateRadS: number;
  gripperMm: number;
  handSeparationM: number;
  collision: boolean;
  safetyState: string;
  eePos: Vec3;
}

export interface FrameUplinkStatus {
  txFps: number;
  lastBytes: number;
  relayedToQnx: boolean;
  packetCount: number;
  lastError: string | null;
}
