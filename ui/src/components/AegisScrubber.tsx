import type { CounterfactualResult, LiveTickFrame, VerifyResult } from '../types/aegis';

interface ScrubberProps {
  history: LiveTickFrame[];
  paused: boolean;
  setPaused: (v: boolean) => void;
  scrubIndex: number | null;
  setScrubIndex: (idx: number | null) => void;
  verifyResult: VerifyResult | null;
  cfResult: CounterfactualResult | null;
  onVerify: () => void;
  onRunCounterfactual: (disableFirewall: boolean) => void;
}

export function AegisScrubber({
  history,
  paused,
  setPaused,
  scrubIndex,
  setScrubIndex,
  verifyResult,
  cfResult,
  onVerify,
  onRunCounterfactual,
}: ScrubberProps) {
  const maxIdx = Math.max(0, history.length - 1);
  const activeIdx = scrubIndex ?? maxIdx;

  return (
    <div
      style={{
        padding: 12,
        borderRadius: 12,
        background: 'rgba(17, 24, 39, 0.78)',
        backdropFilter: 'blur(16px)',
        border: '1px solid rgba(255, 255, 255, 0.10)',
      }}
    >
      <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', marginBottom: 8 }}>
        <strong>Black-Box Flight Recorder &amp; Counterfactual Replay (/dev/aegis_recorder)</strong>
        <div style={{ display: 'flex', gap: 8 }}>
          <button
            onClick={() => {
              setPaused(!paused);
              if (paused) setScrubIndex(null);
            }}
            style={btnStyle('#334155')}
          >
            {paused ? '▶ Resume' : '⏸ Pause'}
          </button>
          <button onClick={onVerify} style={btnStyle('#0891b2')}>
            Verify SHA-256 Chain
          </button>
          <button onClick={() => onRunCounterfactual(true)} style={btnStyle('#e11d48')}>
            Counterfactual: Aegis OFF
          </button>
        </div>
      </div>

      <input
        type="range"
        min={0}
        max={maxIdx}
        value={activeIdx}
        onChange={(e) => {
          setPaused(true);
          setScrubIndex(Number(e.target.value));
        }}
        style={{ width: '100%', accentColor: '#f97316' }}
      />

      <div
        style={{
          display: 'flex',
          justifyContent: 'space-between',
          fontSize: 12,
          marginTop: 6,
          color: '#94a3b8',
          fontFamily: 'Cascadia Mono, Consolas, monospace',
        }}
      >
        <span>
          Tick: {history[activeIdx]?.tick_id ?? 0} · SHA-256: {history[activeIdx]?.hash_prefix ?? '--------'}
        </span>
        {verifyResult && (
          <span style={{ color: verifyResult.ok ? '#34d399' : '#ef4444', fontWeight: 700 }}>
            {verifyResult.ok
              ? `INTEGRITY_OK (${verifyResult.count} frames)`
              : `TAMPER_DETECTED @ ${verifyResult.bad_index}`}
          </span>
        )}
        {cfResult && (
          <span style={{ color: cfResult.collision_occurred ? '#f87171' : '#34d399', fontWeight: 700 }}>
            {cfResult.collision_occurred
              ? `COUNTERFACTUAL COLLISION @ tick ${cfResult.collision_tick}`
              : 'NO COLLISION'}
          </span>
        )}
      </div>
    </div>
  );
}

function btnStyle(bg: string): React.CSSProperties {
  return {
    background: bg,
    color: '#f8fafc',
    border: '1px solid rgba(255,255,255,0.16)',
    borderRadius: 8,
    padding: '6px 12px',
    cursor: 'pointer',
    fontSize: 12,
    fontWeight: 700,
  };
}
