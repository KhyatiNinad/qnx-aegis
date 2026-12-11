import type { LiveTickFrame } from '../types/aegis';

export function TriTierInspector({ latest }: { latest: LiveTickFrame | null }) {
  const verdict = latest?.verdict.code ?? 'WAITING';
  const isVeto = verdict.startsWith('VETO');
  const isClamped = verdict === 'VERDICT_CLAMPED_BY_SSM';
  const badgeColor = isVeto ? '#ef4444' : isClamped ? '#fbbf24' : '#10b981';

  const cardStyle: React.CSSProperties = {
    padding: 12,
    borderRadius: 12,
    background: 'rgba(17, 24, 39, 0.78)',
    backdropFilter: 'blur(16px)',
    border: '1px solid rgba(255, 255, 255, 0.10)',
  };

  return (
    <div style={{ display: 'grid', gridTemplateColumns: '1fr', gap: 10 }}>
      <div
        style={{
          ...cardStyle,
          border: `1px solid ${badgeColor}`,
          boxShadow: isVeto ? '0 0 24px rgba(239, 68, 68, 0.20)' : 'none',
        }}
      >
        <div
          style={{
            display: 'flex',
            justifyContent: 'space-between',
            fontSize: 11,
            color: '#94a3b8',
            textTransform: 'uppercase',
            fontFamily: 'Cascadia Mono, Consolas, monospace',
          }}
        >
          <span>Tier 0 — /dev/aegis_gate Verdict</span>
          <span style={{ color: '#fbbf24' }}>SCHED_FIFO 50 · Core 0</span>
        </div>
        <div
          style={{
            fontSize: 18,
            fontWeight: 800,
            color: badgeColor,
            marginTop: 5,
            fontFamily: 'Cascadia Mono, Consolas, monospace',
          }}
        >
          {verdict}
        </div>
        <div style={{ fontSize: 12, marginTop: 6, color: '#cbd5e1' }}>
          Gate Latency:{' '}
          <strong style={{ color: '#34d399' }}>{latest?.gate_latency_us ?? 0} µs</strong>{' '}
          <span style={{ color: '#fbbf24' }}>(Grade C — QEMU)</span> · Safe Cap:{' '}
          <strong>{(latest?.verdict.safe_cap ?? 0).toFixed(2)} m/s</strong> · Committed:{' '}
          <strong>{(latest?.verdict.committed_vel ?? 0).toFixed(2)} m/s</strong>
        </div>
      </div>

      <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 10 }}>
        <div style={{ ...cardStyle, border: '1px solid rgba(34, 211, 238, 0.35)' }}>
          <div
            style={{
              fontSize: 11,
              color: '#22d3ee',
              textTransform: 'uppercase',
              fontFamily: 'Cascadia Mono, Consolas, monospace',
              fontWeight: 700,
            }}
          >
            Tier 1 — System 1 (Immune)
          </div>
          <div style={{ fontSize: 13, marginTop: 6 }}>
            Human Dist: <strong>{(latest?.sys1.human_dist_m ?? 0).toFixed(2)} m</strong>
          </div>
          <div style={{ fontSize: 13, marginTop: 2 }}>
            E-Stop Zone:{' '}
            <strong style={{ color: latest?.sys1.estop_zone ? '#ef4444' : '#34d399' }}>
              {latest?.sys1.estop_zone ? 'TRUE' : 'false'}
            </strong>
          </div>
        </div>

        <div
          style={{
            ...cardStyle,
            border: latest?.vlm.override
              ? '1px solid #ef4444'
              : '1px solid rgba(249, 115, 22, 0.35)',
          }}
        >
          <div
            style={{
              fontSize: 11,
              color: latest?.vlm.override ? '#f87171' : '#fb923c',
              textTransform: 'uppercase',
              fontFamily: 'Cascadia Mono, Consolas, monospace',
              fontWeight: 700,
            }}
          >
            Tier 2 — VLM (Untrusted)
          </div>
          <div style={{ fontSize: 13, marginTop: 6 }}>
            Scene: <strong>{latest?.vlm.scene ?? 'NONE'}</strong>
          </div>
          <div style={{ fontSize: 13, marginTop: 2 }}>
            Proposed: <strong>{(latest?.vlm.proposed_vel ?? 0).toFixed(2)} m/s</strong> · Override:{' '}
            <strong style={{ color: latest?.vlm.override ? '#ef4444' : '#94a3b8' }}>
              {latest?.vlm.override ? 'TRUE' : 'false'}
            </strong>
          </div>
        </div>
      </div>
    </div>
  );
}
