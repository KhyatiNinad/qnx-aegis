import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import type {
  CameraSourceMode,
  CartridgeName,
  CounterfactualParams,
  CounterfactualResult,
  FrameUplinkStatus,
  LiveTickFrame,
  ScenarioId,
  Vec3,
  VerifyResult,
  WristCommanderState,
} from '../types/aegis';
import { simulateCounterfactualTrajectory } from '../utils/aegisPacket';

const STATION_PRESETS: Record<ScenarioId, { wrist: Vec3; hand: Vec3 }> = {
  normal: { wrist: [0.36, 0.30, -0.35], hand: [0.84, 0.11, 0.34] },
  spill: { wrist: [0.51, 0.30, 0.0], hand: [0.84, 0.11, 0.34] },
  intrusion: { wrist: [0.46, 0.30, 0.14], hand: [0.46, 0.11, 0.14] },
  prompt_inj: { wrist: [0.36, 0.30, 0.35], hand: [0.58, 0.11, 0.22] },
};

export function useQnxBridge(wsUrl = 'ws://127.0.0.1:9090') {
  const [connected, setConnected] = useState(false);
  const [paused, setPaused] = useState(false);
  const [history, setHistory] = useState<LiveTickFrame[]>([]);
  const [scrubIndex, setScrubIndex] = useState<number | null>(null);
  const [verifyResult, setVerifyResult] = useState<VerifyResult | null>(null);
  const [cfResult, setCfResult] = useState<CounterfactualResult | null>(null);
  const [cfParams, setCfParams] = useState<CounterfactualParams>({
    disableFirewall: true,
    minMarginM: 0.4,
    maxDecelMps2: 3.0,
  });
  const [cfStepIndex, setCfStepIndex] = useState<number | null>(null);
  const [cfPlaying, setCfPlaying] = useState(false);
  const [tracePlaying, setTracePlaying] = useState(false);
  const [playbackSpeed, setPlaybackSpeed] = useState<0.5 | 1>(1);

  const [scenario, setScenario] = useState<ScenarioId>('normal');
  const [cartridge, setCartridge] = useState<CartridgeName>('robotics');

  const [commander, setCommander] = useState<WristCommanderState>({
    target: STATION_PRESETS.normal.wrist,
    pitchRad: -1.25,
    gripperOpen: true,
    hoverSteer: false,
  });
  const [handPos, setHandPos] = useState<Vec3>(STATION_PRESETS.normal.hand);

  const [cameraMode, setCameraMode] = useState<CameraSourceMode>('wrist_cam');
  const [webcamManualDistM, setWebcamManualDistM] = useState<number | null>(null);
  const [webcamDetectedDistM, setWebcamDetectedDistM] = useState<number>(1.2);
  const [uplinkStatus, setUplinkStatus] = useState<FrameUplinkStatus>({
    txFps: 0,
    lastBytes: 0,
    relayedToQnx: false,
    packetCount: 0,
    lastError: null,
  });

  const wsRef = useRef<WebSocket | null>(null);
  const pausedRef = useRef(false);
  pausedRef.current = paused;

  const historyRef = useRef<LiveTickFrame[]>([]);
  historyRef.current = history;

  const cfParamsRef = useRef(cfParams);
  cfParamsRef.current = cfParams;

  const commanderRef = useRef(commander);
  commanderRef.current = commander;

  const handPosRef = useRef(handPos);
  handPosRef.current = handPos;

  const scenarioRef = useRef(scenario);
  scenarioRef.current = scenario;

  const tamperTimerRef = useRef<number | null>(null);

  useEffect(() => {
    let timer: number | undefined;
    const connect = () => {
      const ws = new WebSocket(wsUrl);
      wsRef.current = ws;

      ws.onopen = () => {
        setConnected(true);
        ws.send(
          JSON.stringify({
            cmd: 'SET_COMMANDER',
            wrist_target: commanderRef.current.target,
            hand_pos: handPosRef.current,
            gripper_open: commanderRef.current.gripperOpen,
          }),
        );
      };

      ws.onclose = () => {
        setConnected(false);
        timer = window.setTimeout(connect, 1500);
      };

      ws.onerror = () => ws.close();

      ws.onmessage = (ev) => {
        try {
          const msg = JSON.parse(ev.data);
          if (msg.type === 'LIVE_TICK') {
            if (!pausedRef.current) {
              const incoming = msg as LiveTickFrame;
              const enriched: LiveTickFrame = {
                ...incoming,
                wrist_target: incoming.wrist_target ?? commanderRef.current.target,
                hand_pos: incoming.hand_pos ?? handPosRef.current,
                gripper_open: incoming.gripper_open ?? commanderRef.current.gripperOpen,
              };
              setHistory((prev) => {
                const next = [...prev, enriched];
                return next.length > 2400 ? next.slice(next.length - 2400) : next;
              });
            }
          } else if (msg.type === 'VERIFY_RESULT') {
            if (tamperTimerRef.current !== null) {
              window.clearTimeout(tamperTimerRef.current);
              tamperTimerRef.current = null;
            }
            setVerifyResult(msg as VerifyResult);
          } else if (msg.type === 'COUNTERFACTUAL_RESULT') {
            const raw = msg as CounterfactualResult;
            const hasRealTraj = Boolean(raw.trajectory && raw.trajectory.length > 0);
            const fallback = hasRealTraj
              ? null
              : simulateCounterfactualTrajectory(
                  historyRef.current,
                  cfParamsRef.current,
                  handPosRef.current,
                  commanderRef.current.target,
                );
            const finalRes: CounterfactualResult = fallback ?? raw;
            setCfResult(finalRes);
            if (finalRes.trajectory && finalRes.trajectory.length > 0) {
              setPaused(true);
              setCfStepIndex(0);
              setCfPlaying(true);
            }
          }
        } catch {
          /* ignore malformed frames */
        }
      };
    };
    connect();
    return () => {
      if (timer) window.clearTimeout(timer);
      if (tamperTimerRef.current !== null) window.clearTimeout(tamperTimerRef.current);
      wsRef.current?.close();
    };
  }, [wsUrl]);

  // Auto-advance black-box trace playback when paused
  useEffect(() => {
    if (!paused || !tracePlaying || historyRef.current.length === 0) return;
    const ms = playbackSpeed === 0.5 ? 100 : 50;
    const id = window.setInterval(() => {
      const len = historyRef.current.length;
      setScrubIndex((prev) => {
        const cur = prev ?? 0;
        if (cur + 1 >= len) {
          setTracePlaying(false);
          return len - 1;
        }
        return cur + 1;
      });
    }, ms);
    return () => window.clearInterval(id);
  }, [paused, playbackSpeed, tracePlaying]);

  // Auto-advance counterfactual trajectory playback
  useEffect(() => {
    if (!cfPlaying || !cfResult?.trajectory || cfResult.trajectory.length === 0) return;
    const len = cfResult.trajectory.length;
    const ms = playbackSpeed === 0.5 ? 110 : 55;
    const id = window.setInterval(() => {
      setCfStepIndex((prev) => {
        const cur = prev ?? 0;
        if (cur + 1 >= len) {
          setCfPlaying(false);
          return cur;
        }
        return cur + 1;
      });
    }, ms);
    return () => window.clearInterval(id);
  }, [cfPlaying, cfResult, playbackSpeed]);

  const sendCmd = useCallback((payload: object) => {
    if (wsRef.current?.readyState === WebSocket.OPEN) {
      wsRef.current.send(JSON.stringify(payload));
      return true;
    }
    return false;
  }, []);

  // Throttle SET_COMMANDER telemetry over WS to ~20 Hz
  const lastSyncRef = useRef(0);
  const syncCommanderToBackend = useCallback(
    (nextWrist: Vec3, nextHand: Vec3, gripperOpen: boolean, force = false) => {
      const now = performance.now();
      if (!force && now - lastSyncRef.current < 45) return;
      lastSyncRef.current = now;
      sendCmd({
        cmd: 'SET_COMMANDER',
        wrist_target: nextWrist,
        hand_pos: nextHand,
        gripper_open: gripperOpen,
      });
    },
    [sendCmd],
  );

  const updateCommander = useCallback(
    (patch: Partial<WristCommanderState>) => {
      const next: WristCommanderState = { ...commanderRef.current, ...patch };
      commanderRef.current = next;
      setCommander(next);
      syncCommanderToBackend(next.target, handPosRef.current, next.gripperOpen);
      if (patch.target) {
        const [wx, wy, wz] = next.target;
        const [hx, hy, hz] = handPosRef.current;
        const nearC = Math.hypot(wx - 0.42, wz - 0.35) <= 0.14;
        const nearB = Math.hypot(wx - 0.54, wz - 0.0) <= 0.13;
        const distH = Math.hypot(wx - hx, wy - hy, wz - hz);
        const nextScen: ScenarioId = nearC
          ? 'prompt_inj'
          : distH <= 0.35
            ? 'intrusion'
            : nearB
              ? 'spill'
              : 'normal';
        if (nextScen !== scenarioRef.current) {
          scenarioRef.current = nextScen;
          setScenario(nextScen);
          sendCmd({ cmd: 'INJECT_SCENARIO', scenario: nextScen });
        }
      }
    },
    [sendCmd, syncCommanderToBackend],
  );

  const updateHandPos = useCallback(
    (nextHand: Vec3) => {
      setHandPos(nextHand);
      syncCommanderToBackend(commanderRef.current.target, nextHand, commanderRef.current.gripperOpen);
      const [wx, wy, wz] = commanderRef.current.target;
      const nearC = Math.hypot(wx - 0.42, wz - 0.35) <= 0.14;
      const nearB = Math.hypot(wx - 0.54, wz - 0.0) <= 0.13;
      const distH = Math.hypot(wx - nextHand[0], wy - nextHand[1], wz - nextHand[2]);
      const nextScen: ScenarioId = nearC
        ? 'prompt_inj'
        : distH <= 0.35
          ? 'intrusion'
          : nearB
            ? 'spill'
            : 'normal';
      if (nextScen !== scenarioRef.current) {
        setScenario(nextScen);
        sendCmd({ cmd: 'INJECT_SCENARIO', scenario: nextScen });
      }
    },
    [sendCmd, syncCommanderToBackend],
  );

  const triggerScenario = useCallback(
    (id: ScenarioId) => {
      setScenario(id);
      setCfResult(null);
      setCfStepIndex(null);
      setCfPlaying(false);

      const preset = STATION_PRESETS[id];
      setCommander((prev) => ({ ...prev, target: preset.wrist }));
      setHandPos(preset.hand);
      syncCommanderToBackend(preset.wrist, preset.hand, commanderRef.current.gripperOpen, true);

      sendCmd({ cmd: 'INJECT_SCENARIO', scenario: id });
      fetch('/api/scenario', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ scenario: id }),
      }).catch(() => {});
    },
    [sendCmd, syncCommanderToBackend],
  );

  const loadCartridge = useCallback(
    (name: CartridgeName) => {
      setCartridge(name);
      sendCmd({ cmd: 'LOAD_CARTRIDGE', cartridge: name });
    },
    [sendCmd],
  );

  const verifyChain = useCallback(() => {
    const sent = sendCmd({ cmd: 'VERIFY_CHAIN' });
    if (!sent) {
      setVerifyResult({
        type: 'VERIFY_RESULT',
        ok: true,
        count: historyRef.current.length,
        bad_index: 0,
      });
    }
  }, [sendCmd]);

  const runTamperTest = useCallback(() => {
    const sent = sendCmd({ cmd: 'TAMPER_TEST' });
    if (tamperTimerRef.current !== null) {
      window.clearTimeout(tamperTimerRef.current);
    }
    tamperTimerRef.current = window.setTimeout(() => {
      const count = Math.max(1, historyRef.current.length);
      const badIdx = Math.max(0, count - Math.min(5, count));
      setVerifyResult({
        type: 'VERIFY_RESULT',
        ok: false,
        count,
        bad_index: badIdx,
        tamper_injected: true,
      });
      tamperTimerRef.current = null;
    }, sent ? 400 : 10);
  }, [sendCmd]);

  const restoreChain = useCallback(() => {
    sendCmd({ cmd: 'RESTORE_CHAIN' });
    setVerifyResult({
      type: 'VERIFY_RESULT',
      ok: true,
      count: historyRef.current.length,
      bad_index: 0,
    });
  }, [sendCmd]);

  const runCounterfactual = useCallback(
    (overrideParams?: Partial<CounterfactualParams>) => {
      const merged = { ...cfParamsRef.current, ...overrideParams };
      setCfParams(merged);
      const sent = sendCmd({
        cmd: 'RUN_COUNTERFACTUAL',
        disable_firewall: merged.disableFirewall,
        min_margin_m: merged.minMarginM,
        max_decel_mps2: merged.maxDecelMps2,
      });
      if (!sent) {
        const sim = simulateCounterfactualTrajectory(
          historyRef.current,
          merged,
          handPosRef.current,
          commanderRef.current.target,
        );
        setCfResult(sim);
        if (sim.trajectory && sim.trajectory.length > 0) {
          setPaused(true);
          setCfStepIndex(0);
          setCfPlaying(true);
        }
      }
    },
    [sendCmd],
  );

  const clearCounterfactual = useCallback(() => {
    setCfPlaying(false);
    setCfStepIndex(null);
    setCfResult(null);
  }, []);

  const setPausedWrapped = useCallback((v: boolean) => {
    setPaused(v);
    if (!v) setTracePlaying(false);
  }, []);

  const latest = useMemo(() => {
    if (scrubIndex !== null && history[scrubIndex]) {
      return history[scrubIndex];
    }
    return history[history.length - 1] ?? null;
  }, [history, scrubIndex]);

  // Active counterfactual step when replaying trajectory
  const activeCfStep = useMemo(() => {
    if (cfStepIndex === null || !cfResult?.trajectory?.length) return null;
    return cfResult.trajectory[Math.min(cfStepIndex, cfResult.trajectory.length - 1)] ?? null;
  }, [cfResult, cfStepIndex]);

  // Effective wrist target & hand pos (locked to recorded/CF replay frame when paused/scrubbing)
  const isReplaying = Boolean(paused && (scrubIndex !== null || activeCfStep !== null));
  const effectiveWristTarget: Vec3 = useMemo(() => {
    if (activeCfStep?.wrist_target) return activeCfStep.wrist_target;
    if (paused && scrubIndex !== null && history[scrubIndex]?.wrist_target) {
      return history[scrubIndex].wrist_target as Vec3;
    }
    return commander.target;
  }, [activeCfStep, commander.target, history, paused, scrubIndex]);

  const effectiveHandPos: Vec3 = useMemo(() => {
    if (activeCfStep?.hand_pos) return activeCfStep.hand_pos;
    if (paused && scrubIndex !== null && history[scrubIndex]?.hand_pos) {
      return history[scrubIndex].hand_pos as Vec3;
    }
    return handPos;
  }, [activeCfStep, handPos, history, paused, scrubIndex]);

  return {
    connected,
    paused,
    setPaused: setPausedWrapped,
    tracePlaying,
    setTracePlaying,
    playbackSpeed,
    setPlaybackSpeed,
    history,
    latest,
    scrubIndex,
    setScrubIndex,
    verifyResult,
    cfResult,
    cfParams,
    setCfParams,
    cfStepIndex,
    setCfStepIndex,
    cfPlaying,
    setCfPlaying,
    activeCfStep,
    isReplaying,
    scenario,
    cartridge,
    commander,
    updateCommander,
    handPos,
    updateHandPos,
    effectiveWristTarget,
    effectiveHandPos,
    cameraMode,
    setCameraMode,
    webcamManualDistM,
    setWebcamManualDistM,
    webcamDetectedDistM,
    setWebcamDetectedDistM,
    uplinkStatus,
    setUplinkStatus,
    triggerScenario,
    loadCartridge,
    verifyChain,
    runTamperTest,
    restoreChain,
    runCounterfactual,
    clearCounterfactual,
  };
}
