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
    <div style={{ padding: 12, borderRadius: 10, background: '#0f172a', border: '1px solid #1e293b' }}>
      <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', marginBottom: 8 }}>
        <strong>Black-Box Flight Recorder & Counterfactual Replay</strong>
        <div style={{ display: 'flex', gap: 8 }}>
          <button onClick={() => { setPaused(!paused); if (paused) setScrubIndex(null); }} style={btnStyle('#334155')}>
            {paused ? '▶ Resume' : '⏸ Pause'}
          </button>
          <button onClick={onVerify} style={btnStyle('#0369a1')}>Verify SHA-256 Chain</button>
          <button onClick={() => onRunCounterfactual(true)} style={btnStyle('#b91c1c')}>
            Counterfactual: Aegis OFF
          </button>
        </div>
      </div>

      <input
        type="range"
        min={0}
        max={maxIdx}
        value={activeIdx}
        onChange={(e) => { setPaused(true); setScrubIndex(Number(e.target.value)); }}
        style={{ width: '100%' }}
      />

      <div style={{ display: 'flex', justifyContent: 'space-between', fontSize: 12, marginTop: 6, color: '#94a3b8' }}>
        <span>Frame: {history[activeIdx]?.tick_id ?? 0} · Hash: {history[activeIdx]?.hash_prefix ?? '--------'}</span>
        {verifyResult && (
          <span style={{ color: verifyResult.ok ? '#22c55e' : '#ef4444', fontWeight: 700 }}>
            {verifyResult.ok ? `INTEGRITY_OK (${verifyResult.count} frames)` : `TAMPER_DETECTED @ ${verifyResult.bad_index}`}
          </span>
        )}
        {cfResult && (
          <span style={{ color: cfResult.collision_occurred ? '#ef4444' : '#22c55e', fontWeight: 700 }}>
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
    border: 'none',
    borderRadius: 6,
    padding: '5px 10px',
    cursor: 'pointer',
    fontSize: 12,
    fontWeight: 600,
  };
}
