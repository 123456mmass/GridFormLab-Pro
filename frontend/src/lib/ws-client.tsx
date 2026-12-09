"use client";

import React, { createContext, useCallback, useContext, useEffect, useRef, useState } from "react";
import type {
  AppToast,
  BackgroundJob,
  BinarySeriesItem,
  CatalogPayload,
  LiveSnapshot,
  LiveTrackData,
  ModeInterval,
  PendingSimOverride,
  RatioReport,
  RunSummary,
  SssaResult,
  TrajectoryBinaryResult,
} from "@/lib/types";

type PushHandler = (msg: Record<string, unknown>) => void;

export interface JobTracksPair {
  primary?: LiveTrackData;
  baseline?: LiveTrackData;
}

interface WsContextValue {
  connected: boolean;
  connecting: boolean;
  latencyMs: number | null;
  errorMsg: string | null;
  catalog: CatalogPayload | null;
  cpuCount: number;
  activeCaseId: string;
  setActiveCaseId: (caseId: string) => void;
  refreshCatalog: () => Promise<CatalogPayload>;
  reconnect: () => void;
  request: <T = Record<string, unknown>>(type: string, payload?: Record<string, unknown>) => Promise<T>;
  queryTrajectory: (opts: {
    run_id: string;
    columns: string[];
    slot?: string;
    t_min?: number | null;
    t_max?: number | null;
    max_points?: number;
  }) => Promise<TrajectoryBinaryResult>;
  subscribe: (fn: PushHandler) => () => void;
  // Persistent server-scoped background jobs + live telemetry + pop-up notifications
  jobs: BackgroundJob[];
  activeSimJobId: string | null;
  setActiveSimJobId: (jobId: string | null) => void;
  activeRatioJobId: string | null;
  setActiveRatioJobId: (jobId: string | null) => void;
  activeSssaJobId: string | null;
  setActiveSssaJobId: (jobId: string | null) => void;
  activeOptimizerJobId: string | null;
  setActiveOptimizerJobId: (jobId: string | null) => void;
  activeContingencyJobId: string | null;
  setActiveContingencyJobId: (jobId: string | null) => void;
  pendingSimOverride: PendingSimOverride | null;
  setPendingSimOverride: (ov: PendingSimOverride | null) => void;
  telemetryVersion: number;
  getJobTracks: (jobId: string) => JobTracksPair | undefined;
  getRatioLiveReport: (jobId: string) => RatioReport | undefined;
  getJobLiveReport: <T = unknown>(jobId: string) => T | undefined;
  fetchJobDetail: (jobId: string) => Promise<{ job: BackgroundJob; tracks?: JobTracksPair; report?: unknown }>;
  controlJob: (jobId: string, command: string, payload?: unknown) => Promise<void>;
  toasts: AppToast[];
  pushToast: (toast: Omit<AppToast, "id" | "createdAt">) => void;
  dismissToast: (id: string) => void;
}

const WsContext = createContext<WsContextValue | null>(null);

function resolveWsUrl(): string {
  if (typeof process !== "undefined" && process.env.NEXT_PUBLIC_WS_URL) {
    return process.env.NEXT_PUBLIC_WS_URL;
  }
  if (typeof window !== "undefined") {
    const host = window.location.hostname || "127.0.0.1";
    return `ws://${host}:8765/ws`;
  }
  return "ws://127.0.0.1:8765/ws";
}

function emptyTrack(): LiveTrackData {
  return {
    t: [],
    f_sys_hz: [],
    v_min_pu: [],
    ibr_ids: [],
    sg_ids: [],
    ibr_p: {},
    ibr_q: {},
    ibr_v: {},
    ibr_f: {},
    ibr_mode: {},
    ibr_sev: {},
    sg_p: {},
    sg_q: {},
    sg_f: {},
    mode_intervals: [],
    mode_events: [],
    latest_snapshot: null,
    halted_at_t: null,
    converged: null,
  };
}

function appendDeltaToTrack(
  buf: LiveTrackData,
  point?: {
    t: number;
    f_sys_hz: number;
    v_min_pu: number;
    ibrs?: Record<string, { p: number; q: number; v: number; f: number; mode: number; sev: number }>;
    // p/q arrive as null while the SG breaker is open (strict JSON has no NaN)
    sgs?: Record<string, { p: number | null; q: number | null; f: number; online: number }>;
  } | null,
  snapshot?: LiveSnapshot | null,
  modeIntervals?: ModeInterval[] | null
) {
  if (snapshot) buf.latest_snapshot = snapshot;
  if (modeIntervals) buf.mode_intervals = modeIntervals;
  if (!point || typeof point.t !== "number") return;
  if (buf.t.length > 0 && point.t <= buf.t[buf.t.length - 1] + 1e-12) return;

  buf.t.push(point.t);
  buf.f_sys_hz.push(point.f_sys_hz);
  buf.v_min_pu.push(point.v_min_pu);

  for (const [rid, vals] of Object.entries(point.ibrs ?? {})) {
    if (!buf.ibr_p[rid]) {
      buf.ibr_ids.push(rid);
      buf.ibr_p[rid] = [];
      buf.ibr_q[rid] = [];
      buf.ibr_v[rid] = [];
      buf.ibr_f[rid] = [];
      buf.ibr_mode[rid] = [];
      buf.ibr_sev[rid] = [];
    }
    const prevModeArr = buf.ibr_mode[rid];
    const prevMode = prevModeArr.length > 0 ? prevModeArr[prevModeArr.length - 1] : null;
    if (prevMode !== null && prevMode !== vals.mode) {
      buf.mode_events.push({ t: point.t, ibr_id: rid, from: prevMode, to: vals.mode });
    }
    buf.ibr_p[rid].push(vals.p);
    buf.ibr_q[rid].push(vals.q);
    buf.ibr_v[rid].push(vals.v);
    buf.ibr_f[rid].push(vals.f);
    buf.ibr_mode[rid].push(vals.mode);
    buf.ibr_sev[rid].push(vals.sev);
  }

  for (const [sid, vals] of Object.entries(point.sgs ?? {})) {
    if (!buf.sg_p[sid]) {
      buf.sg_ids.push(sid);
      buf.sg_p[sid] = [];
      buf.sg_q[sid] = [];
      buf.sg_f[sid] = [];
    }
    // Open breaker: keep a NaN gap instead of drawing P = Q = 0
    buf.sg_p[sid].push(vals.p ?? Number.NaN);
    buf.sg_q[sid].push(vals.q ?? Number.NaN);
    buf.sg_f[sid].push(vals.f);
  }

  if (buf.t.length > 1600) {
    const dec = <T,>(arr: T[]) => arr.filter((_, i) => i % 2 === 0);
    buf.t = dec(buf.t);
    buf.f_sys_hz = dec(buf.f_sys_hz);
    buf.v_min_pu = dec(buf.v_min_pu);
    for (const k of Object.keys(buf.ibr_p)) {
      buf.ibr_p[k] = dec(buf.ibr_p[k]);
      buf.ibr_q[k] = dec(buf.ibr_q[k]);
      buf.ibr_v[k] = dec(buf.ibr_v[k]);
      buf.ibr_f[k] = dec(buf.ibr_f[k]);
      buf.ibr_mode[k] = dec(buf.ibr_mode[k]);
      buf.ibr_sev[k] = dec(buf.ibr_sev[k]);
    }
    for (const k of Object.keys(buf.sg_p)) {
      buf.sg_p[k] = dec(buf.sg_p[k]);
      buf.sg_q[k] = dec(buf.sg_q[k]);
      buf.sg_f[k] = dec(buf.sg_f[k]);
    }
  }
}

function decodeBinaryTrajectory(buf: ArrayBuffer): { req_id: string; result: TrajectoryBinaryResult } {
  const view = new DataView(buf);
  const hdrLen = view.getUint32(0, true);
  const hdrText = new TextDecoder().decode(new Uint8Array(buf, 4, hdrLen));
  const hdr = JSON.parse(hdrText) as {
    req_id: string;
    run_id: string;
    slot: string;
    t_min: number;
    t_max: number;
    series: Array<{ column: string; length: number }>;
  };

  let offset = 4 + hdrLen;
  const seriesMap: Record<string, BinarySeriesItem> = {};
  for (const s of hdr.series) {
    const n = s.length;
    const t = new Float64Array(buf, offset, n);
    offset += n * 8;
    const y = new Float64Array(buf, offset, n);
    offset += n * 8;
    seriesMap[s.column] = { column: s.column, t, y };
  }
  return {
    req_id: hdr.req_id || "",
    result: {
      run_id: hdr.run_id,
      slot: hdr.slot || "primary",
      t_min: hdr.t_min,
      t_max: hdr.t_max,
      series: seriesMap,
    },
  };
}

export function HybridWsProvider({ children }: { children: React.ReactNode }) {
  const [connected, setConnected] = useState(false);
  const [connecting, setConnecting] = useState(true);
  const [latencyMs, setLatencyMs] = useState<number | null>(null);
  const [errorMsg, setErrorMsg] = useState<string | null>(null);
  const [catalog, setCatalog] = useState<CatalogPayload | null>(null);
  const [cpuCount, setCpuCount] = useState(8);
  const [activeCaseId, setActiveCaseId] = useState("ne39_5sg5ibr");

  const [jobs, setJobs] = useState<BackgroundJob[]>([]);
  const [activeSimJobId, setActiveSimJobId] = useState<string | null>(null);
  const [activeRatioJobId, setActiveRatioJobId] = useState<string | null>(null);
  const [activeSssaJobId, setActiveSssaJobId] = useState<string | null>(null);
  const [activeOptimizerJobId, setActiveOptimizerJobId] = useState<string | null>(null);
  const [activeContingencyJobId, setActiveContingencyJobId] = useState<string | null>(null);
  const [pendingSimOverride, setPendingSimOverride] = useState<PendingSimOverride | null>(null);
  const [telemetryVersion, setTelemetryVersion] = useState(0);
  const [toasts, setToasts] = useState<AppToast[]>([]);

  const wsRef = useRef<WebSocket | null>(null);
  const reqSeqRef = useRef(1);
  const pendingRef = useRef<
    Map<
      string,
      {
        resolve: (v: unknown) => void;
        reject: (err: Error) => void;
        timer: ReturnType<typeof setTimeout>;
      }
    >
  >(new Map());
  const subscribersRef = useRef<Set<PushHandler>>(new Set());
  const tracksRef = useRef<Record<string, JobTracksPair>>({});
  const ratioReportsRef = useRef<Record<string, unknown>>({});
  const telemetryThrottleRef = useRef<ReturnType<typeof setTimeout> | null>(null);
  const retryRef = useRef(0);
  const retryTimerRef = useRef<ReturnType<typeof setTimeout> | null>(null);
  const pingTimerRef = useRef<ReturnType<typeof setInterval> | null>(null);

  const dismissToast = useCallback((id: string) => {
    setToasts((prev) => prev.filter((t) => t.id !== id));
  }, []);

  const pushToast = useCallback((toast: Omit<AppToast, "id" | "createdAt">) => {
    const id = `toast_${Date.now()}_${Math.random().toString(36).slice(2, 6)}`;
    setToasts((prev) => [{ ...toast, id, createdAt: Date.now() }, ...prev.slice(0, 4)]);
    if (toast.kind !== "error") {
      setTimeout(() => {
        setToasts((prev) => prev.filter((t) => t.id !== id));
      }, 9000);
    }
  }, []);

  const bumpTelemetry = useCallback(() => {
    if (telemetryThrottleRef.current) return;
    telemetryThrottleRef.current = setTimeout(() => {
      telemetryThrottleRef.current = null;
      setTelemetryVersion((v) => v + 1);
    }, 140);
  }, []);

  const upsertJob = useCallback((job: BackgroundJob) => {
    setJobs((prev) => {
      const idx = prev.findIndex((j) => j.job_id === job.job_id);
      if (idx === -1) return [job, ...prev.slice(0, 24)];
      const next = [...prev];
      next[idx] = job;
      return next;
    });
  }, []);

  const rejectAllPending = useCallback((reason: string) => {
    for (const [id, entry] of pendingRef.current.entries()) {
      clearTimeout(entry.timer);
      entry.reject(new Error(reason));
      pendingRef.current.delete(id);
    }
  }, []);

  const rawSendRequest = useCallback(
    <T = Record<string, unknown>>(type: string, payload: Record<string, unknown> = {}, timeoutMs = 180000): Promise<T> => {
      const ws = wsRef.current;
      if (!ws || ws.readyState !== WebSocket.OPEN) {
        return Promise.reject(new Error("WebSocket server is not connected."));
      }
      const req_id = `r${reqSeqRef.current++}`;
      return new Promise<T>((resolve, reject) => {
        const timer = setTimeout(() => {
          pendingRef.current.delete(req_id);
          reject(new Error(`Request '${type}' timed out.`));
        }, timeoutMs);
        pendingRef.current.set(req_id, {
          resolve: resolve as (v: unknown) => void,
          reject,
          timer,
        });
        ws.send(JSON.stringify({ type, req_id, ...payload }));
      });
    },
    []
  );

  const connect = useCallback(() => {
    if (retryTimerRef.current) {
      clearTimeout(retryTimerRef.current);
      retryTimerRef.current = null;
    }
    if (wsRef.current && (wsRef.current.readyState === WebSocket.OPEN || wsRef.current.readyState === WebSocket.CONNECTING)) {
      return;
    }
    setConnecting(true);
    setErrorMsg(null);
    const ws = new WebSocket(resolveWsUrl());
    ws.binaryType = "arraybuffer";
    wsRef.current = ws;

    ws.onopen = () => {
      retryRef.current = 0;
      setConnected(true);
      setConnecting(false);
      setErrorMsg(null);

      rawSendRequest<CatalogPayload & { type: string }>("get_catalog")
        .then((res) => {
          setCatalog({
            solvers: res.solvers,
            methods: res.methods,
            cases: res.cases,
            studies: res.studies,
            runs: res.runs,
          });
        })
        .catch((err) => setErrorMsg(String(err.message || err)));

      rawSendRequest<{ jobs: BackgroundJob[]; cpu_count?: number }>("list_jobs")
        .then((res) => {
          setJobs(res.jobs ?? []);
          if (typeof res.cpu_count === "number") setCpuCount(res.cpu_count);
          const runningSim = (res.jobs ?? []).find(
            (j) => (j.kind === "simulation" || j.kind === "simulation_pair") && (j.status === "running" || j.status === "paused")
          );
          if (runningSim) setActiveSimJobId((cur) => cur ?? runningSim.job_id);
          const runningRatio = (res.jobs ?? []).find((j) => j.kind === "ratio_sweep" && j.status === "running");
          if (runningRatio) setActiveRatioJobId((cur) => cur ?? runningRatio.job_id);
        })
        .catch(() => {});

      const t0 = performance.now();
      rawSendRequest("ping", { ts: Date.now() }, 5000)
        .then(() => setLatencyMs(Math.max(1, Math.round(performance.now() - t0))))
        .catch(() => {});
    };

    ws.onmessage = (ev) => {
      if (ev.data instanceof ArrayBuffer) {
        try {
          const { req_id, result } = decodeBinaryTrajectory(ev.data);
          const entry = pendingRef.current.get(req_id);
          if (entry) {
            clearTimeout(entry.timer);
            pendingRef.current.delete(req_id);
            entry.resolve(result);
          }
        } catch (err) {
          setErrorMsg(err instanceof Error ? err.message : "Failed to decode binary trajectory.");
        }
        return;
      }

      if (typeof ev.data === "string") {
        let msg: Record<string, unknown>;
        try {
          msg = JSON.parse(ev.data) as Record<string, unknown>;
        } catch {
          return;
        }
        const mtype = String(msg.type || "");
        const req_id = String(msg.req_id || "");

        // Persistent server-scoped background job broadcasts
        if (mtype === "job_update") {
          const job = msg.job as BackgroundJob;
          if (job) {
            upsertJob(job);
            if (msg.report) {
              ratioReportsRef.current[job.job_id] = msg.report as RatioReport;
              bumpTelemetry();
            }
          }
          for (const fn of subscribersRef.current) fn(msg);
          return;
        }

        if (mtype === "job_telemetry") {
          const jobId = String(msg.job_id || "");
          const track = (msg.track === "baseline" ? "baseline" : "primary") as "primary" | "baseline";
          if (jobId) {
            if (!tracksRef.current[jobId]) tracksRef.current[jobId] = {};
            if (!tracksRef.current[jobId][track]) tracksRef.current[jobId][track] = emptyTrack();
            appendDeltaToTrack(
              tracksRef.current[jobId][track]!,
              msg.point as Parameters<typeof appendDeltaToTrack>[1],
              (msg.snapshot as LiveSnapshot | null) ?? null,
              (msg.mode_intervals as ModeInterval[] | null) ?? null
            );
            bumpTelemetry();
          }
          for (const fn of subscribersRef.current) fn(msg);
          return;
        }

        if (mtype === "job_sssa") {
          const jobId = String(msg.job_id || "");
          const sssa = msg.sssa as SssaResult;
          setJobs((prev) => prev.map((j) => (j.job_id === jobId ? { ...j, latest_sssa: sssa } : j)));
          pushToast({
            kind: sssa.passed ? "success" : "warning",
            title: "ผลวิเคราะห์ SSSA เสร็จสิ้น",
            message: `ζ_min = ${(sssa.zeta_min * 100).toFixed(2)}% · ${sssa.passed ? "ผ่านเกณฑ์" : "ต่ำกว่าเกณฑ์"}`,
          });
          for (const fn of subscribersRef.current) fn(msg);
          return;
        }

        if (mtype === "job_completed") {
          const job = msg.job as BackgroundJob;
          if (job) {
            upsertJob(job);
            if (msg.report) {
              ratioReportsRef.current[job.job_id] = msg.report as RatioReport;
              bumpTelemetry();
            }
            if (Array.isArray(msg.runs)) {
              setCatalog((prev) => (prev ? { ...prev, runs: msg.runs as RunSummary[] } : prev));
            }
            const routeByKind: Record<string, { title: string; path: string }> = {
              ratio_sweep: { title: "วิเคราะห์ GFM:GFL Ratio เสร็จสิ้น", path: "/ratio-analysis" },
              sssa_sweep: { title: "วิเคราะห์ Root-Locus SSSA เสร็จสิ้น", path: "/sssa" },
              optimizer: { title: "การจูนพารามิเตอร์ Real-DAE เสร็จสิ้น", path: "/optimizer" },
              contingency: { title: "สแกน N-1 & CCT เสร็จสิ้น", path: "/contingency" },
            };
            const meta = routeByKind[job.kind] ?? { title: "การจำลอง Time-Domain เสร็จสิ้น", path: "/simulation" };
            pushToast({
              kind: "success",
              title: meta.title,
              message: `${job.title} · ใช้เวลา ${job.elapsed_s.toFixed(1)} s`,
              href: `${meta.path}?job=${encodeURIComponent(job.job_id)}`,
              actionLabel: "เปิดดูผลทันที",
            });
          }
          for (const fn of subscribersRef.current) fn(msg);
          return;
        }

        if (mtype === "job_failed") {
          const job = msg.job as BackgroundJob;
          if (job) {
            upsertJob(job);
            pushToast({
              kind: "error",
              title: `การรันล้มเหลว: ${job.title}`,
              message: job.error || "เกิดข้อผิดพลาดระหว่างคำนวณ",
            });
          }
          for (const fn of subscribersRef.current) fn(msg);
          return;
        }

        if (mtype === "job_cancelled") {
          const job = msg.job as BackgroundJob;
          if (job) {
            upsertJob(job);
            pushToast({
              kind: "warning",
              title: "ยกเลิกงานแล้ว",
              message: job.title,
            });
          }
          for (const fn of subscribersRef.current) fn(msg);
          return;
        }

        // Legacy per-request progress streaming
        if (mtype === "pf_progress" || mtype === "job_progress" || mtype === "ratio_progress") {
          for (const fn of subscribersRef.current) fn(msg);
          return;
        }

        if (req_id && pendingRef.current.has(req_id)) {
          const entry = pendingRef.current.get(req_id)!;
          clearTimeout(entry.timer);
          pendingRef.current.delete(req_id);
          if (mtype === "error") {
            entry.reject(new Error(String(msg.message || "Backend error")));
          } else {
            entry.resolve(msg);
          }
          return;
        }

        for (const fn of subscribersRef.current) {
          fn(msg);
        }
      }
    };

    ws.onclose = () => {
      wsRef.current = null;
      setConnected(false);
      setConnecting(false);
      setLatencyMs(null);
      rejectAllPending("WebSocket disconnected.");
      const delay = Math.min(8000, 600 * Math.pow(1.6, retryRef.current));
      retryRef.current += 1;
      retryTimerRef.current = setTimeout(() => connect(), delay);
    };

    ws.onerror = () => {
      setErrorMsg("ไม่สามารถเชื่อมต่อ Python WebSocket ที่ ws://127.0.0.1:8765/ws");
    };
  }, [rawSendRequest, rejectAllPending, upsertJob, bumpTelemetry, pushToast]);

  useEffect(() => {
    connect();
    pingTimerRef.current = setInterval(() => {
      if (wsRef.current?.readyState === WebSocket.OPEN) {
        const t0 = performance.now();
        rawSendRequest("ping", { ts: Date.now() }, 4000)
          .then(() => setLatencyMs(Math.max(1, Math.round(performance.now() - t0))))
          .catch(() => {});
      }
    }, 15000);
    return () => {
      if (pingTimerRef.current) clearInterval(pingTimerRef.current);
      if (retryTimerRef.current) clearTimeout(retryTimerRef.current);
      if (telemetryThrottleRef.current) clearTimeout(telemetryThrottleRef.current);
      if (wsRef.current) wsRef.current.close();
    };
  }, [connect, rawSendRequest]);

  const refreshCatalog = useCallback(async () => {
    const res = await rawSendRequest<CatalogPayload & { type: string }>("get_catalog");
    const next: CatalogPayload = {
      solvers: res.solvers,
      methods: res.methods,
      cases: res.cases,
      studies: res.studies,
      runs: res.runs,
    };
    setCatalog(next);
    return next;
  }, [rawSendRequest]);

  const request = useCallback(
    <T = Record<string, unknown>>(type: string, payload: Record<string, unknown> = {}) => {
      return rawSendRequest<T>(type, payload);
    },
    [rawSendRequest]
  );

  const queryTrajectory = useCallback(
    (opts: {
      run_id: string;
      columns: string[];
      slot?: string;
      t_min?: number | null;
      t_max?: number | null;
      max_points?: number;
    }) => {
      return rawSendRequest<TrajectoryBinaryResult>("query_trajectory", {
        run_id: opts.run_id,
        columns: opts.columns,
        slot: opts.slot ?? "primary",
        t_min: opts.t_min ?? null,
        t_max: opts.t_max ?? null,
        max_points: opts.max_points ?? 1200,
      });
    },
    [rawSendRequest]
  );

  const subscribe = useCallback((fn: PushHandler) => {
    subscribersRef.current.add(fn);
    return () => {
      subscribersRef.current.delete(fn);
    };
  }, []);

  const getJobTracks = useCallback((jobId: string) => tracksRef.current[jobId], []);
  const getRatioLiveReport = useCallback((jobId: string) => ratioReportsRef.current[jobId] as RatioReport | undefined, []);
  const getJobLiveReport = useCallback(<T = unknown>(jobId: string) => ratioReportsRef.current[jobId] as T | undefined, []);

  const fetchJobDetail = useCallback(
    async (jobId: string) => {
      const res = await rawSendRequest<{ job: BackgroundJob; tracks?: JobTracksPair; report?: unknown }>(
        "get_job_detail",
        { job_id: jobId }
      );
      if (res.job) upsertJob(res.job);
      if (res.tracks) {
        tracksRef.current[jobId] = res.tracks;
        setTelemetryVersion((v) => v + 1);
      }
      if (res.report) {
        ratioReportsRef.current[jobId] = res.report;
        setTelemetryVersion((v) => v + 1);
      }
      return res;
    },
    [rawSendRequest, upsertJob]
  );

  const controlJob = useCallback(
    async (jobId: string, command: string, payload?: unknown) => {
      await rawSendRequest("control_job", { job_id: jobId, command, payload });
    },
    [rawSendRequest]
  );

  return (
    <WsContext.Provider
      value={{
        connected,
        connecting,
        latencyMs,
        errorMsg,
        catalog,
        cpuCount,
        activeCaseId,
        setActiveCaseId,
        refreshCatalog,
        reconnect: connect,
        request,
        queryTrajectory,
        subscribe,
        jobs,
        activeSimJobId,
        setActiveSimJobId,
        activeRatioJobId,
        setActiveRatioJobId,
        activeSssaJobId,
        setActiveSssaJobId,
        activeOptimizerJobId,
        setActiveOptimizerJobId,
        activeContingencyJobId,
        setActiveContingencyJobId,
        pendingSimOverride,
        setPendingSimOverride,
        telemetryVersion,
        getJobTracks,
        getRatioLiveReport,
        getJobLiveReport,
        fetchJobDetail,
        controlJob,
        toasts,
        pushToast,
        dismissToast,
      }}
    >
      {children}
    </WsContext.Provider>
  );
}

export function useHybridWs(): WsContextValue {
  const ctx = useContext(WsContext);
  if (!ctx) throw new Error("useHybridWs must be used inside HybridWsProvider.");
  return ctx;
}
