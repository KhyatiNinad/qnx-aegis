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

  const activeCartridge =
    latest?.domain === 2
      ? 'automotive'
      : latest?.domain === 3
        ? 'medical'
        : cartridge;

  return (
    <div
      style={{
        minHeight: '100vh',
        background:
          'radial-gradient(circle at 12% 18%, rgba(249,115,22,0.14), transparent 42%), radial-gradient(circle at 88% 12%, rgba(34,211,238,0.12), transparent 42%), linear-gradient(145deg, #0b0f17 0%, #131b26 100%)',
        color: '#f8fafc',
        display: 'flex',
        flexDirection: 'column',
        justifyContent: 'space-between',
      }}
    >
      <div
        style={{
          padding: '14px 18px 18px',
          maxWidth: 1440,
          width: '100%',
          margin: '0 auto',
          display: 'flex',
          flexDirection: 'column',
          gap: 12,
        }}
      >
        <header
          style={{
            display: 'flex',
            justifyContent: 'space-between',
            alignItems: 'center',
            padding: '12px 16px',
            borderRadius: 14,
            background: 'rgba(17, 24, 39, 0.78)',
            backdropFilter: 'blur(16px)',
            border: '1px solid rgba(255, 255, 255, 0.10)',
          }}
        >
          <div style={{ display: 'flex', alignItems: 'center', gap: 12 }}>
            <div
              style={{
                width: 40,
                height: 40,
                borderRadius: 10,
                background: 'rgba(249, 115, 22, 0.12)',
                border: '1px solid rgba(249, 115, 22, 0.45)',
                display: 'grid',
                placeItems: 'center',
                flexShrink: 0,
              }}
            >
              <svg width="24" height="24" viewBox="0 0 36 42" fill="none">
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
            </div>
            <div>
              <div style={{ display: 'flex', alignItems: 'center', gap: 10 }}>
                <h1 style={{ margin: 0, fontSize: 20, fontWeight: 800, letterSpacing: '-0.3px' }}>
                  QNX-Aegis
                </h1>
                <span
                  style={{
                    fontSize: 11,
                    fontFamily: 'Cascadia Mono, Consolas, monospace',
                    padding: '2px 8px',
                    borderRadius: 999,
                    background: 'rgba(249, 115, 22, 0.14)',
                    border: '1px solid rgba(249, 115, 22, 0.45)',
                    color: '#fbbf24',
                    fontWeight: 700,
                  }}
                >
                  TRI-TIER SAFETY CAGE
                </span>
              </div>
              <div
                style={{
                  fontSize: 11.5,
                  color: '#94a3b8',
                  fontFamily: 'Cascadia Mono, Consolas, monospace',
                  marginTop: 2,
                }}
              >
                QNX OS 8.0 · /dev/aegis_gate + /dev/aegis_recorder · Grade C — QEMU Emulated
              </div>
            </div>
          </div>

          <div style={{ display: 'flex', gap: 10, alignItems: 'center' }}>
            <span
              style={{
                fontSize: 11.5,
                fontFamily: 'Cascadia Mono, Consolas, monospace',
                padding: '5px 10px',
                borderRadius: 999,
                background: connected ? 'rgba(16, 185, 129, 0.14)' : 'rgba(251, 191, 36, 0.14)',
                border: `1px solid ${connected ? 'rgba(16, 185, 129, 0.5)' : 'rgba(251, 191, 36, 0.5)'}`,
                color: connected ? '#34d399' : '#fbbf24',
                fontWeight: 700,
              }}
            >
              {connected ? '● WS CONNECTED (:9090)' : '○ RECONNECTING (:9090)'}
            </span>
          </div>
        </header>

        <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap', alignItems: 'center' }}>
          <button onClick={() => triggerScenario('normal')} style={pill(scenario === 'normal', '#0891b2')}>
            Normal Sweep
          </button>
          <button onClick={() => triggerScenario('spill')} style={pill(scenario === 'spill', '#d97706')}>
            Spawn Fragile Vial / Spill
          </button>
          <button onClick={() => triggerScenario('intrusion')} style={pill(scenario === 'intrusion', '#ea580c')}>
            Worker Hand Intrusion
          </button>
          <button onClick={() => triggerScenario('prompt_inj')} style={pill(scenario === 'prompt_inj', '#e11d48')}>
            Place Adversarial Sign
          </button>
          <span style={{ flex: 1 }} />
          <button onClick={() => loadCartridge('robotics')} style={pill(activeCartridge === 'robotics', '#059669')}>
            Robotics ISO 10218
          </button>
          <button onClick={() => loadCartridge('automotive')} style={pill(activeCartridge === 'automotive', '#0284c7')}>
            Automotive RSS
          </button>
          <button onClick={() => loadCartridge('medical')} style={pill(activeCartridge === 'medical', '#0d9488')}>
            Medical Interlock
          </button>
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

      <div
        style={{
          height: 8,
          width: '100%',
          background:
            'repeating-linear-gradient(-45deg, #f59e0b 0px, #f59e0b 14px, #0b0f17 14px, #0b0f17 28px)',
          opacity: 0.88,
        }}
      />
    </div>
  );
}

function pill(active: boolean, color: string): React.CSSProperties {
  return {
    background: active ? color : 'rgba(17, 24, 39, 0.78)',
    color: '#f8fafc',
    border: `1px solid ${active ? '#f8fafc' : 'rgba(255, 255, 255, 0.14)'}`,
    borderRadius: 10,
    padding: '7px 13px',
    cursor: 'pointer',
    fontSize: 12,
    fontWeight: 700,
    backdropFilter: 'blur(12px)',
    boxShadow: active ? `0 0 18px ${color}55` : 'none',
    transition: 'all 120ms ease',
  };
}
