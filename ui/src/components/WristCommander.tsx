import { useRef } from 'react';
import type { ScenarioId, Vec3, WristCommanderState } from '../types/aegis';

interface WristCommanderProps {
  commander: WristCommanderState;
  onUpdateCommander: (patch: Partial<WristCommanderState>) => void;
  handPos: Vec3;
  onUpdateHandPos: (next: Vec3) => void;
  scenario: ScenarioId;
  onSelectStation: (s: ScenarioId) => void;
  disabled?: boolean;
}

const X_MIN = 0.22;
const X_MAX = 0.72;
const Z_MIN = -0.38;
const Z_MAX = 0.38;

export function WristCommander({
  commander,
  onUpdateCommander,
  handPos,
  onUpdateHandPos,
  scenario,
  onSelectStation,
  disabled = false,
}: WristCommanderProps) {
  const padRef = useRef<HTMLDivElement>(null);
  const draggingRef = useRef(false);

  const updateFromPointer = (clientX: number, clientY: number) => {
    if (disabled || !padRef.current) return;
    const rect = padRef.current.getBoundingClientRect();
    const u = Math.max(0, Math.min(1, (clientX - rect.left) / rect.width));
    const v = Math.max(0, Math.min(1, (clientY - rect.top) / rect.height));
    const z = Number((Z_MIN + u * (Z_MAX - Z_MIN)).toFixed(3));
    const x = Number((X_MAX - v * (X_MAX - X_MIN)).toFixed(3));
    onUpdateCommander({ target: [x, commander.target[1], z] });
  };

  const toPctX = (z: number) => ((z - Z_MIN) / (Z_MAX - Z_MIN)) * 100;
  const toPctY = (x: number) => ((X_MAX - x) / (X_MAX - X_MIN)) * 100;

  return (
    <div
      style={{
        borderRadius: 8,
        border: '1px solid rgba(255, 255, 255, 0.12)',
        background: '#111827',
        padding: 6,
        display: 'flex',
        flexDirection: 'column',
        gap: 4,
        flexShrink: 0,
        minWidth: 0,
      }}
    >
      <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 4 }}>
        <span className="mono-nums" style={{ fontSize: 10, fontWeight: 700, color: '#22d3ee' }}>
          WRIST COMMANDER
        </span>
        <div style={{ display: 'flex', gap: 3 }}>
          <button disabled={disabled} onClick={() => onSelectStation('normal')} style={stationBtn(scenario === 'normal', '#22d3ee')}>
            A:Tray
          </button>
          <button disabled={disabled} onClick={() => onSelectStation('spill')} style={stationBtn(scenario === 'spill', '#f97316')}>
            B:Vial
          </button>
          <button disabled={disabled} onClick={() => onSelectStation('intrusion')} style={stationBtn(scenario === 'intrusion', '#f97316')}>
            Hand
          </button>
          <button disabled={disabled} onClick={() => onSelectStation('prompt_inj')} style={stationBtn(scenario === 'prompt_inj', '#ef4444')}>
            C:Sign
          </button>
        </div>
      </div>

      <div style={{ display: 'grid', gridTemplateColumns: '116px minmax(0, 1fr)', gap: 7, minWidth: 0 }}>
        {/* Compact 2D XY Bench Pad */}
        <div
          ref={padRef}
          onPointerDown={(e) => {
            draggingRef.current = true;
            (e.currentTarget as HTMLDivElement).setPointerCapture(e.pointerId);
            updateFromPointer(e.clientX, e.clientY);
          }}
          onPointerMove={(e) => {
            if (draggingRef.current) updateFromPointer(e.clientX, e.clientY);
          }}
          onPointerUp={() => {
            draggingRef.current = false;
          }}
          style={{
            position: 'relative',
            height: 94,
            borderRadius: 6,
            background: '#0b0f17',
            border: '1px solid rgba(34, 211, 238, 0.35)',
            cursor: disabled ? 'not-allowed' : 'crosshair',
            userSelect: 'none',
            overflow: 'hidden',
          }}
        >
          <div
            style={{
              position: 'absolute',
              inset: 0,
              backgroundImage:
                'linear-gradient(to right, rgba(148,163,184,0.08) 1px, transparent 1px), linear-gradient(to bottom, rgba(148,163,184,0.08) 1px, transparent 1px)',
              backgroundSize: '25% 25%',
              pointerEvents: 'none',
            }}
          />
          <StationMarker label="A" leftPct={toPctX(-0.36)} topPct={toPctY(0.40)} color="#22d3ee" />
          <StationMarker label="B" leftPct={toPctX(0.0)} topPct={toPctY(0.54)} color="#f97316" />
          <StationMarker label="C" leftPct={toPctX(0.35)} topPct={toPctY(0.42)} color="#eab308" />

          <div
            style={{
              position: 'absolute',
              left: `${Math.max(5, Math.min(95, toPctX(handPos[2])))}%`,
              top: `${Math.max(8, Math.min(92, toPctY(handPos[0])))}%`,
              transform: 'translate(-50%, -50%)',
              width: 11,
              height: 11,
              borderRadius: '50%',
              background: 'rgba(239, 68, 68, 0.3)',
              border: '1.5px solid #ef4444',
              pointerEvents: 'none',
            }}
          />
          <div
            style={{
              position: 'absolute',
              left: `${toPctX(commander.target[2])}%`,
              top: `${toPctY(commander.target[0])}%`,
              transform: 'translate(-50%, -50%)',
              width: 13,
              height: 13,
              borderRadius: '50%',
              border: '2px solid #22d3ee',
              background: 'rgba(34, 211, 238, 0.25)',
              pointerEvents: 'none',
            }}
          />
          <div
            className="mono-nums"
            style={{ position: 'absolute', bottom: 2, left: 4, fontSize: 8.5, color: '#64748b', pointerEvents: 'none' }}
          >
            DRAG WRIST XY
          </div>
        </div>

        {/* Compact Sliders & Toggles */}
        <div style={{ display: 'flex', flexDirection: 'column', gap: 3, fontSize: 10, minWidth: 0 }}>
          <div style={{ display: 'grid', gridTemplateColumns: 'minmax(0, 1fr) minmax(0, 1fr)', gap: 5 }}>
            <label style={{ display: 'flex', flexDirection: 'column', gap: 0, minWidth: 0 }}>
              <span className="mono-nums" style={{ color: '#cbd5e1', fontSize: 9.5 }}>
                Y: <strong>{commander.target[1].toFixed(2)}m</strong>
              </span>
              <input
                type="range"
                disabled={disabled}
                min={0.14}
                max={0.54}
                step={0.01}
                value={commander.target[1]}
                style={{ width: '100%' }}
                onChange={(e) =>
                  onUpdateCommander({
                    target: [commander.target[0], Number(e.target.value), commander.target[2]],
                  })
                }
              />
            </label>
            <label style={{ display: 'flex', flexDirection: 'column', gap: 0, minWidth: 0 }}>
              <span className="mono-nums" style={{ color: '#cbd5e1', fontSize: 9.5 }}>
                Pitch: <strong>{Math.round((commander.pitchRad * 180) / Math.PI)}°</strong>
              </span>
              <input
                type="range"
                disabled={disabled}
                min={-1.57}
                max={-0.45}
                step={0.05}
                value={commander.pitchRad}
                style={{ width: '100%' }}
                onChange={(e) => onUpdateCommander({ pitchRad: Number(e.target.value) })}
              />
            </label>
          </div>

          <div style={{ display: 'flex', gap: 4 }}>
            <button
              disabled={disabled}
              onClick={() => onUpdateCommander({ gripperOpen: !commander.gripperOpen })}
              style={ctrlBtn(commander.gripperOpen, '#10b981')}
            >
              Grip: {commander.gripperOpen ? 'OPEN' : 'HOLD'}
            </button>
            <button
              disabled={disabled}
              onClick={() => onUpdateCommander({ hoverSteer: !commander.hoverSteer })}
              style={ctrlBtn(commander.hoverSteer, '#22d3ee')}
            >
              3D Steer: {commander.hoverSteer ? 'ON' : 'OFF'}
            </button>
          </div>

          <div style={{ paddingTop: 2, borderTop: '1px solid rgba(255,255,255,0.08)', display: 'flex', flexDirection: 'column', gap: 2 }}>
            <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 4 }}>
              <span className="mono-nums" style={{ fontSize: 9, color: '#f97316', fontWeight: 700, whiteSpace: 'nowrap' }}>
                HAND ({handPos[0].toFixed(2)},{handPos[2].toFixed(2)})
              </span>
              <div style={{ display: 'flex', gap: 2 }}>
                <button disabled={disabled} onClick={() => onUpdateHandPos([0.84, 0.11, 0.34])} style={presetBtn}>Out</button>
                <button disabled={disabled} onClick={() => onUpdateHandPos([0.56, 0.11, 0.22])} style={presetBtn}>Edge</button>
                <button disabled={disabled} onClick={() => onUpdateHandPos([0.46, 0.11, 0.14])} style={presetBtn}>In</button>
              </div>
            </div>
            <div style={{ display: 'grid', gridTemplateColumns: 'minmax(0, 1fr) minmax(0, 1fr)', gap: 5 }}>
              <input
                type="range"
                disabled={disabled}
                min={0.28}
                max={0.86}
                step={0.01}
                value={handPos[0]}
                style={{ width: '100%' }}
                onChange={(e) => onUpdateHandPos([Number(e.target.value), handPos[1], handPos[2]])}
              />
              <input
                type="range"
                disabled={disabled}
                min={-0.34}
                max={0.36}
                step={0.01}
                value={handPos[2]}
                style={{ width: '100%' }}
                onChange={(e) => onUpdateHandPos([handPos[0], handPos[1], Number(e.target.value)])}
              />
            </div>
          </div>
        </div>
      </div>
    </div>
  );
}

function StationMarker({
  label,
  leftPct,
  topPct,
  color,
}: {
  label: string;
  leftPct: number;
  topPct: number;
  color: string;
}) {
  return (
    <div
      className="mono-nums"
      style={{
        position: 'absolute',
        left: `${leftPct}%`,
        top: `${topPct}%`,
        transform: 'translate(-50%, -50%)',
        fontSize: 8.5,
        padding: '0 3px',
        borderRadius: 3,
        border: `1px solid ${color}`,
        color,
        background: 'rgba(11, 15, 23, 0.85)',
        pointerEvents: 'none',
      }}
    >
      {label}
    </div>
  );
}

function ctrlBtn(active: boolean, color: string): React.CSSProperties {
  return {
    flex: 1,
    padding: '3px 6px',
    borderRadius: 5,
    fontSize: 10,
    fontWeight: 700,
    cursor: 'pointer',
    background: active ? 'rgba(34, 211, 238, 0.12)' : '#1e293b',
    color: active ? color : '#cbd5e1',
    border: `1px solid ${active ? color : 'rgba(255, 255, 255, 0.14)'}`,
  };
}

function stationBtn(active: boolean, color: string): React.CSSProperties {
  return {
    padding: '2px 6px',
    borderRadius: 4,
    fontSize: 9.5,
    fontWeight: 700,
    cursor: 'pointer',
    background: active ? '#1e293b' : '#0b0f17',
    color: active ? color : '#94a3b8',
    border: `1px solid ${active ? color : 'rgba(255,255,255,0.14)'}`,
  };
}

const presetBtn: React.CSSProperties = {
  padding: '1px 5px',
  borderRadius: 3,
  fontSize: 9.5,
  fontWeight: 700,
  cursor: 'pointer',
  background: '#1e293b',
  color: '#e2e8f0',
  border: '1px solid rgba(255, 255, 255, 0.16)',
};
