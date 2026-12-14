import { useCallback, useState } from 'react';
import { useQnxBridge } from './hooks/useQnxBridge';
import { DualPandaViewport } from './components/DualPandaViewport';
import { WristCommander } from './components/WristCommander';
import { TelemetryComparison } from './components/TelemetryComparison';
import { VlmGateInspector } from './components/VlmGateInspector';
import { QnxOscilloscope } from './components/QnxOscilloscope';
import { AegisScrubber } from './components/AegisScrubber';
import type { ArmTelemetrySnapshot } from './types/aegis';

const DEFAULT_SNAP: ArmTelemetrySnapshot = {
  velocityMps: 0,
  maxJointRateRadS: 0,
  gripperMm: 72,
  handSeparationM: 0.45,
  collision: false,
  safetyState: 'INITIALIZING',
  eePos: [0.42, 0.30, 0],
};

export default function App() {
  const {
    connected,
    paused,
    setPaused,
    tracePlaying,
    setTracePlaying,
    playbackSpeed,
    setPlaybackSpeed,
    history,
    latest,
    scrubIndex,
    setScrubIndex,
    verifyResult,
    cfResult,
    cfParams,
    setCfParams,
    cfStepIndex,
    setCfStepIndex,
    cfPlaying,
    setCfPlaying,
    activeCfStep,
    isReplaying,
    scenario,
    cartridge,
    commander,
    updateCommander,
    handPos,
    updateHandPos,
    effectiveWristTarget,
    effectiveHandPos,
    cameraMode,
    setCameraMode,
    webcamManualDistM,
    setWebcamManualDistM,
    webcamDetectedDistM,
    setWebcamDetectedDistM,
    uplinkStatus,
    setUplinkStatus,
    triggerScenario,
    loadCartridge,
    verifyChain,
    runTamperTest,
    restoreChain,
    runCounterfactual,
    clearCounterfactual,
  } = useQnxBridge();

  const [armATelem, setArmATelem] = useState<ArmTelemetrySnapshot>(DEFAULT_SNAP);
  const [armBTelem, setArmBTelem] = useState<ArmTelemetrySnapshot>(DEFAULT_SNAP);
  const [resetViewNonce, setResetViewNonce] = useState(0);

  const handleBenchSteer = useCallback(
    (xz: [number, number]) => {
      if (isReplaying) return;
      updateCommander({
        target: [xz[0], commander.target[1], xz[1]],
      });
    },
    [commander.target, isReplaying, updateCommander],
  );

  const activeCartridge =
    latest?.domain === 2
      ? 'automotive'
      : latest?.domain === 3
        ? 'medical'
        : cartridge;

  return (
    <div
      style={{
        height: '100vh',
        overflow: 'hidden',
        background: 'linear-gradient(155deg, #0b0f17 0%, #131b26 100%)',
        color: '#f8fafc',
        padding: '6px 8px',
        display: 'grid',
        gridTemplateRows: '38px minmax(0, 1fr) 94px',
        gap: 6,
      }}
    >
      {/* Row 1: Single-Line Header + Camera Source + Policy Cartridges */}
      <header
        style={{
          display: 'flex',
          justifyContent: 'space-between',
          alignItems: 'center',
          padding: '0 12px',
          borderRadius: 8,
          background: '#111827',
          border: '1px solid rgba(255, 255, 255, 0.12)',
          gap: 10,
        }}
      >
        <div style={{ display: 'flex', alignItems: 'center', gap: 10 }}>
          <svg width="20" height="22" viewBox="0 0 36 42" fill="none">
            <path
              d="M18 2L33 8V19C33 28.5 26.5 36.2 18 40C9.5 36.2 3 28.5 3 19V8L18 2Z"
              fill="#0b0f17"
              stroke="#f97316"
              strokeWidth="2.4"
            />
            <path
              d="M9.5 19.5C12.2 15.2 15 13.5 18 13.5C21 13.5 23.8 15.2 26.5 19.5C23.8 23.8 21 25.5 18 25.5C15 25.5 12.2 23.8 9.5 19.5Z"
              stroke="#22d3ee"
              strokeWidth="2"
            />
            <circle cx="18" cy="19.5" r="3" fill="#f97316" />
          </svg>
          <span style={{ fontSize: 15, fontWeight: 800, letterSpacing: '-0.2px' }}>QNX-Aegis</span>
          <span className="mono-nums" style={{ fontSize: 10.5, color: '#94a3b8' }}>
            QNX OS 8.0 · 9-DoF Panda · Grade C — QEMU Emulated
          </span>
        </div>

        <div style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
          <button
            onClick={() => setResetViewNonce((n) => n + 1)}
            style={hdrBtn(false, '#e2e8f0')}
            title="Reset 3D camera views for both Arm A and Arm B"
          >
            Reset View
          </button>
          <div style={{ display: 'flex', gap: 3, marginRight: 4 }}>
            <button onClick={() => setCameraMode('wrist_cam')} style={hdrBtn(cameraMode === 'wrist_cam', '#22d3ee')}>
              3D Wrist-Cam
            </button>
            <button onClick={() => setCameraMode('webcam')} style={hdrBtn(cameraMode === 'webcam', '#22d3ee')}>
              Webcam
            </button>
          </div>

          <div style={{ display: 'flex', gap: 3, marginRight: 6 }}>
            <button onClick={() => loadCartridge('robotics')} style={hdrBtn(activeCartridge === 'robotics', '#10b981')}>
              ISO 10218
            </button>
            <button onClick={() => loadCartridge('automotive')} style={hdrBtn(activeCartridge === 'automotive', '#22d3ee')}>
              Auto RSS
            </button>
            <button onClick={() => loadCartridge('medical')} style={hdrBtn(activeCartridge === 'medical', '#10b981')}>
              Medical
            </button>
          </div>

          {isReplaying && (
            <span className="mono-nums" style={statusBadge('#f97316')}>
              REPLAY
            </span>
          )}
          <span className="mono-nums" style={statusBadge(connected ? '#10b981' : '#f97316')}>
            {connected ? 'WS :9090 OK' : 'WS :9090 OFF'}
          </span>
        </div>
      </header>

      {/* Row 2: Main 3-Column Cockpit (Dual 9-DoF Cells + Right Telemetry/Inspector) */}
      <div
        style={{
          display: 'grid',
          gridTemplateColumns: 'minmax(0, 1fr) 410px',
          gap: 6,
          minHeight: 0,
          minWidth: 0,
        }}
      >
        <DualPandaViewport
          latest={latest}
          scenario={scenario}
          commander={commander}
          wristTarget={effectiveWristTarget}
          handPos={effectiveHandPos}
          activeCfStep={activeCfStep}
          cfDisableFirewall={cfParams.disableFirewall}
          cameraMode={cameraMode}
          resetViewNonce={resetViewNonce}
          webcamManualDistM={webcamManualDistM}
          setWebcamManualDistM={setWebcamManualDistM}
          webcamDetectedDistM={webcamDetectedDistM}
          setWebcamDetectedDistM={setWebcamDetectedDistM}
          uplinkStatus={uplinkStatus}
          setUplinkStatus={setUplinkStatus}
          onBenchSteer={handleBenchSteer}
          onArmATelemetry={setArmATelem}
          onArmBTelemetry={setArmBTelem}
        />

        <div style={{ display: 'flex', flexDirection: 'column', gap: 5, minHeight: 0, minWidth: 0 }}>
          <WristCommander
            commander={commander}
            onUpdateCommander={updateCommander}
            handPos={effectiveHandPos}
            onUpdateHandPos={updateHandPos}
            scenario={scenario}
            onSelectStation={triggerScenario}
            disabled={isReplaying}
          />
          <TelemetryComparison armA={armATelem} armB={armBTelem} latest={latest} />
          <VlmGateInspector
            latest={latest}
            scenario={scenario}
            wristTarget={effectiveWristTarget}
            handPos={effectiveHandPos}
          />
        </div>
      </div>

      {/* Row 3: Bottom Forensic & Oscilloscope Dock */}
      <div
        style={{
          display: 'grid',
          gridTemplateColumns: '1fr 2.2fr',
          gap: 6,
          minHeight: 0,
        }}
      >
        <QnxOscilloscope
          history={history}
          scrubIndex={scrubIndex}
          cfResult={cfResult}
          cfStepIndex={cfStepIndex}
        />
        <AegisScrubber
          history={history}
          paused={paused}
          setPaused={setPaused}
          tracePlaying={tracePlaying}
          setTracePlaying={setTracePlaying}
          playbackSpeed={playbackSpeed}
          setPlaybackSpeed={setPlaybackSpeed}
          scrubIndex={scrubIndex}
          setScrubIndex={setScrubIndex}
          verifyResult={verifyResult}
          cfResult={cfResult}
          cfParams={cfParams}
          setCfParams={setCfParams}
          cfStepIndex={cfStepIndex}
          setCfStepIndex={setCfStepIndex}
          cfPlaying={cfPlaying}
          setCfPlaying={setCfPlaying}
          activeCfStep={activeCfStep}
          onVerify={verifyChain}
          onTamperTest={runTamperTest}
          onRestoreChain={restoreChain}
          onRunCounterfactual={() => runCounterfactual()}
          onClearCounterfactual={clearCounterfactual}
        />
      </div>
    </div>
  );
}

function hdrBtn(active: boolean, accent: string): React.CSSProperties {
  return {
    padding: '4px 8px',
    borderRadius: 5,
    fontSize: 10.5,
    fontWeight: 700,
    cursor: 'pointer',
    background: active ? '#1e293b' : '#0b0f17',
    color: active ? accent : '#94a3b8',
    border: `1px solid ${active ? accent : 'rgba(255, 255, 255, 0.14)'}`,
  };
}

function statusBadge(color: string): React.CSSProperties {
  return {
    fontSize: 10.5,
    padding: '3px 8px',
    borderRadius: 5,
    background: 'rgba(15, 23, 42, 0.9)',
    border: `1px solid ${color}`,
    color,
    fontWeight: 700,
  };
}
