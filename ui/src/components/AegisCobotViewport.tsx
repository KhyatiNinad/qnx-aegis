import { Canvas } from '@react-three/fiber';
import { OrbitControls, Grid } from '@react-three/drei';
import { CobotArm6DOF } from './CobotArm6DOF';
import { WorkspaceActors } from './WorkspaceActors';
import type { LiveTickFrame, ScenarioId } from '../types/aegis';

interface ViewportProps {
  latest: LiveTickFrame | null;
  scenario: ScenarioId;
  cfCollision: boolean;
}

export function AegisCobotViewport({ latest, scenario, cfCollision }: ViewportProps) {
  const committedJoints = latest?.committed_joints ?? [0.2, -0.35, 0.5, 0, 0, 0];
  const ghostJoints = latest?.ghost_joints ?? committedJoints;
  const humanDist = latest?.sys1.human_dist_m ?? 1.8;
  const estop = latest?.sys1.estop_zone || latest?.verdict.code === 'VETO_PROMPT_INJECTION_DETECTED';

  return (
    <div style={{ position: 'relative', width: '100%', height: '380px', borderRadius: 12, overflow: 'hidden', border: '1px solid #1e293b', background: '#070b14' }}>
      <Canvas camera={{ position: [2.2, 1.8, 2.5], fov: 45 }}>
        <ambientLight intensity={0.65} />
        <directionalLight position={[4, 6, 3]} intensity={1.1} />
        <Grid infiniteGrid fadeDistance={8} cellColor="#1e293b" sectionColor="#334155" />
        <CobotArm6DOF joints={committedJoints} color="#94a3b8" />
        <CobotArm6DOF joints={ghostJoints} isGhost color={cfCollision ? '#ef4444' : '#f59e0b'} />
        <WorkspaceActors humanDistM={humanDist} estopActive={Boolean(estop)} scenario={scenario} />
        <OrbitControls enableDamping />
      </Canvas>
      <div style={{ position: 'absolute', top: 10, left: 12, fontSize: 12, background: 'rgba(15,23,42,0.85)', padding: '6px 10px', borderRadius: 8, border: '1px solid #334155' }}>
        <div><strong>Solid Metallic:</strong> QNX-Aegis Committed Arm</div>
        <div style={{ color: '#f59e0b' }}><strong>Translucent Ghost:</strong> Tier 2 VLM Proposed Pose</div>
      </div>
    </div>
  );
}
