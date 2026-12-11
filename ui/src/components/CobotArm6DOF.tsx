import { useRef } from 'react';
import { useFrame } from '@react-three/fiber';
import * as THREE from 'three';

interface CobotArmProps {
  joints: [number, number, number, number, number, number];
  isGhost?: boolean;
  color?: string;
  wristColor?: string;
}

export function CobotArm6DOF({
  joints,
  isGhost = false,
  color = '#94a3b8',
  wristColor = '#22d3ee',
}: CobotArmProps) {
  const j1Ref = useRef<THREE.Group>(null);
  const j2Ref = useRef<THREE.Group>(null);
  const j3Ref = useRef<THREE.Group>(null);

  useFrame(() => {
    if (j1Ref.current) j1Ref.current.rotation.y = THREE.MathUtils.lerp(j1Ref.current.rotation.y, joints[0], 0.25);
    if (j2Ref.current) j2Ref.current.rotation.z = THREE.MathUtils.lerp(j2Ref.current.rotation.z, joints[1], 0.25);
    if (j3Ref.current) j3Ref.current.rotation.z = THREE.MathUtils.lerp(j3Ref.current.rotation.z, joints[2], 0.25);
  });

  const matProps = isGhost
    ? { color, transparent: true, opacity: 0.44, wireframe: false, depthWrite: false }
    : { color, metalness: 0.68, roughness: 0.26 };

  return (
    <group position={[0, 0, 0]}>
      {/* Pedestal */}
      <mesh position={[0, 0.15, 0]}>
        <cylinderGeometry args={[0.22, 0.26, 0.3, 24]} />
        <meshStandardMaterial {...matProps} />
      </mesh>
      {/* J1 Base Rotation */}
      <group ref={j1Ref} position={[0, 0.3, 0]}>
        <mesh position={[0, 0.12, 0]}>
          <cylinderGeometry args={[0.14, 0.16, 0.24, 20]} />
          <meshStandardMaterial {...matProps} />
        </mesh>
        {/* J2 Shoulder */}
        <group ref={j2Ref} position={[0, 0.24, 0]}>
          <mesh position={[0, 0.45, 0]}>
            <boxGeometry args={[0.12, 0.9, 0.12]} />
            <meshStandardMaterial {...matProps} />
          </mesh>
          {/* J3 Elbow */}
          <group ref={j3Ref} position={[0, 0.9, 0]}>
            <mesh position={[0.35, 0, 0]}>
              <boxGeometry args={[0.7, 0.1, 0.1]} />
              <meshStandardMaterial {...matProps} />
            </mesh>
            {/* Wrist LED + Gripper */}
            <mesh position={[0.72, -0.06, 0]}>
              <cylinderGeometry args={[0.065, 0.065, 0.14, 16]} />
              <meshStandardMaterial
                color={isGhost ? color : wristColor}
                emissive={isGhost ? color : wristColor}
                emissiveIntensity={isGhost ? 0.35 : 0.65}
                transparent={isGhost}
                opacity={isGhost ? 0.55 : 1}
              />
            </mesh>
          </group>
        </group>
      </group>
    </group>
  );
}
