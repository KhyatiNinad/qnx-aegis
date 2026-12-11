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
    <div style={{ padding: 12, borderRadius: 10, background: '#0f172a', border: '1px solid #1e293b' }}>
      <div style={{ display: 'flex', justifyContent: 'space-between', fontSize: 12, marginBottom: 6 }}>
        <strong>QNX Real-Time Oscilloscope (/dev/aegis_gate)</strong>
        <span style={{ color: '#38bdf8' }}>1000 µs Hard Deadline (Grade C)</span>
      </div>
      <svg viewBox="0 0 320 80" style={{ width: '100%', height: 80, background: '#020617', borderRadius: 6 }}>
        <line x1="0" y1="8" x2="320" y2="8" stroke="#ef4444" strokeDasharray="4 4" strokeWidth="1" />
        {recent.length > 1 && (
          <polyline fill="none" stroke="#22c55e" strokeWidth="2" points={points} />
        )}
      </svg>
    </div>
  );
}
