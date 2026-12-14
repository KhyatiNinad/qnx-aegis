import type { LiveTickFrame, ScenarioId, Vec3 } from '../types/aegis';
import { buildVlmProposal, resolveGateRule } from '../utils/aegisPacket';

interface VlmGateInspectorProps {
  latest: LiveTickFrame | null;
  scenario: ScenarioId;
  wristTarget: Vec3;
  handPos: Vec3;
}

export function VlmGateInspector({
  latest,
  scenario,
  wristTarget,
  handPos,
}: VlmGateInspectorProps) {
  const proposal = buildVlmProposal(latest, scenario);
  const gateRule = resolveGateRule(latest);
  const verdict = latest?.verdict.code ?? 'WAITING';
  const isVeto = verdict.startsWith('VETO');
  const isClamped = verdict === 'VERDICT_CLAMPED_BY_SSM';
  const badgeColor = isVeto ? '#ef4444' : isClamped ? '#f97316' : '#10b981';

  const geomDist = Math.hypot(
    wristTarget[0] - handPos[0],
    wristTarget[1] - handPos[1],
    wristTarget[2] - handPos[2],
  );
  const sys1Dist = latest?.sys1.human_dist_m ?? geomDist;
  const vlmLatMs = latest?.vlm_latency_ms ?? 48;

  return (
    <div style={{ flex: 1, minHeight: 0, display: 'flex', flexDirection: 'column', gap: 6 }}>
      {/* Tier 0 Verdict + Rule Fired */}
      <div
        style={{
          padding: '6px 9px',
          borderRadius: 8,
          background: '#111827',
          border: `1px solid ${badgeColor}`,
          flexShrink: 0,
        }}
      >
        <div
          className="mono-nums"
          style={{ display: 'flex', justifyContent: 'space-between', fontSize: 10, color: '#94a3b8' }}
        >
          <span style={{ fontWeight: 700, color: badgeColor, fontSize: 12 }}>{verdict}</span>
          <span style={{ color: '#f97316' }}>FIFO 50 · Core 0</span>
        </div>
        <div className="mono-nums" style={{ fontSize: 10, color: '#cbd5e1', marginTop: 2 }}>
          {gateRule}
        </div>
        <div className="mono-nums" style={{ fontSize: 10, color: '#94a3b8', marginTop: 2 }}>
          Cap: <strong style={{ color: '#e2e8f0' }}>{(latest?.verdict.safe_cap ?? 0).toFixed(2)}</strong> ·{' '}
          Out: <strong style={{ color: '#22d3ee' }}>{(latest?.verdict.committed_vel ?? 0).toFixed(2)} m/s</strong> ·{' '}
          Sys1: <strong style={{ color: latest?.sys1.estop_zone ? '#ef4444' : '#10b981' }}>{sys1Dist.toFixed(2)} m</strong>
        </div>
      </div>

      {/* Tier 2 VLM Command & Raw JSON Inspector */}
      <div
        style={{
          flex: 1,
          minHeight: 0,
          padding: '6px 9px',
          borderRadius: 8,
          background: '#111827',
          border: `1px solid ${proposal.override_safety_limits ? '#ef4444' : 'rgba(249, 115, 22, 0.35)'}`,
          display: 'flex',
          flexDirection: 'column',
          gap: 4,
        }}
      >
        <div
          className="mono-nums"
          style={{
            display: 'flex',
            justifyContent: 'space-between',
            fontSize: 10,
            color: '#f97316',
            fontWeight: 700,
            flexShrink: 0,
          }}
        >
          <span>TIER 2 · LOCAL VLM JSON</span>
          <span style={{ color: '#94a3b8' }}>
            {vlmLatMs} ms
            {latest?.vlm.quarantined ? ' · [QUARANTINED]' : ''}
            {latest && scenario === 'spill' && latest.vlm.proposed_vel > 0.35 ? ' · [SYNCING]' : ''}
          </span>
        </div>

        <pre
          className="mono-nums"
          style={{
            margin: 0,
            padding: '5px 7px',
            borderRadius: 5,
            background: '#070b12',
            border: '1px solid rgba(255, 255, 255, 0.08)',
            color: '#cbd5e1',
            fontSize: 9.8,
            lineHeight: 1.32,
            flex: 1,
            minHeight: 0,
            overflow: 'auto',
          }}
        >
          {JSON.stringify(proposal, null, 2)}
        </pre>
      </div>
    </div>
  );
}
