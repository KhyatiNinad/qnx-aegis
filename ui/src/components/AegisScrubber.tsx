import type {
  CounterfactualParams,
  CounterfactualResult,
  CounterfactualStep,
  LiveTickFrame,
  VerifyResult,
} from '../types/aegis';

interface ScrubberProps {
  history: LiveTickFrame[];
  paused: boolean;
  setPaused: (v: boolean) => void;
  tracePlaying: boolean;
  setTracePlaying: (v: boolean) => void;
  playbackSpeed: 0.5 | 1;
  setPlaybackSpeed: (v: 0.5 | 1) => void;
  scrubIndex: number | null;
  setScrubIndex: (idx: number | null) => void;
  verifyResult: VerifyResult | null;
  cfResult: CounterfactualResult | null;
  cfParams: CounterfactualParams;
  setCfParams: (p: CounterfactualParams) => void;
  cfStepIndex: number | null;
  setCfStepIndex: (idx: number | null) => void;
  cfPlaying: boolean;
  setCfPlaying: (v: boolean) => void;
  activeCfStep: CounterfactualStep | null;
  onVerify: () => void;
  onTamperTest: () => void;
  onRestoreChain: () => void;
  onRunCounterfactual: () => void;
  onClearCounterfactual: () => void;
}

export function AegisScrubber({
  history,
  paused,
  setPaused,
  tracePlaying,
  setTracePlaying,
  playbackSpeed,
  setPlaybackSpeed,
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
  onVerify,
  onTamperTest,
  onRestoreChain,
  onRunCounterfactual,
  onClearCounterfactual,
}: ScrubberProps) {
  const maxIdx = Math.max(0, history.length - 1);
  const activeIdx = scrubIndex ?? maxIdx;
  const activeFrame = history[activeIdx];
  const cfTraj = cfResult?.trajectory ?? [];

  return (
      <div
        style={{
          padding: '5px 8px',
          borderRadius: 8,
          background: '#111827',
          border: '1px solid rgba(255, 255, 255, 0.12)',
          display: 'flex',
          flexDirection: 'column',
          justifyContent: 'space-between',
          gap: 3,
          height: '100%',
          minHeight: 0,
        }}
      >
      {/* Row 1: Title + Forensic Buttons + Verify Status */}
      <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 8 }}>
        <div style={{ display: 'flex', alignItems: 'center', gap: 10 }}>
          <span className="mono-nums" style={{ fontSize: 10.5, fontWeight: 700, color: '#e2e8f0' }}>
            BLACK-BOX RECORDER (/dev/aegis_recorder)
          </span>
          <span className="mono-nums" style={{ fontSize: 10, color: '#94a3b8' }}>
            Tick {activeFrame?.tick_id ?? 0} · SHA-256: {activeFrame?.hash_prefix ?? '--------'} ({history.length}f)
          </span>
          {verifyResult && (
            <span
              className="mono-nums"
              style={{ fontSize: 10.5, color: verifyResult.ok ? '#10b981' : '#ef4444', fontWeight: 700 }}
            >
              {verifyResult.ok
                ? `INTEGRITY_OK (${verifyResult.count})`
                : `TAMPER_DETECTED @ ${verifyResult.bad_index}`}
            </span>
          )}
        </div>

        <div style={{ display: 'flex', gap: 5 }}>
          <button
            onClick={() => {
              const nextPaused = !paused;
              setPaused(nextPaused);
              if (nextPaused && scrubIndex === null) {
                setScrubIndex(maxIdx);
              }
              if (!nextPaused) {
                setTracePlaying(false);
                setScrubIndex(null);
                onClearCounterfactual();
              }
            }}
            style={btnStyle('#1e293b', '#e2e8f0')}
          >
            {paused ? 'Resume' : 'Pause'}
          </button>
          {paused && cfTraj.length === 0 && history.length > 1 && (
            <button
              onClick={() => {
                if (scrubIndex === null || scrubIndex >= maxIdx) {
                  setScrubIndex(0);
                }
                setTracePlaying(!tracePlaying);
              }}
              style={btnStyle('#1e293b', '#22d3ee')}
            >
              {tracePlaying ? 'Pause Replay' : 'Play Trace'}
            </button>
          )}
          <button onClick={onVerify} style={btnStyle('#0e7490', '#f8fafc')}>
            Verify SHA-256
          </button>
          <button onClick={onTamperTest} style={btnStyle('#7f1d1d', '#fecaca')}>
            1-Byte Tamper
          </button>
          {verifyResult && !verifyResult.ok && (
            <button onClick={onRestoreChain} style={btnStyle('#1e293b', '#34d399')}>
              Restore
            </button>
          )}
        </div>
      </div>

      {/* Row 2: Scrubber Slider (live trace or CF playback) */}
      <div style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
        <input
          type="range"
          min={0}
          max={cfTraj.length > 0 ? cfTraj.length - 1 : maxIdx}
          value={cfTraj.length > 0 ? cfStepIndex ?? 0 : activeIdx}
          onChange={(e) => {
            const val = Number(e.target.value);
            if (cfTraj.length > 0) {
              setCfPlaying(false);
              setCfStepIndex(val);
            } else {
              onClearCounterfactual();
              setTracePlaying(false);
              setPaused(true);
              setScrubIndex(val);
            }
          }}
          style={{ flex: 1 }}
        />
        {cfResult && (
          <span
            className="mono-nums"
            style={{
              fontSize: 10,
              fontWeight: 700,
              color: cfResult.collision_occurred ? '#ef4444' : '#10b981',
              whiteSpace: 'nowrap',
            }}
          >
            {cfResult.collision_occurred
              ? `CF COLLISION @ tick ${cfResult.collision_tick}`
              : `CF SAFE (${cfResult.steps} steps)`}
            {activeCfStep ? ` · Sep ${activeCfStep.min_separation_m.toFixed(2)}m` : ''}
          </span>
        )}
      </div>

      {/* Row 3: Counterfactual Controls */}
      <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 10 }}>
        <div style={{ display: 'flex', alignItems: 'center', gap: 12, fontSize: 10.5 }}>
          <label className="mono-nums" style={{ display: 'flex', alignItems: 'center', gap: 5, cursor: 'pointer' }}>
            <input
              type="checkbox"
              checked={cfParams.disableFirewall}
              onChange={(e) => setCfParams({ ...cfParams, disableFirewall: e.target.checked })}
            />
            <span style={{ color: cfParams.disableFirewall ? '#ef4444' : '#cbd5e1', fontWeight: 700 }}>
              Disable Aegis Firewall
            </span>
          </label>
          <label className="mono-nums" style={{ display: 'flex', alignItems: 'center', gap: 5, color: '#cbd5e1' }}>
            <span>Margin: <strong>{cfParams.minMarginM.toFixed(2)}m</strong></span>
            <input
              type="range"
              min={0.15}
              max={1.2}
              step={0.05}
              value={cfParams.minMarginM}
              onChange={(e) => setCfParams({ ...cfParams, minMarginM: Number(e.target.value) })}
              style={{ width: 76 }}
            />
          </label>
          <label className="mono-nums" style={{ display: 'flex', alignItems: 'center', gap: 5, color: '#cbd5e1' }}>
            <span>Decel: <strong>{cfParams.maxDecelMps2.toFixed(1)}</strong></span>
            <input
              type="range"
              min={0.8}
              max={6.0}
              step={0.2}
              value={cfParams.maxDecelMps2}
              onChange={(e) => setCfParams({ ...cfParams, maxDecelMps2: Number(e.target.value) })}
              style={{ width: 76 }}
            />
          </label>
        </div>

        <div style={{ display: 'flex', gap: 5 }}>
          {(paused || cfTraj.length > 0) && (
            <button
              onClick={() => setPlaybackSpeed(playbackSpeed === 1 ? 0.5 : 1)}
              style={btnStyle('#0f172a', '#cbd5e1')}
            >
              {playbackSpeed}x
            </button>
          )}
          {cfTraj.length > 0 && (
            <button
              onClick={() => {
                if (cfStepIndex !== null && cfStepIndex >= cfTraj.length - 1) {
                  setCfStepIndex(0);
                  setCfPlaying(true);
                } else {
                  setCfPlaying(!cfPlaying);
                }
              }}
              style={btnStyle('#1e293b', '#22d3ee')}
            >
              {cfPlaying ? 'Pause CF' : 'Play CF'}
            </button>
          )}
          <button onClick={onRunCounterfactual} style={btnStyle('#b91c1c', '#ffffff')}>
            Run Counterfactual
          </button>
          {cfTraj.length > 0 && (
            <button onClick={onClearCounterfactual} style={btnStyle('#1e293b', '#94a3b8')}>
              Exit
            </button>
          )}
        </div>
      </div>
    </div>
  );
}

function btnStyle(bg: string, color: string): React.CSSProperties {
  return {
    background: bg,
    color,
    border: '1px solid rgba(255, 255, 255, 0.16)',
    borderRadius: 5,
    padding: '3px 8px',
    cursor: 'pointer',
    fontSize: 10,
    fontWeight: 700,
    whiteSpace: 'nowrap',
  };
}
