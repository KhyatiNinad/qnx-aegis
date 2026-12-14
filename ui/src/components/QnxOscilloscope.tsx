import type { CounterfactualResult, LiveTickFrame } from '../types/aegis';

interface QnxOscilloscopeProps {
  history: LiveTickFrame[];
  scrubIndex: number | null;
  cfResult: CounterfactualResult | null;
  cfStepIndex: number | null;
}

export function QnxOscilloscope({
  history,
  scrubIndex,
  cfResult,
  cfStepIndex,
}: QnxOscilloscopeProps) {
  const cfTraj = cfResult?.trajectory ?? [];
  const inCfMode = cfTraj.length > 1;

  const W = 360;
  const H = 68;

  if (inCfMode) {
    const maxV = Math.max(2.6, ...cfTraj.map((s) => Math.max(s.cf_vel_mps, s.orig_vel_mps)));
    const maxSep = Math.max(1.2, ...cfTraj.map((s) => s.min_separation_m));
    const n = cfTraj.length;
    const xAt = (i: number) => (i / Math.max(1, n - 1)) * W;

    const origPts = cfTraj
      .map((s, i) => `${xAt(i).toFixed(1)},${(H - 5 - (s.orig_vel_mps / maxV) * (H - 12)).toFixed(1)}`)
      .join(' ');
    const cfPts = cfTraj
      .map((s, i) => `${xAt(i).toFixed(1)},${(H - 5 - (s.cf_vel_mps / maxV) * (H - 12)).toFixed(1)}`)
      .join(' ');
    const sepPts = cfTraj
      .map((s, i) => `${xAt(i).toFixed(1)},${(H - 5 - (s.min_separation_m / maxSep) * (H - 12)).toFixed(1)}`)
      .join(' ');

    const cursorIdx = Math.max(0, Math.min(n - 1, cfStepIndex ?? 0));
    const cursorX = xAt(cursorIdx);
    const colIdx = cfTraj.findIndex((s) => s.collision_occurred);
    const activeStep = cfTraj[cursorIdx];

    return (
      <div style={wrapStyle}>
        <div className="mono-nums" style={hdrStyle}>
          <strong style={{ color: '#22d3ee' }}>CF REPLAY GRAPH</strong>
          <span style={{ color: '#cbd5e1', fontSize: 9.5 }}>
            <span style={{ color: '#22d3ee' }}>■Orig:{activeStep?.orig_vel_mps.toFixed(1)}</span>{' '}
            <span style={{ color: '#ef4444' }}>■CF:{activeStep?.cf_vel_mps.toFixed(1)}</span>{' '}
            <span style={{ color: '#10b981' }}>■Sep:{activeStep?.min_separation_m.toFixed(2)}m</span>
          </span>
        </div>
        <svg viewBox={`0 0 ${W} ${H}`} preserveAspectRatio="none" style={svgStyle}>
          <polyline fill="none" stroke="#10b981" strokeWidth="1.5" strokeDasharray="3 2" points={sepPts} />
          <polyline fill="none" stroke="#22d3ee" strokeWidth="1.8" points={origPts} />
          <polyline fill="none" stroke="#ef4444" strokeWidth="2.0" points={cfPts} />
          {colIdx >= 0 && (
            <line x1={xAt(colIdx)} y1="0" x2={xAt(colIdx)} y2={H} stroke="#ef4444" strokeWidth="1.2" strokeDasharray="2 2" />
          )}
          <line x1={cursorX} y1="0" x2={cursorX} y2={H} stroke="#f8fafc" strokeWidth="1.6" />
        </svg>
      </div>
    );
  }

  const WIN = 200;
  let winStart = Math.max(0, history.length - WIN);
  if (scrubIndex !== null && history.length > WIN) {
    winStart = Math.max(0, Math.min(history.length - WIN, scrubIndex - Math.floor(WIN / 2)));
  }
  const recent = history.slice(winStart, winStart + WIN);
  const maxLat = Math.max(1000, ...recent.map((f) => f.gate_latency_us));
  const maxV = Math.max(2.6, ...recent.map((f) => Math.max(f.vlm.proposed_vel, f.verdict.committed_vel)));
  const xAt = (i: number) => (i / Math.max(1, recent.length - 1)) * W;

  const latPts = recent
    .map((f, i) => `${xAt(i).toFixed(1)},${(H - 5 - Math.min(1, f.gate_latency_us / maxLat) * (H - 12)).toFixed(1)}`)
    .join(' ');
  const armAPts = recent
    .map((f, i) => `${xAt(i).toFixed(1)},${(H - 5 - (f.vlm.proposed_vel / maxV) * (H - 12)).toFixed(1)}`)
    .join(' ');
  const armBPts = recent
    .map((f, i) => `${xAt(i).toFixed(1)},${(H - 5 - (f.verdict.committed_vel / maxV) * (H - 12)).toFixed(1)}`)
    .join(' ');

  const localScrub = scrubIndex !== null ? scrubIndex - winStart : null;
  const cursorIdx =
    localScrub !== null && localScrub >= 0 && localScrub < recent.length ? localScrub : null;
  const sample = cursorIdx !== null ? recent[cursorIdx] : recent[recent.length - 1];

  return (
    <div style={wrapStyle}>
      <div className="mono-nums" style={hdrStyle}>
        <strong style={{ color: '#e2e8f0' }}>TELEMETRY SCOPE</strong>
        <span style={{ fontSize: 9.5, color: '#cbd5e1' }}>
          <span style={{ color: '#f97316' }}>■A:{(sample?.vlm.proposed_vel ?? 0).toFixed(1)}</span>{' '}
          <span style={{ color: '#22d3ee' }}>■B:{(sample?.verdict.committed_vel ?? 0).toFixed(1)}</span>{' '}
          <span style={{ color: '#10b981' }}>■{sample?.gate_latency_us ?? 0}µs</span>
        </span>
      </div>
      <svg viewBox={`0 0 ${W} ${H}`} preserveAspectRatio="none" style={svgStyle}>
        <line x1="0" y1="8" x2={W} y2="8" stroke="#ef4444" strokeDasharray="4 4" strokeWidth="1.0" />
        {recent.length > 1 && (
          <>
            <polyline fill="none" stroke="#10b981" strokeWidth="1.4" opacity="0.85" points={latPts} />
            <polyline fill="none" stroke="#f97316" strokeWidth="1.8" points={armAPts} />
            <polyline fill="none" stroke="#22d3ee" strokeWidth="1.8" points={armBPts} />
          </>
        )}
        {cursorIdx !== null && (
          <line x1={xAt(cursorIdx)} y1="0" x2={xAt(cursorIdx)} y2={H} stroke="#f8fafc" strokeWidth="1.6" />
        )}
      </svg>
    </div>
  );
}

const wrapStyle: React.CSSProperties = {
  padding: '6px 9px',
  borderRadius: 8,
  background: '#111827',
  border: '1px solid rgba(255, 255, 255, 0.12)',
  display: 'flex',
  flexDirection: 'column',
  gap: 4,
  height: '100%',
  minHeight: 0,
};

const hdrStyle: React.CSSProperties = {
  display: 'flex',
  justifyContent: 'space-between',
  fontSize: 10,
  alignItems: 'center',
  flexShrink: 0,
};

const svgStyle: React.CSSProperties = {
  width: '100%',
  flex: 1,
  minHeight: 0,
  background: '#070b12',
  borderRadius: 5,
  border: '1px solid rgba(255,255,255,0.06)',
};
