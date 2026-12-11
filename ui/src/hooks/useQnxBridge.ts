import { useCallback, useEffect, useRef, useState } from 'react';
import type {
  CounterfactualResult,
  LiveTickFrame,
  ScenarioId,
  VerifyResult,
} from '../types/aegis';

export function useQnxBridge(wsUrl = 'ws://127.0.0.1:9090') {
  const [connected, setConnected] = useState(false);
  const [paused, setPaused] = useState(false);
  const [history, setHistory] = useState<LiveTickFrame[]>([]);
  const [scrubIndex, setScrubIndex] = useState<number | null>(null);
  const [verifyResult, setVerifyResult] = useState<VerifyResult | null>(null);
  const [cfResult, setCfResult] = useState<CounterfactualResult | null>(null);
  const [scenario, setScenario] = useState<ScenarioId>('normal');
  const [cartridge, setCartridge] = useState<'robotics' | 'automotive' | 'medical'>('robotics');
  const wsRef = useRef<WebSocket | null>(null);
  const pausedRef = useRef(false);
  pausedRef.current = paused;

  useEffect(() => {
    let timer: number | undefined;
    const connect = () => {
      const ws = new WebSocket(wsUrl);
      wsRef.current = ws;

      ws.onopen = () => setConnected(true);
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
              setHistory((prev) => {
                const next = [...prev, msg as LiveTickFrame];
                return next.length > 300 ? next.slice(next.length - 300) : next;
              });
            }
          } else if (msg.type === 'VERIFY_RESULT') {
            setVerifyResult(msg as VerifyResult);
          } else if (msg.type === 'COUNTERFACTUAL_RESULT') {
            setCfResult(msg as CounterfactualResult);
          }
        } catch {
          /* ignore malformed frames */
        }
      };
    };
    connect();
    return () => {
      if (timer) window.clearTimeout(timer);
      wsRef.current?.close();
    };
  }, [wsUrl]);

  const sendCmd = useCallback((payload: object) => {
    if (wsRef.current?.readyState === WebSocket.OPEN) {
      wsRef.current.send(JSON.stringify(payload));
    }
  }, []);

  const triggerScenario = useCallback(
    (id: ScenarioId) => {
      setScenario(id);
      setCfResult(null);
      sendCmd({ cmd: 'INJECT_SCENARIO', scenario: id });
      fetch('/api/scenario', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ scenario: id }),
      }).catch(() => {});
    },
    [sendCmd],
  );

  const loadCartridge = useCallback(
    (name: 'robotics' | 'automotive' | 'medical') => {
      setCartridge(name);
      sendCmd({ cmd: 'LOAD_CARTRIDGE', cartridge: name });
    },
    [sendCmd],
  );

  const verifyChain = useCallback(() => {
    sendCmd({ cmd: 'VERIFY_CHAIN' });
  }, [sendCmd]);

  const runCounterfactual = useCallback(
    (disableFirewall: boolean) => {
      sendCmd({ cmd: 'RUN_COUNTERFACTUAL', disable_firewall: disableFirewall });
    },
    [sendCmd],
  );

  const latest =
    scrubIndex !== null && history[scrubIndex]
      ? history[scrubIndex]
      : history[history.length - 1] ?? null;

  return {
    connected,
    paused,
    setPaused,
    history,
    latest,
    scrubIndex,
    setScrubIndex,
    verifyResult,
    cfResult,
    scenario,
    cartridge,
    triggerScenario,
    loadCartridge,
    verifyChain,
    runCounterfactual,
  };
}
