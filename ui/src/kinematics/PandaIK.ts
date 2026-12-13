import * as THREE from 'three';
import type { Panda9DoFJoints, Vec3 } from '../types/aegis';

export const PANDA_ARM_JOINT_NAMES = [
  'panda_joint1',
  'panda_joint2',
  'panda_joint3',
  'panda_joint4',
  'panda_joint5',
  'panda_joint6',
  'panda_joint7',
] as const;

export const PANDA_FINGER_JOINT_NAMES = [
  'panda_finger_joint1',
  'panda_finger_joint2',
] as const;

export const PANDA_JOINT_LIMITS: ReadonlyArray<[number, number]> = [
  [-2.8973, 2.8973],   // joint1
  [-1.7628, 1.7628],   // joint2
  [-2.8973, 2.8973],   // joint3
  [-3.0718, -0.0698],  // joint4
  [-2.8973, 2.8973],   // joint5
  [-0.0175, 3.7525],   // joint6
  [-2.8973, 2.8973],   // joint7
];

export const PANDA_HOME_Q: [number, number, number, number, number, number, number] = [
  0.0,
  -0.48,
  0.0,
  -2.22,
  0.0,
  1.74,
  0.7854,
];

export const PANDA_HOME_9DOF: Panda9DoFJoints = [
  ...PANDA_HOME_Q,
  0.036,
  0.036,
];

interface JointFrameSpec {
  xyz: [number, number, number];
  rpy: [number, number, number];
}

// Standard Franka Emika Panda URDF kinematic chain (matches franka_description / panda_9dof.urdf)
const PANDA_CHAIN: readonly JointFrameSpec[] = [
  { xyz: [0, 0, 0.333], rpy: [0, 0, 0] },
  { xyz: [0, 0, 0], rpy: [-Math.PI / 2, 0, 0] },
  { xyz: [0, -0.316, 0], rpy: [Math.PI / 2, 0, 0] },
  { xyz: [0.0825, 0, 0], rpy: [Math.PI / 2, 0, 0] },
  { xyz: [-0.0825, 0.384, 0], rpy: [-Math.PI / 2, 0, 0] },
  { xyz: [0, 0, 0], rpy: [Math.PI / 2, 0, 0] },
  { xyz: [0.088, 0, 0], rpy: [Math.PI / 2, 0, 0] },
];

// Fixed flange + hand TCP offset along link7 Z axis (0.107m flange + 0.1034m finger TCP)
const FLANGE_Z_OFFSET = 0.2104;

// Precompute static origin transforms in URDF space
const ROOT_ROT_THREE = new THREE.Matrix4().makeRotationX(-Math.PI / 2);
const ORIGIN_MATRICES = PANDA_CHAIN.map((spec) => {
  const m = new THREE.Matrix4();
  const q = new THREE.Quaternion().setFromEuler(
    new THREE.Euler(spec.rpy[0], spec.rpy[1], spec.rpy[2], 'ZYX'),
  );
  m.compose(
    new THREE.Vector3(spec.xyz[0], spec.xyz[1], spec.xyz[2]),
    q,
    new THREE.Vector3(1, 1, 1),
  );
  return m;
});
const FLANGE_MAT = new THREE.Matrix4().makeTranslation(0, 0, FLANGE_Z_OFFSET);

// Scratch objects to avoid GC pressure inside 60fps useFrame loops
const _rotZ = new THREE.Matrix4();
const _worldMats = Array.from({ length: 8 }, () => new THREE.Matrix4());
const _jointOrigins = Array.from({ length: 7 }, () => new THREE.Vector3());
const _jointAxes = Array.from({ length: 7 }, () => new THREE.Vector3());
const _eePos = new THREE.Vector3();
const _eeZAxis = new THREE.Vector3();
const _desiredZAxis = new THREE.Vector3();
const _posErr = new THREE.Vector3();
const _oriErr = new THREE.Vector3();
const _rVec = new THREE.Vector3();
const _linCol = new THREE.Vector3();
const _angCol = new THREE.Vector3();

export function clampPandaJoint(idx: number, val: number): number {
  const [lo, hi] = PANDA_JOINT_LIMITS[idx];
  return Math.max(lo, Math.min(hi, val));
}

/**
 * Computes Three.js local-frame Forward Kinematics for 7-DoF Franka Panda.
 * Assumes URDF root is mounted with rotation [-PI/2, 0, 0] so +Y is up and +X is forward.
 */
export function computePandaFK(q: ReadonlyArray<number>): {
  eePos: Vec3;
  eeZAxis: Vec3;
} {
  _worldMats[0].copy(ROOT_ROT_THREE);
  for (let i = 0; i < 7; i++) {
    const cur = _worldMats[i];
    const next = _worldMats[i + 1];
    next.multiplyMatrices(cur, ORIGIN_MATRICES[i]);
    _rotZ.makeRotationZ(q[i] ?? 0);
    next.multiply(_rotZ);

    _jointOrigins[i].setFromMatrixPosition(next);
    // Joint axis is local +Z column (index 8,9,10 of Matrix4.elements)
    const e = next.elements;
    _jointAxes[i].set(e[8], e[9], e[10]).normalize();
  }

  _worldMats[7].multiply(FLANGE_MAT);
  _eePos.setFromMatrixPosition(_worldMats[7]);
  const e7 = _worldMats[7].elements;
  _eeZAxis.set(e7[8], e7[9], e7[10]).normalize();

  return {
    eePos: [_eePos.x, _eePos.y, _eePos.z],
    eeZAxis: [_eeZAxis.x, _eeZAxis.y, _eeZAxis.z],
  };
}

/** Solves 6x6 symmetric positive-definite linear system A * x = b via Gaussian elimination. */
function solve6x6(A: Float64Array, b: Float64Array, out: Float64Array): boolean {
  const M = new Float64Array(42); // 6 x 7 augmented
  for (let r = 0; r < 6; r++) {
    for (let c = 0; c < 6; c++) {
      M[r * 7 + c] = A[r * 6 + c];
    }
    M[r * 7 + 6] = b[r];
  }

  for (let col = 0; col < 6; col++) {
    let pivotRow = col;
    let maxVal = Math.abs(M[col * 7 + col]);
    for (let r = col + 1; r < 6; r++) {
      const v = Math.abs(M[r * 7 + col]);
      if (v > maxVal) {
        maxVal = v;
        pivotRow = r;
      }
    }
    if (maxVal < 1e-10) return false;

    if (pivotRow !== col) {
      for (let c = col; c < 7; c++) {
        const tmp = M[col * 7 + c];
        M[col * 7 + c] = M[pivotRow * 7 + c];
        M[pivotRow * 7 + c] = tmp;
      }
    }

    const diag = M[col * 7 + col];
    for (let c = col; c < 7; c++) M[col * 7 + c] /= diag;

    for (let r = 0; r < 6; r++) {
      if (r === col) continue;
      const factor = M[r * 7 + col];
      if (factor === 0) continue;
      for (let c = col; c < 7; c++) {
        M[r * 7 + c] -= factor * M[col * 7 + c];
      }
    }
  }

  for (let r = 0; r < 6; r++) out[r] = M[r * 7 + 6];
  return true;
}

const _J = new Float64Array(6 * 7);
const _JJt = new Float64Array(36);
const _err6 = new Float64Array(6);
const _y6 = new Float64Array(6);

/**
 * Iterative Damped Least-Squares 7-DoF IK solver.
 * Tracks 3D wrist target [x, y, z] + downward/forward tool pitch angle,
 * with null-space posture regularization toward PANDA_HOME_Q.
 */
export function solvePandaIK(
  currentQ: ReadonlyArray<number>,
  targetPos: Vec3,
  pitchRad = -1.25,
  gripperOpen = true,
  iterations = 10,
): Panda9DoFJoints {
  const q = [
    currentQ[0] ?? PANDA_HOME_Q[0],
    currentQ[1] ?? PANDA_HOME_Q[1],
    currentQ[2] ?? PANDA_HOME_Q[2],
    currentQ[3] ?? PANDA_HOME_Q[3],
    currentQ[4] ?? PANDA_HOME_Q[4],
    currentQ[5] ?? PANDA_HOME_Q[5],
    currentQ[6] ?? PANDA_HOME_Q[6],
  ];

  // Desired tool +Z pointing direction in Three.js space (pitchRad = -PI/2 -> straight down -Y)
  const cosP = Math.cos(pitchRad);
  const sinP = Math.sin(pitchRad);
  _desiredZAxis.set(cosP, sinP, 0).normalize();

  const lambda2 = 0.018;
  const posGain = 1.0;
  const oriGain = 0.55;
  const nullGain = 0.04;

  for (let iter = 0; iter < iterations; iter++) {
    computePandaFK(q);

    _posErr.set(
      targetPos[0] - _eePos.x,
      targetPos[1] - _eePos.y,
      targetPos[2] - _eePos.z,
    );
    // Clamp step error to keep solver stable far from target
    if (_posErr.length() > 0.16) {
      _posErr.setLength(0.16);
    }

    // Orientation error: cross(currentZ, desiredZ) aligns tool pointing vector
    _oriErr.crossVectors(_eeZAxis, _desiredZAxis);

    _err6[0] = _posErr.x * posGain;
    _err6[1] = _posErr.y * posGain;
    _err6[2] = _posErr.z * posGain;
    _err6[3] = _oriErr.x * oriGain;
    _err6[4] = _oriErr.y * oriGain;
    _err6[5] = _oriErr.z * oriGain;

    if (_posErr.lengthSq() < 1e-6 && _oriErr.lengthSq() < 1e-5) {
      break;
    }

    for (let j = 0; j < 7; j++) {
      _rVec.subVectors(_eePos, _jointOrigins[j]);
      _linCol.crossVectors(_jointAxes[j], _rVec);
      _angCol.copy(_jointAxes[j]);

      _J[0 * 7 + j] = _linCol.x;
      _J[1 * 7 + j] = _linCol.y;
      _J[2 * 7 + j] = _linCol.z;
      _J[3 * 7 + j] = _angCol.x;
      _J[4 * 7 + j] = _angCol.y;
      _J[5 * 7 + j] = _angCol.z;
    }

    // Compute JJ^T + lambda^2 * I
    for (let r = 0; r < 6; r++) {
      for (let c = 0; c < 6; c++) {
        let sum = r === c ? lambda2 : 0;
        for (let j = 0; j < 7; j++) {
          sum += _J[r * 7 + j] * _J[c * 7 + j];
        }
        _JJt[r * 6 + c] = sum;
      }
    }

    if (!solve6x6(_JJt, _err6, _y6)) {
      break;
    }

    for (let j = 0; j < 7; j++) {
      let dq = 0;
      for (let r = 0; r < 6; r++) {
        dq += _J[r * 7 + j] * _y6[r];
      }
      // Subtle posture regularization toward comfortable cobot home
      dq += nullGain * (PANDA_HOME_Q[j] - q[j]);
      q[j] = clampPandaJoint(j, q[j] + dq * 0.72);
    }
  }

  const finger = gripperOpen ? 0.038 : 0.004;
  return [q[0], q[1], q[2], q[3], q[4], q[5], q[6], finger, finger];
}

/**
 * Advances current 9-DoF joints toward target 9-DoF joints subject to maxJointRateRadS.
 * Returns { next, maxRateRadS } so telemetry displays true joint velocity.
 */
export function stepPandaJoints(
  current: Panda9DoFJoints,
  target: Panda9DoFJoints,
  dtSec: number,
  maxJointRateRadS: number,
): { next: Panda9DoFJoints; maxRateRadS: number } {
  const dt = Math.max(0.001, Math.min(0.05, dtSec));
  const maxStep = Math.max(0.0005, maxJointRateRadS * dt);
  const out = [...current] as Panda9DoFJoints;
  let observedMaxRate = 0;

  for (let i = 0; i < 7; i++) {
    const diff = target[i] - current[i];
    const step = Math.abs(diff) > maxStep ? Math.sign(diff) * maxStep : diff;
    out[i] = clampPandaJoint(i, current[i] + step);
    const rate = Math.abs(out[i] - current[i]) / dt;
    if (rate > observedMaxRate) observedMaxRate = rate;
  }

  // Prismatic finger actuation (smooth 0.12 m/s finger speed)
  const fingerMaxStep = 0.12 * dt;
  for (let i = 7; i < 9; i++) {
    const diff = target[i] - current[i];
    const step = Math.abs(diff) > fingerMaxStep ? Math.sign(diff) * fingerMaxStep : diff;
    out[i] = Math.max(0.0, Math.min(0.04, current[i] + step));
  }

  return { next: out, maxRateRadS: observedMaxRate };
}
