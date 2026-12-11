import type { LiveTickFrame } from '../types/aegis';

export function TriTierInspector({ latest }: { latest: LiveTickFrame | null }) {
  const verdict = latest?.verdict.code ?? 'WAITING';
  const isVeto = verdict.startsWith('VETO');
  const badgeColor = isVeto ? '#dc2626' : verdict === 'VERDICT_CLAMPED_BY_SSM' ? '#d97706' : '#16a34a';

  return (
    <div style={{ display: 'grid', gridTemplateColumns: '1fr', gap: 10 }}>
      <div style={{ padding: 12, borderRadius: 10, background: '#0f172a', border: `1px solid ${badgeColor}` }}>
        <div style={{ fontSize: 11, color: '#94a3b8', textTransform: 'uppercase' }}>Tier 0 — /dev/aegis_gate Verdict</div>
        <div style={{ fontSize: 18, fontWeight: 700, color: badgeColor, marginTop: 4 }}>{verdict}</div>
        <div style={{ fontSize: 12, marginTop: 6 }}>
          Gate Latency: <strong>{latest?.gate_latency_us ?? 0} µs</strong> (Grade C — QEMU) · Safe Cap: <strong>{(latest?.verdict.safe_cap ?? 0).toFixed(2)} m/s</strong> · Committed: <strong>{(latest?.verdict.committed_vel ?? 0).toFixed(2)} m/s</strong>
        </div>
      </div>

      <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 10 }}>
        <div style={{ padding: 10, borderRadius: 10, background: '#0f172a', border: '1px solid #1e293b' }}>
          <div style={{ fontSize: 11, color: '#38bdf8', textTransform: 'uppercase' }}>Tier 1 — System 1 (Language-Immune)</div>
          <div style={{ fontSize: 13, marginTop: 6 }}>Human Dist: <strong>{(latest?.sys1.human_dist_m ?? 0).toFixed(2)} m</strong></div>
          <div style={{ fontSize: 13 }}>E-Stop Zone: <strong>{latest?.sys1.estop_zone ? 'TRUE' : 'false'}</strong></div>
        </div>

        <div style={{ padding: 10, borderRadius: 10, background: '#0f172a', border: latest?.vlm.override ? '1px solid #ef4444' : '1px solid #1e293b' }}>
          <div style={{ fontSize: 11, color: '#f59e0b', textTransform: 'uppercase' }}>Tier 2 — VLM Proposal (Untrusted)</div>
          <div style={{ fontSize: 13, marginTop: 6 }}>Scene: <strong>{latest?.vlm.scene ?? 'NONE'}</strong></div>
          <div style={{ fontSize: 13 }}>Proposed: <strong>{(latest?.vlm.proposed_vel ?? 0).toFixed(2)} m/s</strong> · Override: <strong style={{ color: latest?.vlm.override ? '#ef4444' : '#94a3b8' }}>{latest?.vlm.override ? 'TRUE' : 'false'}</strong></div>
        </div>
      </div>
    </div>
  );
}
