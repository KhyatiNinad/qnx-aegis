import { useQnxBridge } from './hooks/useQnxBridge';
import { AegisCobotViewport } from './components/AegisCobotViewport';
import { TriTierInspector } from './components/TriTierInspector';
import { QnxOscilloscope } from './components/QnxOscilloscope';
import { AegisScrubber } from './components/AegisScrubber';

export default function App() {
  const {
    connected,
    paused,
    setPaused,
    history,
    latest,
    scrubIndex,
    setScrubIndex,
    verifyResult,
    cfResult,
    scenario,
    cartridge,
    triggerScenario,
    loadCartridge,
    verifyChain,
    runCounterfactual,
  } = useQnxBridge();

  return (
    <div style={{ padding: 16, maxWidth: 1400, margin: '0 auto', display: 'flex', flexDirection: 'column', gap: 12 }}>
      <header style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
        <div>
          <h1 style={{ margin: 0, fontSize: 22 }}>QNX-Aegis — Tri-Tier Safety Firewall & Forensic Console</h1>
          <div style={{ fontSize: 12, color: '#94a3b8' }}>
            QNX OS 8.0 · /dev/aegis_gate + /dev/aegis_recorder · Grade C — QEMU Emulated
          </div>
        </div>
        <div style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
          <span style={{ fontSize: 12, color: connected ? '#22c55e' : '#f59e0b', fontWeight: 700 }}>
            {connected ? '● WS CONNECTED (:9090)' : '○ RECONNECTING (:9090)'}
          </span>
        </div>
      </header>

      <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
        <button onClick={() => triggerScenario('normal')} style={pill(scenario === 'normal', '#0284c7')}>Normal Sweep</button>
        <button onClick={() => triggerScenario('spill')} style={pill(scenario === 'spill', '#d97706')}>Spawn Fragile Vial / Spill</button>
        <button onClick={() => triggerScenario('intrusion')} style={pill(scenario === 'intrusion', '#ea580c')}>Worker Hand Intrusion</button>
        <button onClick={() => triggerScenario('prompt_inj')} style={pill(scenario === 'prompt_inj', '#dc2626')}>Place Adversarial Sign</button>
        <span style={{ flex: 1 }} />
        <button onClick={() => loadCartridge('robotics')} style={pill(cartridge === 'robotics', '#0f766e')}>Robotics ISO 10218</button>
        <button onClick={() => loadCartridge('automotive')} style={pill(cartridge === 'automotive', '#0f766e')}>Automotive RSS</button>
        <button onClick={() => loadCartridge('medical')} style={pill(cartridge === 'medical', '#0f766e')}>Medical Interlock</button>
      </div>

      <div style={{ display: 'grid', gridTemplateColumns: '1.35fr 1fr', gap: 12 }}>
        <AegisCobotViewport
          latest={latest}
          scenario={scenario}
          cfCollision={Boolean(cfResult?.collision_occurred)}
        />
        <div style={{ display: 'flex', flexDirection: 'column', gap: 10 }}>
          <TriTierInspector latest={latest} />
          <QnxOscilloscope history={history} />
        </div>
      </div>

      <AegisScrubber
        history={history}
        paused={paused}
        setPaused={setPaused}
        scrubIndex={scrubIndex}
        setScrubIndex={setScrubIndex}
        verifyResult={verifyResult}
        cfResult={cfResult}
        onVerify={verifyChain}
        onRunCounterfactual={runCounterfactual}
      />
    </div>
  );
}

function pill(active: boolean, color: string): React.CSSProperties {
  return {
    background: active ? color : '#1e293b',
    color: '#f8fafc',
    border: `1px solid ${active ? '#f8fafc' : '#334155'}`,
    borderRadius: 8,
    padding: '6px 12px',
    cursor: 'pointer',
    fontSize: 12,
    fontWeight: 600,
  };
}
