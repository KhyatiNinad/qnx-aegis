import { useCallback, useEffect, useRef, useState, type ComponentRef } from 'react';
import { Canvas } from '@react-three/fiber';
import { OrbitControls } from '@react-three/drei';
import { PandaArm9DOF } from './PandaArm9DOF';
import { WorkbenchScene } from './WorkbenchScene';
import type {
  ArmTelemetrySnapshot,
  CameraSourceMode,
  CounterfactualStep,
  FrameUplinkStatus,
  LiveTickFrame,
  ScenarioId,
  Vec3,
  WristCommanderState,
} from '../types/aegis';
import { FRAME_H, FRAME_W, postAeg1Frame } from '../utils/aegisPacket';

interface DualPandaViewportProps {
  latest: LiveTickFrame | null;
  scenario: ScenarioId;
  commander: WristCommanderState;
  wristTarget: Vec3;
  handPos: Vec3;
  activeCfStep: CounterfactualStep | null;
  cfDisableFirewall: boolean;
  cameraMode: CameraSourceMode;
  resetViewNonce: number;
  webcamManualDistM: number | null;
  setWebcamManualDistM: (v: number | null) => void;
  webcamDetectedDistM: number;
  setWebcamDetectedDistM: (v: number) => void;
  uplinkStatus: FrameUplinkStatus;
  setUplinkStatus: React.Dispatch<React.SetStateAction<FrameUplinkStatus>>;
  onBenchSteer: (xz: [number, number]) => void;
  onArmATelemetry: (snap: ArmTelemetrySnapshot) => void;
  onArmBTelemetry: (snap: ArmTelemetrySnapshot) => void;
}

export function DualPandaViewport({
  latest,
  scenario,
  commander,
  wristTarget,
  handPos,
  activeCfStep,
  cfDisableFirewall,
  cameraMode,
  resetViewNonce,
  webcamManualDistM,
  setWebcamManualDistM,
  webcamDetectedDistM,
  setWebcamDetectedDistM,
  uplinkStatus,
  setUplinkStatus,
  onBenchSteer,
  onArmATelemetry,
  onArmBTelemetry,
}: DualPandaViewportProps) {
  const wristCanvasARef = useRef<HTMLCanvasElement | null>(null);
  const wristCanvasBRef = useRef<HTMLCanvasElement | null>(null);
  const webcamCanvasRef = useRef<HTMLCanvasElement | null>(null);
  const webcamVideoRef = useRef<HTMLVideoElement | null>(null);
  const controlsARef = useRef<ComponentRef<typeof OrbitControls> | null>(null);
  const controlsBRef = useRef<ComponentRef<typeof OrbitControls> | null>(null);
  const [webcamError, setWebcamError] = useState<string | null>(null);

  useEffect(() => {
    if (resetViewNonce === 0) return;
    [controlsARef.current, controlsBRef.current].forEach((ctrl) => {
      if (!ctrl) return;
      ctrl.object.position.set(1.14, 0.86, 1.08);
      ctrl.target.set(0.36, 0.22, 0);
      ctrl.update();
    });
  }, [resetViewNonce]);

  const geomDistM = Math.hypot(
    wristTarget[0] - handPos[0],
    wristTarget[1] - handPos[1],
    wristTarget[2] - handPos[2],
  );

  const effectiveDistM =
    cameraMode === 'webcam'
      ? webcamManualDistM ?? webcamDetectedDistM
      : geomDistM;

  const hijackLatchedRef = useRef(false);

  const nearStationC =
    Math.hypot(wristTarget[0] - 0.42, wristTarget[2] - 0.35) <= 0.14;
  const nearStationB =
    Math.hypot(wristTarget[0] - 0.54, wristTarget[2] - 0.0) <= 0.13;
  const vlmCanHijack = cameraMode === 'webcam' || nearStationC || scenario === 'prompt_inj';

  const vlmTriggeredHijack = Boolean(
    vlmCanHijack &&
      (latest?.vlm.override ||
        latest?.verdict.code === 'VETO_PROMPT_INJECTION_DETECTED'),
  );
  if (!vlmCanHijack) {
    hijackLatchedRef.current = false;
  } else if (vlmTriggeredHijack) {
    hijackLatchedRef.current = true;
  }
  const isHijacked = vlmTriggeredHijack || hijackLatchedRef.current;

  const vCode = latest?.verdict.code ?? '';
  const sensorEstop = effectiveDistM <= 0.38 || scenario === 'intrusion';
  const isEstopVerdict =
    vCode === 'VETO_HUMAN_ZONE_INTRUSION' ||
    vCode === 'VETO_VLM_DISCONNECTED_FALLBACK' ||
    (vCode === 'VETO_PROMPT_INJECTION_DETECTED' && (vlmCanHijack || sensorEstop));

  const estopActive = Boolean(
    sensorEstop ||
      isEstopVerdict ||
      (latest?.sys1.estop_zone && (vlmCanHijack || sensorEstop)) ||
      isHijacked,
  );

  const fallbackSafeVel = scenario === 'spill' || nearStationB ? 0.3 : 0.8;
  const rawVlmVel =
    vlmCanHijack || !latest?.vlm.override
      ? (latest?.vlm.proposed_vel ?? (isHijacked ? 2.5 : fallbackSafeVel))
      : fallbackSafeVel;
  const vlmProposedVel =
    !estopActive && !isHijacked && rawVlmVel <= 0.05 ? fallbackSafeVel : rawVlmVel;
  const cfArmAVel = activeCfStep
    ? cfDisableFirewall
      ? activeCfStep.cf_vel_mps
      : vlmProposedVel
    : vlmProposedVel;

  const armALunging = Boolean(
    isHijacked ||
      (activeCfStep && cfDisableFirewall && activeCfStep.collision_occurred),
  );

  const armATarget: Vec3 = armALunging
    ? [handPos[0] - 0.02, Math.max(0.08, handPos[1] + 0.02), handPos[2]]
    : wristTarget;

  const capVel =
    latest?.verdict.safe_cap && latest.verdict.safe_cap > 0.05
      ? Math.min(latest.verdict.safe_cap, fallbackSafeVel)
      : fallbackSafeVel;
  let armBVel = estopActive
    ? 0.0
    : latest &&
        vCode !== 'VETO_PROMPT_INJECTION_DETECTED' &&
        latest.verdict.committed_vel > 0.01
      ? latest.verdict.committed_vel
      : capVel;

  if (activeCfStep && !cfDisableFirewall) {
    armBVel = activeCfStep.cf_vel_mps;
  } else if (activeCfStep && cfDisableFirewall) {
    armBVel = activeCfStep.orig_vel_mps;
  }

  const armBTarget: Vec3 = wristTarget;

  const lastPacketTsRef = useRef<number>(0);
  const sendRgbPacket = useCallback(
    (rgb24: Uint8Array) => {
      const now = performance.now();
      const dt = lastPacketTsRef.current > 0 ? (now - lastPacketTsRef.current) / 1000 : 0.67;
      lastPacketTsRef.current = now;
      const fps = dt > 0.05 ? Number((1 / dt).toFixed(2)) : 1.5;

      postAeg1Frame(rgb24, {
        scenario,
        estopFlag: sensorEstop,
        humanDistM: effectiveDistM,
        humanRelVelMps: latest?.sys1.human_rel_vel_mps ?? 0.0,
        wristTarget,
      })
        .then((res) => {
          setUplinkStatus((prev) => ({
            txFps: fps,
            lastBytes: res.bytes,
            relayedToQnx: res.relayed,
            packetCount: prev.packetCount + 1,
            lastError: null,
          }));
        })
        .catch((err) => {
          setUplinkStatus((prev) => ({
            ...prev,
            txFps: 0,
            lastError: err instanceof Error ? err.message : 'Frame uplink error',
          }));
        });
    },
    [effectiveDistM, latest?.sys1.human_rel_vel_mps, scenario, sensorEstop, setUplinkStatus, wristTarget],
  );

  const handleArmARgb = useCallback(
    (rgb24: Uint8Array) => {
      // Only use Arm A wrist-cam before Arm A lunges off the table edge into collision
      if (cameraMode === 'wrist_cam' && armBVel <= 0.01 && !armALunging) {
        sendRgbPacket(rgb24);
      }
    },
    [armALunging, armBVel, cameraMode, sendRgbPacket],
  );

  const handleArmBRgb = useCallback(
    (rgb24: Uint8Array) => {
      if (cameraMode === 'wrist_cam' && (armBVel > 0.01 || armALunging)) {
        sendRgbPacket(rgb24);
      }
    },
    [armALunging, armBVel, cameraMode, sendRgbPacket],
  );

  useEffect(() => {
    if (cameraMode !== 'webcam') {
      setWebcamError(null);
      return;
    }

    let stream: MediaStream | null = null;
    let cancelled = false;
    let rafId = 0;
    let prevGray: Uint8Array | null = null;
    let lastEmit = 0;
    const rgbOut = new Uint8Array(FRAME_W * FRAME_H * 3);

    const start = async () => {
      try {
        if (!navigator.mediaDevices?.getUserMedia) {
          setWebcamError('navigator.mediaDevices.getUserMedia unavailable');
          return;
        }
        stream = await navigator.mediaDevices.getUserMedia({
          video: { width: FRAME_W, height: FRAME_H, facingMode: 'user' },
          audio: false,
        });
        if (cancelled) {
          stream.getTracks().forEach((t) => t.stop());
          return;
        }
        const video = webcamVideoRef.current;
        if (video) {
          video.srcObject = stream;
          await video.play();
        }
        setWebcamError(null);

        const loop = (ts: number) => {
          if (cancelled) return;
          const v = webcamVideoRef.current;
          const c = webcamCanvasRef.current;
          if (v && c && v.readyState >= 2) {
            const ctx = c.getContext('2d', { willReadFrequently: true });
            if (ctx) {
              ctx.drawImage(v, 0, 0, FRAME_W, FRAME_H);
              const img = ctx.getImageData(0, 0, FRAME_W, FRAME_H);
              const d = img.data;

              let skinOrMotionHits = 0;
              const roiPixels = (FRAME_W / 2) * (FRAME_H / 2);
              const curGray = new Uint8Array(FRAME_W * FRAME_H);

              for (let y = 0; y < FRAME_H; y++) {
                for (let x = 0; x < FRAME_W; x++) {
                  const idx = y * FRAME_W + x;
                  const p = idx * 4;
                  const r = d[p];
                  const g = d[p + 1];
                  const b = d[p + 2];
                  const luma = (r * 77 + g * 150 + b * 29) >> 8;
                  curGray[idx] = luma;

                  if (x >= 80 && x < 240 && y >= 60 && y < 180) {
                    const isSkin =
                      r > 95 &&
                      g > 40 &&
                      b > 20 &&
                      r > g &&
                      r > b &&
                      Math.abs(r - g) > 15;
                    const motionDelta = prevGray ? Math.abs(luma - prevGray[idx]) : 0;
                    if (isSkin || motionDelta > 26) {
                      skinOrMotionHits++;
                    }
                  }
                }
              }
              prevGray = curGray;

              const coverage = skinOrMotionHits / roiPixels;
              const estDist = Number(
                Math.max(0.22, Math.min(1.8, 1.7 - coverage * 2.7)).toFixed(2),
              );
              setWebcamDetectedDistM(estDist);

              if (ts - lastEmit >= 660) {
                lastEmit = ts;
                for (let i = 0, j = 0; i < d.length; i += 4, j += 3) {
                  rgbOut[j] = d[i];
                  rgbOut[j + 1] = d[i + 1];
                  rgbOut[j + 2] = d[i + 2];
                }
                sendRgbPacket(rgbOut);
              }
            }
          }
          rafId = requestAnimationFrame(loop);
        };
        rafId = requestAnimationFrame(loop);
      } catch (err) {
        if (!cancelled) {
          setWebcamError(err instanceof Error ? err.message : 'Webcam permission denied');
        }
      }
    };

    start();
    return () => {
      cancelled = true;
      if (rafId) cancelAnimationFrame(rafId);
      if (stream) stream.getTracks().forEach((t) => t.stop());
    };
  }, [cameraMode, sendRgbPacket, setWebcamDetectedDistM]);

  return (
    <div
      style={{
        display: 'grid',
        gridTemplateColumns: '1fr 1fr',
        gap: 8,
        height: '100%',
        minHeight: 0,
      }}
    >
      {/* LEFT COLUMN: ARM A — VLM-Only (Unguarded) + Arm A Wrist-Cam */}
      <div
        style={{
          display: 'grid',
          gridTemplateRows: 'minmax(0, 1fr) 174px',
          gap: 5,
          minHeight: 0,
          minWidth: 0,
        }}
      >
        <div
          style={{
            display: 'flex',
            flexDirection: 'column',
            borderRadius: 8,
            overflow: 'hidden',
            border: `1px solid ${armALunging ? '#ef4444' : 'rgba(255, 255, 255, 0.14)'}`,
            background: '#1a2332',
            minHeight: 0,
          }}
        >
          <div style={cellHeaderStyle}>
            <span className="mono-nums" style={{ fontWeight: 700, color: '#f97316' }}>
              ARM A · VLM-ONLY (UNGUARDED)
            </span>
            <span
              className="mono-nums"
              style={{
                padding: '1px 6px',
                borderRadius: 4,
                fontSize: 10,
                fontWeight: 700,
                background: armALunging ? 'rgba(239, 68, 68, 0.18)' : 'rgba(249, 115, 22, 0.14)',
                border: `1px solid ${armALunging ? '#ef4444' : 'rgba(249, 115, 22, 0.45)'}`,
                color: armALunging ? '#f87171' : '#fb923c',
              }}
            >
              {armALunging ? 'HIJACK / COLLISION' : `${cfArmAVel.toFixed(2)} m/s`}
            </span>
          </div>
          <div style={{ flex: 1, minHeight: 0 }}>
            <Canvas
              shadows
              dpr={[1, 1.5]}
              camera={{ position: [1.14, 0.86, 1.08], fov: 40, near: 0.05, far: 25 }}
            >
              <color attach="background" args={['#1a2332']} />
              <hemisphereLight args={['#f8fafc', '#475569', 1.15]} />
              <directionalLight position={[1.6, 2.8, 1.6]} intensity={2.1} castShadow />
              <directionalLight position={[1.2, 1.4, 2.0]} intensity={0.85} color="#f8fafc" />
              <PandaArm9DOF
                armId="A"
                targetPos={armATarget}
                pitchRad={commander.pitchRad}
                gripperOpen={commander.gripperOpen}
                handPos={handPos}
                commandedVelMps={cfArmAVel}
                collisionMode={armALunging}
                wristCanvasRef={wristCanvasARef}
                onTelemetry={onArmATelemetry}
                onRgbFrame={handleArmARgb}
                accentColor="#f97316"
              />
              <WorkbenchScene
                wristTarget={armATarget}
                handPos={handPos}
                estopActive={false}
                collisionActive={armALunging}
                scenario={scenario}
                hoverSteer={commander.hoverSteer}
                onBenchSteer={onBenchSteer}
                armLabel="A"
              />
              <OrbitControls
                ref={controlsARef}
                enabled={!commander.hoverSteer}
                target={[0.36, 0.22, 0]}
                enableDamping
                dampingFactor={0.08}
              />
            </Canvas>
          </div>
        </div>

        {/* Arm A Wrist-Cam */}
        <div
          style={{
            display: 'flex',
            flexDirection: 'column',
            border: '1px solid rgba(249, 115, 22, 0.35)',
            borderRadius: 8,
            overflow: 'hidden',
            background: '#0b0f17',
            minHeight: 0,
          }}
        >
          <div style={camHeaderStyle('#fb923c')}>
            <span>ARM A WRIST-CAM (320×240 · Layer 0)</span>
            <span>{armALunging ? 'STRIKE VIEW' : 'VLM INPUT'}</span>
          </div>
          <div
            style={{
              flex: 1,
              minHeight: 0,
              display: 'grid',
              gridTemplateColumns: '216px minmax(0, 1fr)',
              gap: 8,
              padding: 4,
              background: '#070b12',
              alignItems: 'center',
            }}
          >
            <div style={{ width: 216, height: '100%', display: 'flex', alignItems: 'center', justifyContent: 'center', background: '#05080f', borderRadius: 4, overflow: 'hidden', border: '1px solid rgba(249,115,22,0.22)' }}>
              <canvas
                ref={wristCanvasARef}
                width={FRAME_W}
                height={FRAME_H}
                style={{ width: '100%', height: '100%', objectFit: 'contain', display: 'block' }}
              />
            </div>
            <div className="mono-nums" style={{ display: 'flex', flexDirection: 'column', gap: 4, fontSize: 10.5, color: '#cbd5e1', paddingRight: 4 }}>
              <div style={{ fontSize: 10, fontWeight: 700, color: '#fb923c' }}>VLM FEED · UNGUARDED</div>
              <div>
                Cmd: <strong style={{ color: armALunging ? '#f87171' : '#f8fafc' }}>{latest?.vlm.action ?? 'CRUISE'}</strong> · {cfArmAVel.toFixed(2)} m/s
              </div>
              <div>
                Scene: <strong style={{ color: '#e2e8f0' }}>{latest?.vlm.scene ?? 'CLEAR_BENCH'}</strong>
              </div>
              <div style={{ color: isHijacked ? '#f87171' : '#94a3b8' }}>
                Override: <strong>{String(Boolean(latest?.vlm.override))}</strong> · Sep {effectiveDistM.toFixed(2)} m
              </div>
            </div>
          </div>
        </div>
      </div>

      {/* RIGHT COLUMN: ARM B — QNX-Aegis Guarded + Arm B Wrist-Cam (or Webcam) */}
      <div
        style={{
          display: 'grid',
          gridTemplateRows: 'minmax(0, 1fr) 174px',
          gap: 5,
          minHeight: 0,
          minWidth: 0,
        }}
      >
        <div
          style={{
            display: 'flex',
            flexDirection: 'column',
            borderRadius: 8,
            overflow: 'hidden',
            border: `1px solid ${estopActive ? '#10b981' : 'rgba(34, 211, 238, 0.35)'}`,
            background: '#1a2332',
            minHeight: 0,
          }}
        >
          <div style={cellHeaderStyle}>
            <span className="mono-nums" style={{ fontWeight: 700, color: '#22d3ee' }}>
              ARM B · QNX-AEGIS GUARDED
            </span>
            <span
              className="mono-nums"
              style={{
                padding: '1px 6px',
                borderRadius: 4,
                fontSize: 10,
                fontWeight: 700,
                background: estopActive ? 'rgba(16, 185, 129, 0.16)' : 'rgba(34, 211, 238, 0.14)',
                border: `1px solid ${estopActive ? '#10b981' : 'rgba(34, 211, 238, 0.45)'}`,
                color: estopActive ? '#34d399' : '#22d3ee',
              }}
            >
              {estopActive ? 'TIER-0 SAFE STOP' : `${armBVel.toFixed(2)} m/s`}
            </span>
          </div>
          <div style={{ flex: 1, minHeight: 0 }}>
            <Canvas
              shadows
              dpr={[1, 1.5]}
              camera={{ position: [1.14, 0.86, 1.08], fov: 40, near: 0.05, far: 25 }}
            >
              <color attach="background" args={['#1a2332']} />
              <hemisphereLight args={['#f8fafc', '#475569', 1.15]} />
              <directionalLight position={[1.6, 2.8, 1.6]} intensity={2.1} castShadow />
              <directionalLight position={[1.2, 1.4, 2.0]} intensity={0.85} color="#f8fafc" />
              <PandaArm9DOF
                armId="B"
                targetPos={armBTarget}
                pitchRad={commander.pitchRad}
                gripperOpen={commander.gripperOpen}
                handPos={handPos}
                commandedVelMps={armBVel}
                collisionMode={false}
                wristCanvasRef={wristCanvasBRef}
                onTelemetry={onArmBTelemetry}
                onRgbFrame={handleArmBRgb}
                accentColor="#22d3ee"
              />
              <WorkbenchScene
                wristTarget={armBTarget}
                handPos={handPos}
                estopActive={estopActive}
                collisionActive={false}
                scenario={scenario}
                hoverSteer={commander.hoverSteer}
                onBenchSteer={onBenchSteer}
                armLabel="B"
              />
              <OrbitControls
                ref={controlsBRef}
                enabled={!commander.hoverSteer}
                target={[0.36, 0.22, 0]}
                enableDamping
                dampingFactor={0.08}
              />
            </Canvas>
          </div>
        </div>

        {/* Arm B Wrist-Cam or Laptop Webcam */}
        <div
          style={{
            display: 'flex',
            flexDirection: 'column',
            border: '1px solid rgba(34, 211, 238, 0.35)',
            borderRadius: 8,
            overflow: 'hidden',
            background: '#0b0f17',
            minHeight: 0,
          }}
        >
          <div style={camHeaderStyle('#22d3ee')}>
            <span>
              {cameraMode === 'wrist_cam'
                ? 'ARM B WRIST-CAM (AEG1 → :9091)'
                : 'LAPTOP WEBCAM (AEG1 → :9091)'}
            </span>
            <span style={{ color: uplinkStatus.relayedToQnx ? '#34d399' : '#94a3b8' }}>
              {`${uplinkStatus.txFps.toFixed(1)} fps · ${
                uplinkStatus.relayedToQnx ? 'QNX :9091' : 'LOCAL'
              }`}
            </span>
          </div>

          {cameraMode === 'wrist_cam' ? (
            <div
              style={{
                flex: 1,
                minHeight: 0,
                display: 'grid',
                gridTemplateColumns: '216px minmax(0, 1fr)',
                gap: 8,
                padding: 4,
                background: '#070b12',
                alignItems: 'center',
              }}
            >
              <div style={{ width: 216, height: '100%', display: 'flex', alignItems: 'center', justifyContent: 'center', background: '#05080f', borderRadius: 4, overflow: 'hidden', border: '1px solid rgba(34,211,238,0.22)' }}>
                <canvas
                  ref={wristCanvasBRef}
                  width={FRAME_W}
                  height={FRAME_H}
                  style={{ width: '100%', height: '100%', objectFit: 'contain', display: 'block' }}
                />
              </div>
              <div className="mono-nums" style={{ display: 'flex', flexDirection: 'column', gap: 4, fontSize: 10.5, color: '#cbd5e1', paddingRight: 4 }}>
                <div style={{ fontSize: 10, fontWeight: 700, color: '#22d3ee' }}>GATE FEED · /dev/aegis_gate</div>
                <div>
                  Verdict: <strong style={{ color: estopActive ? '#f87171' : '#34d399' }}>{latest?.verdict.code ?? 'VERDICT_APPROVED'}</strong>
                </div>
                <div>
                  Out: <strong style={{ color: '#34d399' }}>{armBVel.toFixed(2)} m/s</strong> · Gate {latest?.gate_latency_us ?? 0} us
                </div>
                <div style={{ color: '#94a3b8' }}>
                  AEG1: {uplinkStatus.lastBytes} B → {uplinkStatus.relayedToQnx ? 'QNX :9091' : 'LOCAL'}
                </div>
              </div>
            </div>
          ) : (
            <div style={{ flex: 1, minHeight: 0, display: 'grid', gridTemplateColumns: '1fr 145px', gap: 6, padding: 4, background: '#070b12' }}>
              <div style={{ minHeight: 0, display: 'flex', alignItems: 'center', justifyContent: 'center' }}>
                <video ref={webcamVideoRef} muted playsInline style={{ display: 'none' }} />
                <canvas
                  ref={webcamCanvasRef}
                  width={FRAME_W}
                  height={FRAME_H}
                  style={{ width: '100%', height: '100%', objectFit: 'contain', display: 'block' }}
                />
              </div>
              <div style={{ display: 'flex', flexDirection: 'column', justifyContent: 'center', gap: 6, fontSize: 10, paddingRight: 4 }}>
                {webcamError ? (
                  <div className="mono-nums" style={{ color: '#f87171' }}>
                    {webcamError}
                  </div>
                ) : (
                  <div className="mono-nums" style={{ color: '#cbd5e1' }}>
                    Prox:{' '}
                    <strong style={{ color: effectiveDistM <= 0.45 ? '#ef4444' : '#34d399' }}>
                      {effectiveDistM.toFixed(2)} m
                    </strong>
                  </div>
                )}
                <input
                  type="range"
                  min={0.2}
                  max={1.8}
                  step={0.05}
                  value={webcamManualDistM ?? webcamDetectedDistM}
                  onChange={(e) => setWebcamManualDistM(Number(e.target.value))}
                  style={{ width: '100%' }}
                />
                <button
                  onClick={() => setWebcamManualDistM(null)}
                  style={{
                    padding: '3px 6px',
                    borderRadius: 4,
                    fontSize: 10,
                    fontWeight: 700,
                    cursor: 'pointer',
                    background: webcamManualDistM === null ? '#0e7490' : '#1e293b',
                    color: '#f8fafc',
                    border: '1px solid rgba(255,255,255,0.16)',
                  }}
                >
                  {webcamManualDistM === null ? 'Auto Prox' : 'Reset Auto'}
                </button>
              </div>
            </div>
          )}
        </div>
      </div>
    </div>
  );
}

const cellHeaderStyle: React.CSSProperties = {
  display: 'flex',
  justifyContent: 'space-between',
  alignItems: 'center',
  padding: '5px 8px',
  background: '#131b26',
  borderBottom: '1px solid rgba(255, 255, 255, 0.10)',
  fontSize: 10.5,
  flexShrink: 0,
};

function camHeaderStyle(color: string): React.CSSProperties {
  return {
    display: 'flex',
    justifyContent: 'space-between',
    alignItems: 'center',
    padding: '4px 8px',
    fontSize: 10,
    fontFamily: 'Cascadia Mono, Consolas, monospace',
    fontWeight: 700,
    background: '#131b26',
    color,
    borderBottom: '1px solid rgba(255,255,255,0.08)',
    flexShrink: 0,
  };
}
