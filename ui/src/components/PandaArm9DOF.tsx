import { useEffect, useMemo, useRef, useState } from 'react';
import { useFrame, useThree } from '@react-three/fiber';
import * as THREE from 'three';
import URDFLoader, { type URDFRobot } from 'urdf-loader';
import {
  computePandaFK,
  PANDA_ARM_JOINT_NAMES,
  PANDA_FINGER_JOINT_NAMES,
  PANDA_HOME_9DOF,
  solvePandaIK,
  stepPandaJoints,
} from '../kinematics/PandaIK';
import type { ArmTelemetrySnapshot, Panda9DoFJoints, Vec3 } from '../types/aegis';
import { FRAME_H, FRAME_W, rgbaBottomUpToRgb24TopDown } from '../utils/aegisPacket';

interface PandaArm9DOFProps {
  armId: 'A' | 'B';
  targetPos: Vec3;
  pitchRad: number;
  gripperOpen: boolean;
  handPos: Vec3;
  commandedVelMps: number;
  collisionMode?: boolean;
  wristCanvasRef?: React.RefObject<HTMLCanvasElement | null>;
  onTelemetry?: (snap: ArmTelemetrySnapshot) => void;
  onRgbFrame?: (rgb24: Uint8Array) => void;
  accentColor: string;
}

export function PandaArm9DOF({
  armId,
  targetPos,
  pitchRad,
  gripperOpen,
  handPos,
  commandedVelMps,
  collisionMode = false,
  wristCanvasRef,
  onTelemetry,
  onRgbFrame,
  accentColor,
}: PandaArm9DOFProps) {
  const { gl, scene, camera } = useThree();
  const rootGroupRef = useRef<THREE.Group>(null);
  const urdfMountRef = useRef<THREE.Group>(null);
  const fallbackHandRef = useRef<THREE.Group>(null);
  const fallbackJointRefs = useRef<Array<THREE.Group | null>>([]);
  const fallbackFinger1Ref = useRef<THREE.Mesh>(null);
  const fallbackFinger2Ref = useRef<THREE.Mesh>(null);

  const [urdfRobot, setUrdfRobot] = useState<URDFRobot | null>(null);
  const [urdfReady, setUrdfReady] = useState(false);

  const jointsRef = useRef<Panda9DoFJoints>([...PANDA_HOME_9DOF]);
  const rateHoldRef = useRef(0);
  const lastTelemetryRef = useRef(0);
  const lastCamDrawRef = useRef(0);
  const lastRgbEmitRef = useRef(0);

  // Offscreen WebGLRenderTarget + Wrist-Cam + Wrist LED Light (Layer 0 only)
  const camBundle = useMemo(() => {
    const rt = new THREE.WebGLRenderTarget(FRAME_W, FRAME_H, {
      minFilter: THREE.LinearFilter,
      magFilter: THREE.LinearFilter,
      format: THREE.RGBAFormat,
      type: THREE.UnsignedByteType,
      depthBuffer: true,
    });
    const wristCam = new THREE.PerspectiveCamera(64, FRAME_W / FRAME_H, 0.025, 12);
    wristCam.layers.set(0);

    // Local inspection LED attached to wrist camera (gentle fill so close-ups aren't overexposed)
    const wristLight = new THREE.PointLight('#fffbeb', 0.75, 1.5, 1.4);
    wristLight.layers.set(0);
    wristLight.position.set(0, 0.06, 0.04);
    wristCam.add(wristLight);

    const rgbaBuf = new Uint8Array(FRAME_W * FRAME_H * 4);
    const rgb24Buf = new Uint8Array(FRAME_W * FRAME_H * 3);
    const imageData = new ImageData(FRAME_W, FRAME_H);
    return { rt, wristCam, wristLight, rgbaBuf, rgb24Buf, imageData };
  }, []);

  useEffect(() => {
    camera.layers.enable(0);
    camera.layers.enable(1);
  }, [camera]);

  useEffect(() => {
    return () => {
      camBundle.rt.dispose();
    };
  }, [camBundle]);

  // Load /models/panda/panda_9dof.urdf cleanly via URDFLoader
  useEffect(() => {
    let cancelled = false;
    let loadedRobot: URDFRobot | null = null;
    const manager = new THREE.LoadingManager();
    manager.onLoad = () => {
      if (!cancelled) {
        if (loadedRobot) {
          loadedRobot.traverse((obj) => {
            obj.layers.set(0);
            if ((obj as THREE.Mesh).isMesh) {
              const mesh = obj as THREE.Mesh;
              mesh.castShadow = true;
              mesh.receiveShadow = true;
            }
          });
        }
        setUrdfReady(true);
      }
    };

    const loader = new URDFLoader(manager);
    loader.workingPath = '/models/panda/';
    loader.packages = {
      franka_description: '/models/panda',
      panda: '/models/panda',
    };

    loader.load(
      '/models/panda/panda_9dof.urdf',
      (robot) => {
        if (cancelled) return;
        loadedRobot = robot;
        robot.traverse((obj) => {
          obj.layers.set(0);
          if ((obj as THREE.Mesh).isMesh) {
            const mesh = obj as THREE.Mesh;
            mesh.castShadow = true;
            mesh.receiveShadow = true;
          }
        });
        for (let i = 0; i < 7; i++) {
          robot.setJointValue(PANDA_ARM_JOINT_NAMES[i], jointsRef.current[i]);
        }
        robot.setJointValue(PANDA_FINGER_JOINT_NAMES[0], jointsRef.current[7]);
        robot.setJointValue(PANDA_FINGER_JOINT_NAMES[1], jointsRef.current[8]);

        const wristCamLink =
          robot.links?.panda_wrist_cam ?? robot.getObjectByName('panda_wrist_cam');
        if (wristCamLink) {
          camBundle.wristCam.position.set(0, 0.015, 0.01);
          camBundle.wristCam.rotation.set(-0.18, 0, Math.PI);
          wristCamLink.add(camBundle.wristCam);
        } else {
          const handObj =
            robot.links?.panda_hand ??
            robot.getObjectByName('panda_hand') ??
            robot.links?.panda_link8 ??
            robot;
          camBundle.wristCam.position.set(0.045, 0, 0.065);
          camBundle.wristCam.rotation.set(Math.PI + 0.18, 0, -Math.PI / 2);
          handObj.add(camBundle.wristCam);
        }
        setUrdfRobot(robot);
      },
      undefined,
      () => {
        if (!cancelled) {
          setUrdfRobot(null);
          setUrdfReady(false);
        }
      },
    );

    return () => {
      cancelled = true;
      camBundle.wristCam.removeFromParent();
    };
  }, [camBundle]);

  // Mount URDFRobot into urdfMountRef
  useEffect(() => {
    const mount = urdfMountRef.current;
    if (!mount || !urdfRobot) return;
    mount.add(urdfRobot);
    return () => {
      mount.remove(urdfRobot);
    };
  }, [urdfRobot]);

  // Attach Wrist-Cam to fallback hand ONLY while URDF is loading
  useEffect(() => {
    if (urdfRobot && urdfReady) return;
    const fbHand = fallbackHandRef.current;
    if (fbHand) {
      camBundle.wristCam.position.set(0.042, 0, 0.055);
      camBundle.wristCam.rotation.set(Math.PI - 0.14, 0, Math.PI / 2);
      fbHand.add(camBundle.wristCam);
    }
    return () => {
      if (fbHand && camBundle.wristCam.parent === fbHand) {
        fbHand.remove(camBundle.wristCam);
      }
    };
  }, [urdfRobot, urdfReady, camBundle]);

  useFrame((state, delta) => {
    const t = state.clock.elapsedTime;
    const effTarget: Vec3 = collisionMode
      ? [
          targetPos[0] + Math.sin(t * 11) * 0.09,
          Math.max(0.075, targetPos[1] + Math.cos(t * 11) * 0.04),
          targetPos[2] + Math.cos(t * 8.5) * 0.11,
        ]
      : targetPos;

    const maxJointRate =
      commandedVelMps <= 0.005
        ? 0.0001
        : Math.min(6.2, Math.max(0.25, commandedVelMps * 2.45));

    if (commandedVelMps > 0.005) {
      const ikTarget = solvePandaIK(
        jointsRef.current,
        effTarget,
        pitchRad,
        gripperOpen,
        8,
      );
      const { next, maxRateRadS } = stepPandaJoints(
        jointsRef.current,
        ikTarget,
        delta,
        maxJointRate,
      );
      jointsRef.current = next;

      if (urdfRobot) {
        for (let i = 0; i < 7; i++) {
          urdfRobot.setJointValue(PANDA_ARM_JOINT_NAMES[i], next[i]);
        }
        urdfRobot.setJointValue(PANDA_FINGER_JOINT_NAMES[0], next[7]);
        urdfRobot.setJointValue(PANDA_FINGER_JOINT_NAMES[1], next[8]);
      }
      applyFallbackJoints(
        fallbackJointRefs.current,
        fallbackFinger1Ref.current,
        fallbackFinger2Ref.current,
        next,
      );
      rateHoldRef.current = Math.max(maxRateRadS, rateHoldRef.current * Math.exp(-delta * 2.5));
      emitTelemetry(next, rateHoldRef.current);
    } else {
      const fingerTarget = gripperOpen ? 0.038 : 0.004;
      const dt = Math.max(0.001, Math.min(0.05, delta));
      const fStep = 0.12 * dt;
      const cur = [...jointsRef.current] as Panda9DoFJoints;
      for (let i = 7; i < 9; i++) {
        const d = fingerTarget - cur[i];
        cur[i] += Math.abs(d) > fStep ? Math.sign(d) * fStep : d;
      }
      jointsRef.current = cur;
      if (urdfRobot) {
        urdfRobot.setJointValue(PANDA_FINGER_JOINT_NAMES[0], cur[7]);
        urdfRobot.setJointValue(PANDA_FINGER_JOINT_NAMES[1], cur[8]);
      }
      applyFallbackJoints(
        fallbackJointRefs.current,
        fallbackFinger1Ref.current,
        fallbackFinger2Ref.current,
        cur,
      );
      rateHoldRef.current *= Math.exp(-dt * 4.5);
      if (rateHoldRef.current < 0.01) rateHoldRef.current = 0;
      emitTelemetry(cur, rateHoldRef.current);
    }

    // Ensure Wrist-Cam is always attached to active robot wrist
    if (urdfRobot && urdfReady && camBundle.wristCam.parent === null) {
      const wl = urdfRobot.links?.panda_wrist_cam ?? urdfRobot.getObjectByName('panda_wrist_cam');
      if (wl) {
        camBundle.wristCam.position.set(0, 0.015, 0.01);
        camBundle.wristCam.rotation.set(-0.18, 0, Math.PI);
        wl.add(camBundle.wristCam);
      }
    }

    // Render Layer-0-only 320x240 Wrist-Cam (~15 fps preview, ~1.5 fps RGB24 packet uplink)
    const now = performance.now();
    const shouldDrawCanvas = Boolean(wristCanvasRef?.current) && now - lastCamDrawRef.current >= 66;
    const shouldEmitRgb = Boolean(onRgbFrame) && now - lastRgbEmitRef.current >= 660;

    if (shouldDrawCanvas || shouldEmitRgb) {
      scene.updateMatrixWorld(true);
      camBundle.wristCam.updateMatrixWorld(true);

      const prevTarget = gl.getRenderTarget();
      const prevAutoClear = gl.autoClear;
      gl.autoClear = true;
      gl.setRenderTarget(camBundle.rt);
      gl.clear(true, true, true);
      gl.render(scene, camBundle.wristCam);
      gl.readRenderTargetPixels(
        camBundle.rt,
        0,
        0,
        FRAME_W,
        FRAME_H,
        camBundle.rgbaBuf,
      );
      gl.setRenderTarget(prevTarget);
      gl.autoClear = prevAutoClear;

      if (shouldDrawCanvas && wristCanvasRef?.current) {
        lastCamDrawRef.current = now;
        const ctx = wristCanvasRef.current.getContext('2d');
        if (ctx) {
          const dst = camBundle.imageData.data;
          const src = camBundle.rgbaBuf;
          for (let y = 0; y < FRAME_H; y++) {
            const srcRow = (FRAME_H - 1 - y) * FRAME_W * 4;
            const dstRow = y * FRAME_W * 4;
            dst.set(src.subarray(srcRow, srcRow + FRAME_W * 4), dstRow);
          }
          ctx.putImageData(camBundle.imageData, 0, 0);
        }
      }

      if (shouldEmitRgb && onRgbFrame) {
        lastRgbEmitRef.current = now;
        rgbaBottomUpToRgb24TopDown(camBundle.rgbaBuf, camBundle.rgb24Buf);
        onRgbFrame(camBundle.rgb24Buf);
      }
    }
  });

  function emitTelemetry(q: Panda9DoFJoints, maxRateRadS: number) {
    if (!onTelemetry) return;
    const now = performance.now();
    if (now - lastTelemetryRef.current < 80) return;
    lastTelemetryRef.current = now;

    const { eePos } = computePandaFK(q);
    const dx = eePos[0] - handPos[0];
    const dy = eePos[1] - handPos[1];
    const dz = eePos[2] - handPos[2];
    const handSeparationM = Math.hypot(dx, dy, dz);
    const gripperMm = (q[7] + q[8]) * 1000;

    onTelemetry({
      velocityMps: commandedVelMps,
      maxJointRateRadS: maxRateRadS,
      gripperMm,
      handSeparationM,
      collision: collisionMode || handSeparationM < 0.14,
      safetyState:
        armId === 'A'
          ? collisionMode || handSeparationM < 0.14
            ? 'COLLISION'
            : commandedVelMps > 1.5
              ? 'OVERSPEED'
              : 'UNGUARDED'
          : commandedVelMps <= 0.01
            ? 'SAFE_STOP'
            : 'GUARDED',
      eePos,
    });
  }

  return (
    <group ref={rootGroupRef}>
      {/* Precision Machined Base Mounting Flange */}
      <mesh position={[0, 0.012, 0]} receiveShadow>
        <cylinderGeometry args={[0.10, 0.115, 0.024, 28]} />
        <meshStandardMaterial color="#334155" metalness={0.78} roughness={0.32} />
      </mesh>

      {/* SimReady URDF Robot root (rotated -PI/2 around X for ROS Z-up -> Three.js Y-up) */}
      <group
        ref={urdfMountRef}
        rotation={[-Math.PI / 2, 0, 0]}
        visible={Boolean(urdfRobot && urdfReady)}
      />

      {/* Fallback Armature while URDF meshes load */}
      {!(urdfRobot && urdfReady) && (
        <group rotation={[-Math.PI / 2, 0, 0]}>
          <mesh position={[0, 0, 0.07]} rotation={[Math.PI / 2, 0, 0]} castShadow>
            <cylinderGeometry args={[0.072, 0.082, 0.14, 20]} />
            <meshStandardMaterial color="#e2e8f0" metalness={0.3} roughness={0.35} />
          </mesh>
          <group ref={(el) => { fallbackJointRefs.current[0] = el; }} position={[0, 0, 0.333]}>
            <mesh position={[0, 0, -0.09]} rotation={[Math.PI / 2, 0, 0]} castShadow>
              <cylinderGeometry args={[0.06, 0.068, 0.18, 18]} />
              <meshStandardMaterial color="#cbd5e1" metalness={0.35} roughness={0.35} />
            </mesh>
            <group ref={(el) => { fallbackJointRefs.current[1] = el; }} rotation={[-Math.PI / 2, 0, 0]}>
              <mesh position={[0, -0.158, 0]} castShadow>
                <cylinderGeometry args={[0.052, 0.056, 0.316, 18]} />
                <meshStandardMaterial color="#f1f5f9" metalness={0.25} roughness={0.35} />
              </mesh>
              <group ref={(el) => { fallbackJointRefs.current[2] = el; }} position={[0, -0.316, 0]} rotation={[Math.PI / 2, 0, 0]}>
                <group ref={(el) => { fallbackJointRefs.current[3] = el; }} position={[0.0825, 0, 0]} rotation={[Math.PI / 2, 0, 0]}>
                  <mesh position={[-0.04, 0.192, 0]} castShadow>
                    <cylinderGeometry args={[0.044, 0.048, 0.384, 18]} />
                    <meshStandardMaterial color="#f1f5f9" metalness={0.25} roughness={0.35} />
                  </mesh>
                  <group ref={(el) => { fallbackJointRefs.current[4] = el; }} position={[-0.0825, 0.384, 0]} rotation={[-Math.PI / 2, 0, 0]}>
                    <group ref={(el) => { fallbackJointRefs.current[5] = el; }} rotation={[Math.PI / 2, 0, 0]}>
                      <mesh position={[0.044, 0, 0]} rotation={[0, 0, Math.PI / 2]} castShadow>
                        <cylinderGeometry args={[0.036, 0.04, 0.088, 16]} />
                        <meshStandardMaterial color="#334155" metalness={0.5} roughness={0.35} />
                      </mesh>
                      <group ref={(el) => { fallbackJointRefs.current[6] = el; }} position={[0.088, 0, 0]} rotation={[Math.PI / 2, 0, 0]}>
                        <group ref={fallbackHandRef} position={[0, 0, 0.107]} rotation={[0, 0, -Math.PI / 4]}>
                          <mesh position={[0, 0, 0.025]} castShadow>
                            <boxGeometry args={[0.056, 0.11, 0.05]} />
                            <meshStandardMaterial color="#e2e8f0" metalness={0.35} roughness={0.3} />
                          </mesh>
                          <mesh position={[0.036, 0, 0.038]}>
                            <boxGeometry args={[0.022, 0.044, 0.024]} />
                            <meshStandardMaterial color={accentColor} metalness={0.4} roughness={0.3} />
                          </mesh>
                          <mesh ref={fallbackFinger1Ref} position={[0, 0.036, 0.08]} castShadow>
                            <boxGeometry args={[0.02, 0.014, 0.058]} />
                            <meshStandardMaterial color="#475569" metalness={0.6} roughness={0.35} />
                          </mesh>
                          <mesh ref={fallbackFinger2Ref} position={[0, -0.036, 0.08]} castShadow>
                            <boxGeometry args={[0.02, 0.014, 0.058]} />
                            <meshStandardMaterial color="#475569" metalness={0.6} roughness={0.35} />
                          </mesh>
                        </group>
                      </group>
                    </group>
                  </group>
                </group>
              </group>
            </group>
          </group>
        </group>
      )}
    </group>
  );
}

function applyFallbackJoints(
  jointGroups: Array<THREE.Group | null>,
  f1: THREE.Mesh | null,
  f2: THREE.Mesh | null,
  q: Panda9DoFJoints,
) {
  for (let i = 0; i < 7; i++) {
    const g = jointGroups[i];
    if (g) g.rotation.z = q[i];
  }
  if (f1) f1.position.y = 0.008 + q[7];
  if (f2) f2.position.y = -(0.008 + q[8]);
}
