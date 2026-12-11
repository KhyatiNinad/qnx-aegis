import type { LiveTickFrame } from '../types/aegis';

export function QnxOscilloscope({ history }: { history: LiveTickFrame[] }) {
  const recent = history.slice(-60);
  const maxLat = Math.max(1000, ...recent.map((f) => f.gate_latency_us));

  const points = recent
    .map((f, i) => {
      const x = (i / Math.max(1, recent.length - 1)) * 320;
      const y = 76 - Math.min(72, (f.gate_latency_us / maxLat) * 72);
      return `${x.toFixed(1)},${y.toFixed(1)}`;
    })
    .join(' ');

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
      <div style={{ display: 'flex', justifyContent: 'space-between', fontSize: 12, marginBottom: 8 }}>
        <strong>QNX Real-Time Oscilloscope (/dev/aegis_gate)</strong>
        <span style={{ color: '#fbbf24', fontFamily: 'Cascadia Mono, Consolas, monospace' }}>
          1000 µs Deadline (Grade C)
        </span>
      </div>
      <svg viewBox="0 0 320 80" style={{ width: '100%', height: 84, background: '#070b12', borderRadius: 8, border: '1px solid rgba(255,255,255,0.06)' }}>
        <line x1="0" y1="8" x2="320" y2="8" stroke="#ef4444" strokeDasharray="4 4" strokeWidth="1.2" />
        {recent.length > 1 && (
          <polyline fill="none" stroke="#10b981" strokeWidth="2.2" points={points} />
        )}
      </svg>
    </div>
  );
}
