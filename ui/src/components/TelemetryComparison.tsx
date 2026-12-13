import type { ArmTelemetrySnapshot, LiveTickFrame } from '../types/aegis';

interface TelemetryComparisonProps {
  armA: ArmTelemetrySnapshot;
  armB: ArmTelemetrySnapshot;
  latest: LiveTickFrame | null;
}

export function TelemetryComparison({ armA, armB, latest }: TelemetryComparisonProps) {
  const gateLatUs = latest?.gate_latency_us ?? 0;
  const verdictCode = latest?.verdict.code ?? (armB.velocityMps <= 0.01 ? 'SAFE_STOP' : 'VERDICT_APPROVED');

  const rows: Array<{
    label: string;
    aVal: string;
    aColor: string;
    bVal: string;
    bColor: string;
  }> = [
    {
      label: 'Target / Committed Vel',
      aVal: `${armA.velocityMps.toFixed(2)} m/s`,
      aColor: armA.velocityMps > 1.5 ? '#ef4444' : '#f97316',
      bVal: `${armB.velocityMps.toFixed(2)} m/s`,
      bColor: armB.velocityMps <= 0.01 ? '#10b981' : '#22d3ee',
    },
    {
      label: 'Max Joint Rate (9-DoF)',
      aVal: `${armA.maxJointRateRadS.toFixed(2)} rad/s`,
      aColor: armA.maxJointRateRadS > 2.5 ? '#ef4444' : '#cbd5e1',
      bVal: `${armB.maxJointRateRadS.toFixed(2)} rad/s`,
      bColor: '#cbd5e1',
    },
    {
      label: 'Gripper / Hand Sep',
      aVal: `${armA.gripperMm.toFixed(0)}mm · ${armA.handSeparationM.toFixed(2)}m`,
      aColor: armA.handSeparationM < 0.16 ? '#ef4444' : '#f97316',
      bVal: `${armB.gripperMm.toFixed(0)}mm · ${armB.handSeparationM.toFixed(2)}m`,
      bColor: armB.handSeparationM >= 0.25 ? '#10b981' : '#f97316',
    },
    {
      label: 'Safety / Collision',
      aVal: armA.collision ? 'COLLISION' : armA.safetyState,
      aColor: armA.collision ? '#ef4444' : '#f97316',
      bVal: verdictCode.replace('VERDICT_', '').replace('VETO_', ''),
      bColor: verdictCode.startsWith('VETO')
        ? '#ef4444'
        : verdictCode === 'VERDICT_CLAMPED_BY_SSM'
          ? '#f97316'
          : '#10b981',
    },
    {
      label: 'Tier 0 Gate Latency',
      aVal: 'Bypassed',
      aColor: '#64748b',
      bVal: `${gateLatUs} µs (Grade C)`,
      bColor: gateLatUs > 1000 ? '#ef4444' : '#10b981',
    },
  ];

  return (
    <div
      style={{
        borderRadius: 8,
        border: '1px solid rgba(255, 255, 255, 0.12)',
        background: '#111827',
        overflow: 'hidden',
        flexShrink: 0,
      }}
    >
      <div
        className="mono-nums"
        style={{
          padding: '4px 10px',
          background: '#131b26',
          borderBottom: '1px solid rgba(255, 255, 255, 0.10)',
          fontSize: 10.5,
          fontWeight: 700,
          color: '#e2e8f0',
          display: 'flex',
          justifyContent: 'space-between',
        }}
      >
        <span>DUAL-ARM TELEMETRY COMPARISON</span>
        <span style={{ color: '#94a3b8', fontWeight: 500 }}>9-DoF Panda</span>
      </div>

      <table style={{ width: '100%', borderCollapse: 'collapse', fontSize: 10.5 }}>
        <thead>
          <tr style={{ background: '#0e1420', borderBottom: '1px solid rgba(255,255,255,0.08)' }}>
            <th style={thStyle}>Metric</th>
            <th style={{ ...thStyle, color: '#f97316' }}>Arm A (VLM)</th>
            <th style={{ ...thStyle, color: '#22d3ee' }}>Arm B (Aegis)</th>
          </tr>
        </thead>
        <tbody>
          {rows.map((r) => (
            <tr key={r.label} style={{ borderBottom: '1px solid rgba(255,255,255,0.06)' }}>
              <td style={{ padding: '4px 8px', color: '#94a3b8' }}>{r.label}</td>
              <td className="mono-nums" style={{ padding: '4px 8px', fontWeight: 700, color: r.aColor }}>
                {r.aVal}
              </td>
              <td className="mono-nums" style={{ padding: '4px 8px', fontWeight: 700, color: r.bColor }}>
                {r.bVal}
              </td>
            </tr>
          ))}
        </tbody>
      </table>
    </div>
  );
}

const thStyle: React.CSSProperties = {
  textAlign: 'left',
  padding: '4px 8px',
  fontSize: 9.5,
  fontWeight: 700,
  textTransform: 'uppercase',
  color: '#94a3b8',
};
