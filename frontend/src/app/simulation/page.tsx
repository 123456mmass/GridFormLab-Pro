"use client";

import React, { useEffect, useMemo, useRef, useState } from "react";
import {
  ChevronDown,
  ChevronUp,
  Cpu,
  FileCode2,
  History,
  Pause,
  Play,
  Radio,
  ShieldAlert,
  SkipForward,
  Sliders,
  Sparkles,
  XCircle,
  Zap,
} from "lucide-react";
import { EventBuilder } from "@/components/events/EventBuilder";
import { PaperPQVfGrid } from "@/components/plots/PaperPQVfGrid";
import { PaperSeverityChart } from "@/components/plots/PaperSeverityChart";
import { PaperTimeSeriesStack, type StackEventLine } from "@/components/plots/PaperTimeSeriesStack";
import { PaperTopologyView } from "@/components/topology/PaperTopologyView";
import { LatexExportModal } from "@/components/ui/LatexExportModal";
import { SimulationProgressPanel } from "@/components/ui/SimulationProgressPanel";
import { caseDisplayName, controlMethodLabel, tsIntegratorLabel } from "@/lib/display-names";
import { HtmlMathText } from "@/lib/paper-math";
import { PAPER_COLORS, PAPER_DASH } from "@/lib/paper-theme";
import type {
  BackgroundJob,
  BinarySeriesItem,
  LiveSnapshot,
  ModeInterval,
  PendingSimOverride,
  RunMetadata,
  ScheduledEventItem,
  TopologyGraph,
  TrajectoryBinaryResult,
} from "@/lib/types";
import { useHybridWs } from "@/lib/ws-client";

type ResultViewTab = "overview" | "pqvf" | "freq" | "severity" | "sld_events";

export default function SimulationWorkbenchPage() {
  const {
    connected,
    catalog,
    cpuCount,
    activeCaseId,
    request,
    queryTrajectory,
    jobs,
    activeSimJobId,
    setActiveSimJobId,
    pendingSimOverride,
    setPendingSimOverride,
    telemetryVersion,
    getJobTracks,
    fetchJobDetail,
    controlJob,
  } = useHybridWs();

  // ================= SETUP PANEL STATE =================
  const matchingStudies = useMemo(
    () => (catalog?.studies ?? []).filter((s) => !s.is_ratio_study),
    [catalog]
  );
  const [setupOpen, setSetupOpen] = useState(true);
  const [simCaseId, setSimCaseId] = useState(activeCaseId);
  const [simTopology, setSimTopology] = useState<TopologyGraph | null>(null);
  const [simTemplate, setSimTemplate] = useState("");
  const [integrator, setIntegrator] = useState("trapezoidal");
  const [controlMethod, setControlMethod] = useState("adaptive_restoration");
  const [dtStr, setDtStr] = useState("0.0005");
  const [tEndStr, setTEndStr] = useState("250.0");
  const [compareFixed, setCompareFixed] = useState(true);
  const [fastMode, setFastMode] = useState(true);
  const [saveSevTrace, setSaveSevTrace] = useState(true);
  const [simEvents, setSimEvents] = useState<ScheduledEventItem[]>([
    { t_s: 20.0, kind: "sg_trip", device_index: 0, device_id: "SG_1" },
  ]);
  const [launching, setLaunching] = useState(false);
  const [launchErr, setLaunchErr] = useState<string | null>(null);
  const [activeOverride, setActiveOverride] = useState<PendingSimOverride | null>(null);
  const [latexOpen, setLatexOpen] = useState(false);
  const lastAutoLoadedKeyRef = useRef<string>("");

  // ================= RESULT VIEWER STATE =================
  const [sourceMode, setSourceMode] = useState<"job" | "saved">("job");
  const [viewTab, setViewTab] = useState<ResultViewTab>("overview");
  const [showCompare, setShowCompare] = useState(true);
  const [selectedDevice, setSelectedDevice] = useState<string>("");
  const [zoomRange, setZoomRange] = useState<[number, number] | null>(null);

  // Quick interactive inject controls for running simulation
  const [quickSgIdx, setQuickSgIdx] = useState(0);
  const [quickBranchIdx, setQuickBranchIdx] = useState(1);
  const [quickFaultBus, setQuickFaultBus] = useState(1);
  const [quickLoadMult, setQuickLoadMult] = useState("1.20");

  // High-res saved run inspection (used both when browsing saved runs AND auto-loaded once a job finishes)
  const trajRuns = useMemo(() => (catalog?.runs ?? []).filter((r) => r.has_traj), [catalog]);
  const [savedPrimaryId, setSavedPrimaryId] = useState<string>("");
  const [savedBaselineId, setSavedBaselineId] = useState<string>("");
  const [primaryMeta, setPrimaryMeta] = useState<RunMetadata | null>(null);
  const [baselineMeta, setBaselineMeta] = useState<RunMetadata | null>(null);
  const [primaryBin, setPrimaryBin] = useState<Record<string, BinarySeriesItem>>({});
  const [baselineBin, setBaselineBin] = useState<Record<string, BinarySeriesItem>>({});
  const [viewTopo, setViewTopo] = useState<TopologyGraph | null>(null);

  // Sync URL ?job=... on mount (no useSearchParams so Next 16 static prerender succeeds cleanly)
  useEffect(() => {
    if (typeof window === "undefined") return;
    const sp = new URLSearchParams(window.location.search);
    const jid = sp.get("job");
    if (jid) {
      setActiveSimJobId(jid);
      setSourceMode("job");
      setSetupOpen(false);
    }
  }, [setActiveSimJobId]);

  useEffect(() => {
    setSimCaseId(activeCaseId);
  }, [activeCaseId]);

  // Apply 1-click parameter/event transfer from /optimizer or /contingency
  useEffect(() => {
    if (!pendingSimOverride) return;
    const ov = pendingSimOverride;
    setActiveOverride(ov);
    lastAutoLoadedKeyRef.current = `${ov.case_id}::override`;
    setSimCaseId(ov.case_id);
    setSimTemplate("");
    setControlMethod("adaptive_restoration");
    if (ov.dt_s) setDtStr(String(ov.dt_s));
    if (ov.t_end_s) setTEndStr(String(ov.t_end_s));
    if (ov.events && ov.events.length > 0) setSimEvents(ov.events);
    setCompareFixed(true);
    setSetupOpen(true);
    setPendingSimOverride(null);
  }, [pendingSimOverride, setPendingSimOverride]);

  // Load topology & auto-sync exact default study parameters (dt, t_end, events) whenever simCaseId changes
  useEffect(() => {
    if (!connected || !simCaseId) return;
    let alive = true;
    request<{ topology: TopologyGraph }>("get_topology", { case_id: simCaseId })
      .then((res) => {
        if (!alive) return;
        setSimTopology(res.topology);
        setQuickFaultBus(res.topology.buses[0]?.id ?? 1);

        const match =
          matchingStudies.find((s) => s.case_id === simCaseId && s.method_name === "adaptive_restoration") ??
          matchingStudies.find((s) => s.case_id === simCaseId) ??
          matchingStudies.find((s) => simCaseId.startsWith(s.case_id) && s.method_name === "adaptive_restoration");

        const loadKey = `${simCaseId}::${match?.filename ?? "none"}`;
        if (lastAutoLoadedKeyRef.current !== loadKey) {
          if (match) {
            lastAutoLoadedKeyRef.current = loadKey;
            setSimTemplate(match.filename);
            setIntegrator(match.integrator || "trapezoidal");
            setControlMethod(match.method_name || "adaptive_restoration");
            setDtStr(String(match.dt_s || 0.0005));
            setTEndStr(String(match.t_end_s || 250.0));
            if (Array.isArray(match.config?.events)) {
              setSimEvents(match.config.events as ScheduledEventItem[]);
              return;
            }
          } else if (catalog !== null) {
            lastAutoLoadedKeyRef.current = loadKey;
            setSimTemplate("");
            const sg0 = res.topology.sgs[0];
            setDtStr(res.topology.buses.length >= 14 ? "0.0005" : "0.001");
            setTEndStr("30.0");
            setSimEvents(sg0 ? [{ t_s: 2.0, kind: "sg_trip", device_index: sg0.index, device_id: sg0.id }] : []);
          }
        }
      })
      .catch(() => {
        if (alive) setSimTopology(null);
      });
    return () => {
      alive = false;
    };
  }, [connected, simCaseId, catalog, matchingStudies, request]);

  const simJobs = useMemo(
    () => jobs.filter((j) => j.kind === "simulation" || j.kind === "simulation_pair"),
    [jobs]
  );

  const activeJob: BackgroundJob | null = useMemo(() => {
    if (activeSimJobId) {
      return simJobs.find((j) => j.job_id === activeSimJobId) ?? null;
    }
    return simJobs[0] ?? null;
  }, [simJobs, activeSimJobId]);

  // Hydrate full live tracks when switching back to /simulation or picking a job
  useEffect(() => {
    if (!connected || !activeJob) return;
    fetchJobDetail(activeJob.job_id).catch(() => {});
  }, [connected, activeJob?.job_id, fetchJobDetail]); // eslint-disable-line react-hooks/exhaustive-deps

  // Load topology for the active view (either activeJob's case or simCaseId)
  const displayCaseId = sourceMode === "job" && activeJob ? activeJob.case_id : simCaseId;
  useEffect(() => {
    if (!connected || !displayCaseId) return;
    let alive = true;
    request<{ topology: TopologyGraph }>("get_topology", { case_id: displayCaseId })
      .then((res) => {
        if (alive) setViewTopo(res.topology);
      })
      .catch(() => {});
    return () => {
      alive = false;
    };
  }, [connected, displayCaseId, request]);

  // When an active job completes, automatically populate savedPrimaryId & savedBaselineId for high-res zoom & events table
  useEffect(() => {
    if (sourceMode === "job" && activeJob && activeJob.status === "completed") {
      const pRun = activeJob.result?.primary_run_id;
      const bRun = activeJob.result?.baseline_run_id;
      if (pRun) setSavedPrimaryId(pRun);
      setSavedBaselineId(bRun || "");
    }
  }, [sourceMode, activeJob?.status, activeJob?.result?.primary_run_id, activeJob?.result?.baseline_run_id]); // eslint-disable-line react-hooks/exhaustive-deps

  // Should we render live streaming tracks (job running/paused or before binary finishes loading) or high-res saved runs?
  const isJobLive = Boolean(
    sourceMode === "job" && activeJob && (activeJob.status === "running" || activeJob.status === "paused")
  );
  const useBinarySaved = Boolean(
    (sourceMode === "saved" && savedPrimaryId) ||
      (sourceMode === "job" && activeJob?.status === "completed" && savedPrimaryId && primaryMeta?.run_id === savedPrimaryId)
  );

  // Load metadata for completed job or saved run
  useEffect(() => {
    if (!connected) return;
    const wantPri =
      sourceMode === "saved"
        ? savedPrimaryId
        : activeJob?.status === "completed"
          ? activeJob.result?.primary_run_id || ""
          : "";
    const wantBase =
      sourceMode === "saved"
        ? savedBaselineId
        : activeJob?.status === "completed"
          ? activeJob.result?.baseline_run_id || ""
          : "";

    if (!wantPri) {
      setPrimaryMeta(null);
      setBaselineMeta(null);
      return;
    }

    let alive = true;
    const loads: Promise<void>[] = [
      request<{ metadata: RunMetadata }>("load_run", { run_id: wantPri }).then((res) => {
        if (!alive) return;
        setPrimaryMeta(res.metadata);
        setSelectedDevice((cur) => {
          if (cur && (res.metadata.ibr_ids.includes(cur) || res.metadata.sg_ids.includes(cur))) return cur;
          return res.metadata.ibr_ids[0] ?? res.metadata.sg_ids[0] ?? "";
        });
      }),
    ];
    if (wantBase) {
      loads.push(
        request<{ metadata: RunMetadata }>("load_run", { run_id: wantBase }).then((res) => {
          if (alive) setBaselineMeta(res.metadata);
        })
      );
    } else {
      setBaselineMeta(null);
      setBaselineBin({});
    }
    Promise.all(loads).catch(() => {});
    return () => {
      alive = false;
    };
  }, [connected, sourceMode, savedPrimaryId, savedBaselineId, activeJob?.status, activeJob?.result?.primary_run_id, activeJob?.result?.baseline_run_id, request]);

  // Fetch binary columns for high-res completed/saved mode
  useEffect(() => {
    if (!connected || !primaryMeta || isJobLive) return;
    let alive = true;
    const dev = selectedDevice || primaryMeta.ibr_ids[0] || primaryMeta.sg_ids[0] || "";
    const cols = new Set<string>(["f_sys_hz", "v_min_pu"]);
    if (dev) {
      cols.add(`P_${dev}_pu`);
      cols.add(`Q_${dev}_pu`);
      if (primaryMeta.ibr_ids.includes(dev)) {
        cols.add(`V_${dev}_pu`);
        cols.add(`f_${dev}_hz`);
      } else {
        cols.add(`f_${dev}_hz`);
      }
    }
    for (const id of primaryMeta.ibr_ids) cols.add(`S_${id}`);

    const reqCols = Array.from(cols).filter((c) => primaryMeta.available_columns.includes(c));
    const tMin = zoomRange ? zoomRange[0] : primaryMeta.t_min;
    const tMax = zoomRange ? zoomRange[1] : primaryMeta.t_max;

    const tasks: Promise<void>[] = [
      queryTrajectory({
        run_id: primaryMeta.run_id,
        columns: reqCols,
        slot: "primary",
        t_min: tMin,
        t_max: tMax,
        max_points: 1200,
      }).then((res: TrajectoryBinaryResult) => {
        if (alive) setPrimaryBin(res.series);
      }),
    ];

    if (baselineMeta && showCompare) {
      const baseCols = reqCols.filter((c) => baselineMeta.available_columns.includes(c));
      tasks.push(
        queryTrajectory({
          run_id: baselineMeta.run_id,
          columns: baseCols,
          slot: "baseline",
          t_min: tMin,
          t_max: tMax,
          max_points: 1200,
        }).then((res: TrajectoryBinaryResult) => {
          if (alive) setBaselineBin(res.series);
        })
      );
    }

    Promise.all(tasks).catch(() => {});
    return () => {
      alive = false;
    };
  }, [connected, primaryMeta, baselineMeta, selectedDevice, zoomRange, showCompare, isJobLive, queryTrajectory]);

  // Read live streaming tracks reactively on telemetryVersion
  const liveTracks = useMemo(() => {
    void telemetryVersion;
    if (!activeJob) return undefined;
    return getJobTracks(activeJob.job_id);
  }, [activeJob, getJobTracks, telemetryVersion]);

  const priLive = liveTracks?.primary;
  const baseLive = liveTracks?.baseline;

  // Device roster for selector
  const ibrIds = useMemo(() => {
    if (useBinarySaved && primaryMeta) return primaryMeta.ibr_ids;
    if (priLive && priLive.ibr_ids.length > 0) return priLive.ibr_ids;
    return viewTopo?.ibrs.map((r) => r.id) ?? [];
  }, [useBinarySaved, primaryMeta, priLive, viewTopo]);

  const sgIds = useMemo(() => {
    if (useBinarySaved && primaryMeta) return primaryMeta.sg_ids;
    if (priLive && priLive.sg_ids.length > 0) return priLive.sg_ids;
    return viewTopo?.sgs.map((s) => s.id) ?? [];
  }, [useBinarySaved, primaryMeta, priLive, viewTopo]);

  const devId = useMemo(() => {
    if (selectedDevice && (ibrIds.includes(selectedDevice) || sgIds.includes(selectedDevice))) {
      return selectedDevice;
    }
    return ibrIds[0] ?? sgIds[0] ?? "";
  }, [selectedDevice, ibrIds, sgIds]);

  const isSelectedIbr = ibrIds.includes(devId);
  const hasBaselineAvailable = Boolean(
    useBinarySaved ? baselineMeta : baseLive && baseLive.t.length > 0
  );
  const compareActive = showCompare && hasBaselineAvailable;

  // Unified series accessor (transparently reads either live streaming buffer OR high-res binary result!)
  const series = useMemo(() => {
    void telemetryVersion;
    const mk = (t?: ArrayLike<number>, y?: ArrayLike<number>) => (t && y && t.length > 0 ? { t, y } : null);

    if (useBinarySaved && primaryMeta) {
      const pP = primaryBin[`P_${devId}_pu`];
      const pQ = primaryBin[`Q_${devId}_pu`];
      const pV = primaryBin[isSelectedIbr ? `V_${devId}_pu` : "v_min_pu"];
      const pF = primaryBin[`f_${devId}_hz`];
      const bP = compareActive ? baselineBin[`P_${devId}_pu`] : undefined;
      const bQ = compareActive ? baselineBin[`Q_${devId}_pu`] : undefined;
      const bV = compareActive ? baselineBin[isSelectedIbr ? `V_${devId}_pu` : "v_min_pu"] : undefined;
      const bF = compareActive ? baselineBin[`f_${devId}_hz`] : undefined;

      const sevList = primaryMeta.ibr_ids
        .filter((id) => primaryBin[`S_${id}`])
        .map((id) => ({ ibrId: id, t: primaryBin[`S_${id}`].t, s: primaryBin[`S_${id}`].y }));

      return {
        xMin: zoomRange ? zoomRange[0] : primaryMeta.t_min,
        xMax: zoomRange ? zoomRange[1] : primaryMeta.t_max,
        pP: pP ? { t: pP.t, y: pP.y } : null,
        pQ: pQ ? { t: pQ.t, y: pQ.y } : null,
        pV: pV ? { t: pV.t, y: pV.y } : null,
        pF: pF ? { t: pF.t, y: pF.y } : null,
        pFsys: primaryBin.f_sys_hz ? { t: primaryBin.f_sys_hz.t, y: primaryBin.f_sys_hz.y } : null,
        pVmin: primaryBin.v_min_pu ? { t: primaryBin.v_min_pu.t, y: primaryBin.v_min_pu.y } : null,
        bP: bP ? { t: bP.t, y: bP.y } : null,
        bQ: bQ ? { t: bQ.t, y: bQ.y } : null,
        bV: bV ? { t: bV.t, y: bV.y } : null,
        bF: bF ? { t: bF.t, y: bF.y } : null,
        bFsys: compareActive && baselineBin.f_sys_hz ? { t: baselineBin.f_sys_hz.t, y: baselineBin.f_sys_hz.y } : null,
        bVmin: compareActive && baselineBin.v_min_pu ? { t: baselineBin.v_min_pu.t, y: baselineBin.v_min_pu.y } : null,
        modeIntervals: primaryMeta.mode_intervals,
        sevList,
        sevSource: primaryMeta.severity_source ?? ("reconstructed" as const),
        haltedAtT:
          (compareActive ? baselineMeta?.solver_failure?.last_accepted_t_s : undefined) ??
          primaryMeta.solver_failure?.last_accepted_t_s ??
          null,
      };
    }

    // Live streaming tracks
    const pt = priLive?.t ?? [];
    const bt = compareActive ? baseLive?.t ?? [] : [];
    const maxLiveT = Math.max(
      1.0,
      pt.length > 0 ? pt[pt.length - 1] : 0,
      bt.length > 0 ? bt[bt.length - 1] : 0
    );
    const sevList = (priLive?.ibr_ids ?? [])
      .filter((id) => (priLive?.ibr_sev[id]?.length ?? 0) > 0)
      .map((id) => ({ ibrId: id, t: pt, s: priLive!.ibr_sev[id] }));

    return {
      xMin: zoomRange ? zoomRange[0] : 0,
      xMax: zoomRange ? zoomRange[1] : Math.max(maxLiveT * 1.03, activeJob?.t_end_s ? Math.min(activeJob.t_end_s, maxLiveT * 1.05 + 0.2) : maxLiveT),
      pP: mk(pt, isSelectedIbr ? priLive?.ibr_p[devId] : priLive?.sg_p[devId]),
      pQ: mk(pt, isSelectedIbr ? priLive?.ibr_q[devId] : priLive?.sg_q[devId]),
      pV: mk(pt, isSelectedIbr ? priLive?.ibr_v[devId] : priLive?.v_min_pu),
      pF: mk(pt, isSelectedIbr ? priLive?.ibr_f[devId] : priLive?.sg_f[devId]),
      pFsys: mk(pt, priLive?.f_sys_hz),
      pVmin: mk(pt, priLive?.v_min_pu),
      bP: compareActive ? mk(bt, isSelectedIbr ? baseLive?.ibr_p[devId] : baseLive?.sg_p[devId]) : null,
      bQ: compareActive ? mk(bt, isSelectedIbr ? baseLive?.ibr_q[devId] : baseLive?.sg_q[devId]) : null,
      bV: compareActive ? mk(bt, isSelectedIbr ? baseLive?.ibr_v[devId] : baseLive?.v_min_pu) : null,
      bF: compareActive ? mk(bt, isSelectedIbr ? baseLive?.ibr_f[devId] : baseLive?.sg_f[devId]) : null,
      bFsys: compareActive ? mk(bt, baseLive?.f_sys_hz) : null,
      bVmin: compareActive ? mk(bt, baseLive?.v_min_pu) : null,
      modeIntervals: (priLive?.mode_intervals ?? []) as ModeInterval[],
      sevList,
      sevSource: "exact" as const,
      haltedAtT: (compareActive ? baseLive?.halted_at_t : null) ?? priLive?.halted_at_t ?? null,
    };
  }, [
    telemetryVersion,
    useBinarySaved,
    primaryMeta,
    baselineMeta,
    primaryBin,
    baselineBin,
    priLive,
    baseLive,
    devId,
    isSelectedIbr,
    compareActive,
    zoomRange,
    activeJob?.t_end_s,
  ]);

  const devIntervals = useMemo(
    () => series.modeIntervals.filter((iv) => iv.ibr_id === devId),
    [series.modeIntervals, devId]
  );

  const eventLines: StackEventLine[] = useMemo(() => {
    const out: StackEventLine[] = [];
    const seen = new Set<number>();
    const srcEvents =
      useBinarySaved && primaryMeta?.study_config?.events
        ? (primaryMeta.study_config.events as Array<Record<string, unknown>>)
        : (simEvents as unknown as Array<Record<string, unknown>>);
    for (const ev of srcEvents) {
      const ts = Number(ev.t_s);
      if (Number.isFinite(ts) && !seen.has(ts) && ts >= series.xMin && ts <= series.xMax) {
        seen.add(ts);
        const isTrip = String(ev.kind || "").includes("trip") || String(ev.kind || "").includes("fault");
        out.push({
          t: ts,
          color: isTrip ? PAPER_COLORS.tripRed : PAPER_COLORS.refGray,
          dash: isTrip ? PAPER_DASH.limitDash : PAPER_DASH.guideDot,
        });
      }
    }
    return out;
  }, [useBinarySaved, primaryMeta, simEvents, series.xMin, series.xMax]);

  const handleLoadTemplate = (filename: string) => {
    setSimTemplate(filename);
    const s = matchingStudies.find((x) => x.filename === filename);
    if (!s) return;
    lastAutoLoadedKeyRef.current = `${s.case_id}::${s.filename}`;
    setSimCaseId(s.case_id);
    setIntegrator(s.integrator || "trapezoidal");
    setControlMethod(s.method_name || "adaptive_restoration");
    setDtStr(String(s.dt_s || 0.0005));
    setTEndStr(String(s.t_end_s || 250.0));
    if (Array.isArray(s.config?.events)) {
      setSimEvents(s.config.events as ScheduledEventItem[]);
    }
  };

  const handleStartSimulation = async (startPaused = false) => {
    if (!connected) return;
    setLaunching(true);
    setLaunchErr(null);
    setZoomRange(null);
    try {
      const baseTmpl =
        matchingStudies.find((s) => s.filename === simTemplate && s.case_id === simCaseId) ??
        matchingStudies.find((s) => s.case_id === simCaseId && s.method_name === controlMethod) ??
        matchingStudies.find((s) => s.case_id === simCaseId && s.method_name === "adaptive_restoration") ??
        matchingStudies.find((s) => simCaseId.startsWith(s.case_id) && s.method_name === "adaptive_restoration") ??
        matchingStudies.find((s) => s.case_id === simCaseId);
      const cfg = baseTmpl
        ? (JSON.parse(JSON.stringify(baseTmpl.config)) as Record<string, unknown>)
        : { pf: { method: "newton_raphson", tol: 1e-12 }, solver: {}, method: {} };
      cfg.case_dir = `cases/${simCaseId}`;
      const sv = (cfg.solver as Record<string, unknown>) || {};
      sv.integrator = integrator;
      sv.dt_s = Number(dtStr) || 0.0005;
      sv.t_end_s = Math.max(0.1, Number(tEndStr) || 30.0);
      sv.severity_trace = saveSevTrace;
      sv.stop_on_failure = true;
      cfg.solver = sv;
      const meth = (cfg.method as Record<string, unknown>) || {};
      if (activeOverride?.method) {
        Object.assign(meth, activeOverride.method);
      }
      meth.name = controlMethod;
      cfg.method = meth;
      cfg.events = simEvents;
      if (activeOverride?.params) {
        const convKeys = ["M", "Dv", "kQ", "K_pss", "k_qv"];
        const convOv: Record<string, number> = {};
        for (const ck of convKeys) {
          if (activeOverride.params[ck] !== undefined) convOv[ck] = activeOverride.params[ck];
        }
        if (Object.keys(convOv).length > 0) {
          cfg.pro_device_overrides = convOv;
        }
      }

      const res = await request<{ job: BackgroundJob }>("start_simulation_job", {
        study_config: cfg,
        compare_fixed: compareFixed && controlMethod !== "fixed",
        fast_mode: fastMode,
        start_paused: startPaused,
      });
      setActiveSimJobId(res.job.job_id);
      setSourceMode("job");
      setShowCompare(res.job.compare_fixed);
      setSetupOpen(false);
    } catch (e) {
      setLaunchErr(e instanceof Error ? e.message : String(e));
    } finally {
      setLaunching(false);
    }
  };

  const liveSnapshot: LiveSnapshot | null = priLive?.latest_snapshot ?? null;

  return (
    <div className="space-y-4">
      {/* ==================== 1. UNIFIED SIMULATION SETUP PANEL ==================== */}
      <div className="card-surface overflow-hidden">
        <div
          onClick={() => setSetupOpen((v) => !v)}
          className="px-4 py-3 border-b border-[#DCE6F4] bg-[#F8FAFF] flex flex-wrap items-center justify-between gap-3 cursor-pointer select-none"
        >
          <div className="flex items-center gap-2.5">
            <Sliders className="w-4 h-4 text-[#1D4ED8]" />
            <div>
              <div className="text-sm font-bold text-[#0F2557]">ตั้งค่าและเริ่มการจำลอง (Real-Time + Multi-Thread)</div>
              <div className="text-[11px] text-[#64748B]">
                รันต่อเบื้องหลังอัตโนมัติแม้เปลี่ยนหน้า · แจ้งเตือน Pop-Up เมื่อเสร็จ · ดู V, f, P, Q, Mode และ Φ<sub>i</sub> สดได้ทันที
              </div>
            </div>
          </div>
          <div className="flex items-center gap-2">
            <span className="px-2 py-0.5 rounded bg-[#EFF6FF] border border-[#BFDBFE] font-mono text-[11px] font-semibold text-[#1D4ED8] flex items-center gap-1">
              <Cpu className="w-3 h-3" /> {cpuCount} CPU Threads
            </span>
            <button
              type="button"
              onClick={(e) => {
                e.stopPropagation();
                setLatexOpen(true);
              }}
              className="h-7 px-2.5 rounded-md border border-[#BFDBFE] bg-white hover:bg-[#EFF6FF] text-xs font-semibold text-[#1D4ED8] flex items-center gap-1"
            >
              <FileCode2 className="w-3.5 h-3.5" /> LaTeX Table
            </button>
            <button
              type="button"
              className="h-7 px-2.5 rounded-md border border-[#CBD5E1] bg-white text-xs font-semibold text-[#0F2557] flex items-center gap-1"
            >
              {setupOpen ? <ChevronUp className="w-3.5 h-3.5" /> : <ChevronDown className="w-3.5 h-3.5" />}
              {setupOpen ? "ซ่อนตั้งค่า" : "เปิดตั้งค่าใหม่"}
            </button>
          </div>
        </div>

        {setupOpen && (
          <div className="p-4 space-y-4">
            {/* Active Transfer Banner from /optimizer or /contingency */}
            {activeOverride && (
              <div className="px-3.5 py-2.5 rounded-xl bg-[#ECFDF5] border border-[#86EFAC] flex flex-wrap items-center justify-between gap-2 text-xs">
                <div className="flex flex-wrap items-center gap-2">
                  <Sparkles className="w-4 h-4 text-[#16A34A] shrink-0" />
                  <span className="font-bold text-[#166534]">โหลดพารามิเตอร์จาก: {activeOverride.sourceLabel}</span>
                  {activeOverride.params && (
                    <span className="font-mono text-[11px] text-[#15803D]">
                      ({Object.entries(activeOverride.params)
                        .map(([k, v]) => `${k}=${v.toFixed(3)}`)
                        .join(", ")})
                    </span>
                  )}
                </div>
                <button
                  type="button"
                  onClick={() => setActiveOverride(null)}
                  className="text-[11px] font-semibold text-[#166534] hover:underline"
                >
                  ล้าง Override
                </button>
              </div>
            )}

            {/* Quick Paper Benchmark Preset Strip */}
            <div className="flex flex-wrap items-center justify-between gap-2 px-3 py-2 rounded-xl bg-[#EFF6FF] border border-[#BFDBFE] text-xs">
              <div className="flex flex-wrap items-center gap-2">
                <span className="font-bold text-[#0F2557]">เคสมาตรฐาน (Quick Presets):</span>
                {matchingStudies
                  .filter(
                    (s) =>
                      s.filename === "ne39_5sg5ibr_adaptive_250s.json" ||
                      s.filename === "ieee14_adaptive_250s.json" ||
                      s.filename === "ieee118_hybrid_15s.json"
                  )
                  .map((s) => {
                    const active = simTemplate === s.filename && simCaseId === s.case_id;
                    return (
                      <button
                        key={s.filename}
                        type="button"
                        onClick={() => {
                          setActiveOverride(null);
                          handleLoadTemplate(s.filename);
                          setCompareFixed(true);
                        }}
                        className={`h-7 px-3 rounded-lg border font-semibold transition-colors ${
                          active
                            ? "bg-[#1D4ED8] border-[#1D4ED8] text-white"
                            : "bg-white border-[#BFDBFE] text-[#1D4ED8] hover:bg-[#DBEAFE]"
                        }`}
                      >
                        {s.case_id === "ne39_5sg5ibr"
                          ? "NE 39-Bus (5 SG + 5 IBR) · 250s"
                          : s.case_id === "ieee118_hybrid"
                            ? "IEEE 118-Bus (15 SG + 15 IBR · PSS/LVRT)"
                            : "IEEE 14-Bus (1 SG + 4 IBR) · 250s"}
                      </button>
                    );
                  })}
              </div>
              <span className="font-mono text-[11px] text-[#1E40AF]">
                dt={dtStr}s · t_end={tEndStr}s · {simEvents.length} events
              </span>
            </div>

            <div className="grid grid-cols-1 sm:grid-cols-2 lg:grid-cols-6 gap-3 text-xs">
              <div className="lg:col-span-2">
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">โครงข่าย (Case)</label>
                <select
                  value={simCaseId}
                  onChange={(e) => setSimCaseId(e.target.value)}
                  className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-medium text-[#0F2557]"
                >
                  {(catalog?.cases ?? []).map((c) => (
                    <option key={c.case_id} value={c.case_id}>
                      {caseDisplayName(c.case_id, c.name)}
                    </option>
                  ))}
                </select>
              </div>
              <div className="lg:col-span-2">
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">TS Integrator</label>
                <select
                  value={integrator}
                  onChange={(e) => setIntegrator(e.target.value)}
                  className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-medium text-[#0F2557]"
                >
                  {(catalog?.solvers.ts_integrators ?? ["trapezoidal", "trbdf2", "backward_euler", "bdf2", "implicit_midpoint", "adaptive_trapezoidal"]).map((it) => (
                    <option key={it} value={it}>
                      {tsIntegratorLabel(it)}
                    </option>
                  ))}
                </select>
              </div>
              <div className="lg:col-span-2">
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">วิธีควบคุมหลัก (Primary Method)</label>
                <select
                  value={controlMethod}
                  onChange={(e) => setControlMethod(e.target.value)}
                  className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-medium text-[#0F2557]"
                >
                  {(catalog?.methods ?? ["adaptive_restoration", "fixed", "instant", "external"]).map((m) => (
                    <option key={m} value={m}>
                      {controlMethodLabel(m)}
                    </option>
                  ))}
                </select>
              </div>

              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Step Size dt (s)</label>
                <input
                  type="text"
                  value={dtStr}
                  onChange={(e) => setDtStr(e.target.value)}
                  className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-mono"
                />
              </div>
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">เวลาจำลอง t_end (s)</label>
                <input
                  type="text"
                  value={tEndStr}
                  onChange={(e) => setTEndStr(e.target.value)}
                  className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-mono"
                />
              </div>
              <div className="lg:col-span-4">
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">โหลดค่าเริ่มต้นจาก Study ที่มีอยู่ (ทางเลือก)</label>
                <select
                  value={simTemplate}
                  onChange={(e) => handleLoadTemplate(e.target.value)}
                  className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white text-xs text-[#475569]"
                >
                  <option value="">-- ตั้งค่าเอง --</option>
                  {matchingStudies.map((s) => (
                    <option key={s.filename} value={s.filename}>
                      {s.study_id} ({caseDisplayName(s.case_id)} · {s.t_end_s}s)
                    </option>
                  ))}
                </select>
              </div>
            </div>

            {/* Pair Compare + Multi-Thread Fast Mode Toggles */}
            <div className="flex flex-wrap items-center gap-4 p-3 rounded-xl bg-[#F8FAFF] border border-[#DCE6F4]">
              <label className="inline-flex items-center gap-2 text-xs font-bold text-[#0F2557] cursor-pointer">
                <input
                  type="checkbox"
                  checked={compareFixed && controlMethod !== "fixed"}
                  disabled={controlMethod === "fixed"}
                  onChange={(e) => setCompareFixed(e.target.checked)}
                  className="w-4 h-4 accent-[#1D4ED8]"
                />
                <span>จำลองพร้อมกันทั้ง Adaptive และ Fixed-GFL เพื่อเปรียบเทียบทันที</span>
              </label>

              <label className="inline-flex items-center gap-2 text-xs font-semibold text-[#1E40AF] cursor-pointer">
                <input
                  type="checkbox"
                  checked={fastMode}
                  onChange={(e) => setFastMode(e.target.checked)}
                  className="w-4 h-4 accent-[#1D4ED8]"
                />
                <span>เร่งความเร็วแบบแม่นยำ 100% ({cpuCount} Threads + Lossless Jacobian Coloring)</span>
              </label>

              <label className="inline-flex items-center gap-2 text-xs font-medium text-[#475569] cursor-pointer">
                <input
                  type="checkbox"
                  checked={saveSevTrace}
                  onChange={(e) => setSaveSevTrace(e.target.checked)}
                  className="w-4 h-4 accent-[#1D4ED8]"
                />
                <span>
                  บันทึก Exact Φ<sub>i</sub> Trace
                </span>
              </label>
            </div>

            <EventBuilder topology={simTopology} events={simEvents} onChange={setSimEvents} compact />

            <div className="flex flex-wrap items-center gap-2.5 pt-1">
              <button
                type="button"
                disabled={!connected || launching}
                onClick={() => handleStartSimulation(false)}
                className="h-9 px-5 rounded-lg bg-[#1D4ED8] hover:bg-[#1E40AF] disabled:opacity-50 text-white text-xs font-bold flex items-center gap-2"
              >
                <Play className="w-3.5 h-3.5" />
                {launching ? "กำลังเริ่มงาน..." : compareFixed && controlMethod !== "fixed" ? "เริ่มจำลองพร้อมกัน (Adaptive + Fixed-GFL)" : "เริ่มจำลอง (Real-Time)"}
              </button>
              <button
                type="button"
                disabled={!connected || launching}
                onClick={() => handleStartSimulation(true)}
                className="h-9 px-4 rounded-lg border border-[#BFDBFE] bg-[#EFF6FF] hover:bg-[#DBEAFE] disabled:opacity-50 text-[#1D4ED8] text-xs font-bold flex items-center gap-1.5"
              >
                <Radio className="w-3.5 h-3.5" />
                เริ่มแบบพักรอควบคุมทีละก้าว (Step-API)
              </button>
              {launchErr && <span className="text-xs text-[#B91C1C] font-medium">{launchErr}</span>}
            </div>
          </div>
        )}
      </div>

      {/* ==================== 2. CONNECTED LIVE PROGRESS + INTERACTIVE CONTROLS ==================== */}
      {sourceMode === "job" && activeJob && (activeJob.status === "running" || activeJob.status === "paused") && (
        <div className="space-y-2.5">
          <SimulationProgressPanel
            progress={{
              title: `${activeJob.title} (${activeJob.cpu_threads} Threads)`,
              stage: activeJob.stage,
              t_s: activeJob.t_s,
              t_end_s: activeJob.t_end_s,
              pct: activeJob.pct,
              elapsed_s: activeJob.elapsed_s,
              eta_s: activeJob.eta_s,
              f_sys_hz: activeJob.f_sys_hz ?? undefined,
              v_min_pu: activeJob.v_min_pu ?? undefined,
              n_gfm: activeJob.n_gfm ?? undefined,
              n_ibr: activeJob.n_ibr ?? undefined,
            }}
            onCancel={() => controlJob(activeJob.job_id, "cancel").catch(() => {})}
          />

          {/* Interactive Live Control + Quick Inject Event Strip (connected directly to running job!) */}
          <div className="card-surface p-3 flex flex-wrap items-center justify-between gap-3 text-xs bg-white border-[#BFDBFE]">
            <div className="flex flex-wrap items-center gap-2">
              {activeJob.status === "running" ? (
                <button
                  type="button"
                  onClick={() => controlJob(activeJob.job_id, "pause").catch(() => {})}
                  className="h-8 px-3 rounded-lg bg-[#F59E0B] hover:bg-[#D97706] text-white font-bold flex items-center gap-1"
                >
                  <Pause className="w-3.5 h-3.5" /> Pause
                </button>
              ) : (
                <button
                  type="button"
                  onClick={() => controlJob(activeJob.job_id, "resume").catch(() => {})}
                  className="h-8 px-3 rounded-lg bg-[#1D4ED8] hover:bg-[#1E40AF] text-white font-bold flex items-center gap-1"
                >
                  <Play className="w-3.5 h-3.5" /> Resume
                </button>
              )}
              <button
                type="button"
                onClick={() => controlJob(activeJob.job_id, "step", 25).catch(() => {})}
                className="h-8 px-2.5 rounded-lg border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] font-semibold text-[#0F2557] flex items-center gap-1"
              >
                <SkipForward className="w-3.5 h-3.5" /> Step +25
              </button>
              <button
                type="button"
                onClick={() => controlJob(activeJob.job_id, "evaluate_sssa").catch(() => {})}
                className="h-8 px-2.5 rounded-lg border border-[#BFDBFE] bg-[#EFF6FF] hover:bg-[#DBEAFE] font-bold text-[#1D4ED8] flex items-center gap-1"
              >
                <Zap className="w-3.5 h-3.5" /> SSSA Now
              </button>
            </div>

            {viewTopo && (
              <div className="flex flex-wrap items-center gap-2">
                <span className="font-semibold text-[#475569]">ฉีดเหตุการณ์สด:</span>
                {viewTopo.sgs.length > 0 && (
                  <div className="flex items-center gap-1">
                    <select
                      value={quickSgIdx}
                      onChange={(e) => setQuickSgIdx(Number(e.target.value))}
                      className="h-7 px-1.5 rounded border border-[#CBD5E1] font-mono text-[11px]"
                    >
                      {viewTopo.sgs.map((sg) => (
                        <option key={sg.id} value={sg.index}>
                          {sg.id}
                        </option>
                      ))}
                    </select>
                    <button
                      type="button"
                      onClick={() =>
                        controlJob(activeJob.job_id, "apply_event", { kind: "sg_trip", device_index: quickSgIdx }).catch(() => {})
                      }
                      className="h-7 px-2 rounded bg-[#DC2626] hover:bg-[#B91C1C] text-white font-semibold text-[11px]"
                    >
                      Trip SG
                    </button>
                  </div>
                )}

                {viewTopo.branches.length > 0 && (
                  <div className="flex items-center gap-1">
                    <select
                      value={quickBranchIdx}
                      onChange={(e) => setQuickBranchIdx(Number(e.target.value))}
                      className="h-7 px-1.5 rounded border border-[#CBD5E1] font-mono text-[11px]"
                    >
                      {viewTopo.branches.map((br) => (
                        <option key={br.index} value={br.index}>
                          Line {br.from}→{br.to}
                        </option>
                      ))}
                    </select>
                    <button
                      type="button"
                      onClick={() =>
                        controlJob(activeJob.job_id, "apply_event", { kind: "branch_open", branch_index: quickBranchIdx }).catch(() => {})
                      }
                      className="h-7 px-2 rounded border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-[#0F2557] font-semibold text-[11px]"
                    >
                      Trip Line
                    </button>
                  </div>
                )}

                <div className="flex items-center gap-1">
                  <select
                    value={quickFaultBus}
                    onChange={(e) => setQuickFaultBus(Number(e.target.value))}
                    className="h-7 px-1.5 rounded border border-[#CBD5E1] font-mono text-[11px]"
                  >
                    {viewTopo.buses.map((b) => (
                      <option key={b.id} value={b.id}>
                        Bus {b.id}
                      </option>
                    ))}
                  </select>
                  <button
                    type="button"
                    onClick={() =>
                      controlJob(activeJob.job_id, "apply_event", {
                        kind: "bus_fault",
                        bus_ext: quickFaultBus,
                        r_pu: 0.005,
                        x_pu: 0.02,
                      }).catch(() => {})
                    }
                    className="h-7 px-2 rounded bg-[#B91C1C] hover:bg-[#991B1B] text-white font-semibold text-[11px]"
                  >
                    3Φ Fault
                  </button>
                  <button
                    type="button"
                    onClick={() => controlJob(activeJob.job_id, "apply_event", { kind: "fault_clear" }).catch(() => {})}
                    className="h-7 px-2 rounded bg-[#16A34A] hover:bg-[#15803D] text-white font-semibold text-[11px]"
                  >
                    Clear
                  </button>
                  <input
                    type="number"
                    step="0.05"
                    value={quickLoadMult}
                    onChange={(e) => setQuickLoadMult(e.target.value)}
                    className="h-7 w-14 px-1.5 rounded border border-[#CBD5E1] font-mono text-[11px]"
                  />
                  <button
                    type="button"
                    onClick={() =>
                      controlJob(activeJob.job_id, "apply_event", {
                        kind: "load_scale",
                        bus_ext: quickFaultBus,
                        load_scale: Number(quickLoadMult) || 1.2,
                      }).catch(() => {})
                    }
                    className="h-7 px-2 rounded border border-[#BFDBFE] bg-[#EFF6FF] text-[#1D4ED8] font-semibold text-[11px]"
                  >
                    Load ×{quickLoadMult}
                  </button>
                </div>
              </div>
            )}
          </div>
        </div>
      )}

      {/* ==================== 3. CLEAN DATA SOURCE & GRAPH TOOLBAR (NO PAPER JARGON) ==================== */}
      <div className="card-surface p-3.5 space-y-3">
        <div className="flex flex-wrap items-center justify-between gap-3">
          {/* Job Pills / Saved Run Selector */}
          <div className="flex flex-wrap items-center gap-2">
            {simJobs.length > 0 && (
              <div className="flex flex-wrap items-center gap-1.5">
                {simJobs.slice(0, 4).map((j) => {
                  const sel = sourceMode === "job" && activeJob?.job_id === j.job_id;
                  return (
                    <button
                      key={j.job_id}
                      type="button"
                      onClick={() => {
                        setActiveSimJobId(j.job_id);
                        setSourceMode("job");
                        setShowCompare(j.compare_fixed);
                        setZoomRange(null);
                      }}
                      className={`h-8 px-3 rounded-lg border text-xs font-semibold flex items-center gap-1.5 transition-colors ${
                        sel
                          ? "bg-[#EFF6FF] border-[#1D4ED8] text-[#1D4ED8]"
                          : "bg-white border-[#DCE6F4] text-[#475569] hover:bg-[#F8FAFC]"
                      }`}
                    >
                      <span
                        className={`w-2 h-2 rounded-full ${
                          j.status === "running"
                            ? "bg-[#1D4ED8] animate-pulse"
                            : j.status === "paused"
                              ? "bg-[#F59E0B]"
                              : j.status === "completed"
                                ? "bg-[#16A34A]"
                                : "bg-[#DC2626]"
                        }`}
                      />
                      <span className="max-w-[200px] truncate">{j.title}</span>
                      {(j.status === "running" || j.status === "paused") && (
                        <span className="font-mono text-[10px]">{j.pct.toFixed(0)}%</span>
                      )}
                    </button>
                  );
                })}
              </div>
            )}

            <div className="flex items-center gap-1.5">
              <History className="w-3.5 h-3.5 text-[#64748B]" />
              <select
                value={sourceMode === "saved" ? savedPrimaryId : ""}
                onChange={(e) => {
                  if (!e.target.value) return;
                  setSavedPrimaryId(e.target.value);
                  setSavedBaselineId("");
                  setSourceMode("saved");
                  setZoomRange(null);
                }}
                className="h-8 px-2.5 rounded-lg border border-[#CBD5E1] bg-white text-xs text-[#0F2557]"
              >
                <option value="">เปิดผลจำลองที่บันทึกไว้ใน runs/ ...</option>
                {trajRuns.map((r) => (
                  <option key={r.run_id} value={r.run_id}>
                    {r.run_id} ({controlMethodLabel(r.method ?? "adaptive_restoration")})
                  </option>
                ))}
              </select>
              {sourceMode === "saved" && (
                <select
                  value={savedBaselineId}
                  onChange={(e) => {
                    setSavedBaselineId(e.target.value);
                    setShowCompare(Boolean(e.target.value));
                  }}
                  className="h-8 px-2 rounded-lg border border-[#CBD5E1] bg-white text-xs text-[#475569]"
                >
                  <option value="">-- เลือกคู่เทียบ (ไม่บังคับ) --</option>
                  {trajRuns.map((r) => (
                    <option key={r.run_id} value={r.run_id}>
                      เทียบกับ: {r.run_id}
                    </option>
                  ))}
                </select>
              )}
            </div>
          </div>

          {/* Device Picker + Compare Checkbox */}
          <div className="flex flex-wrap items-center gap-3">
            {hasBaselineAvailable && (
              <label className="h-8 px-3 rounded-lg border border-[#BFDBFE] bg-[#EFF6FF] inline-flex items-center gap-2 text-xs font-bold text-[#0F2557] cursor-pointer">
                <input
                  type="checkbox"
                  checked={showCompare}
                  onChange={(e) => setShowCompare(e.target.checked)}
                  className="w-4 h-4 accent-[#1D4ED8]"
                />
                <span>เทียบกับ Fixed-GFL</span>
              </label>
            )}

            {(ibrIds.length > 0 || sgIds.length > 0) && (
              <label className="flex items-center gap-1.5 text-xs">
                <span className="text-[#64748B] font-medium">อุปกรณ์:</span>
                <select
                  value={devId}
                  onChange={(e) => setSelectedDevice(e.target.value)}
                  className="h-8 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-mono text-xs font-bold text-[#1D4ED8]"
                >
                  {ibrIds.map((id) => (
                    <option key={id} value={id}>
                      {id} (IBR)
                    </option>
                  ))}
                  {sgIds.map((id) => (
                    <option key={id} value={id}>
                      {id} (SG)
                    </option>
                  ))}
                </select>
              </label>
            )}
          </div>
        </div>

        {/* Clean View Switcher Tabs */}
        <div className="flex flex-wrap items-center gap-1.5 pt-2 border-t border-[#E2E8F0]">
          {(
            [
              { id: "overview", label: "ภาพรวม (Mode + P, Q, V, f)" },
              { id: "pqvf", label: "แยก 2×2 (P, Q, V, f)" },
              { id: "freq", label: "ความถี่ & แรงดันระบบ (f_sys, V_min)" },
              { id: "severity", label: "ดัชนีความรุนแรง (Φ_i)" },
              { id: "sld_events", label: "ผังโครงข่ายสด & เหตุการณ์" },
            ] as const
          ).map((t) => (
            <button
              key={t.id}
              type="button"
              onClick={() => setViewTab(t.id)}
              className={`h-8 px-3.5 rounded-lg text-xs font-semibold border transition-colors ${
                viewTab === t.id
                  ? "bg-[#0F2557] border-[#0F2557] text-white"
                  : "bg-white border-[#CBD5E1] text-[#475569] hover:bg-[#EFF6FF]"
              }`}
            >
              <HtmlMathText text={t.label} />
            </button>
          ))}
        </div>
      </div>

      {/* LoS Notice (if Fixed-GFL or Primary halted early) */}
      {series.haltedAtT !== null && (
        <div className="p-3 rounded-xl bg-[#FFF7ED] border border-[#FED7AA] text-xs text-[#9A3412] flex items-center gap-2 font-mono">
          <ShieldAlert className="w-4 h-4 shrink-0" />
          <span>
            ตรวจพบการหยุดคำนวณจากการสูญเสียเสถียรภาพ (LoS) ที่ t = {series.haltedAtT.toFixed(4)} s — แสดงกราฟถึงจุดจริงโดยไม่มีการเติมค่า (no padding)
          </span>
        </div>
      )}

      {/* ==================== 4. LIVE / POST-RUN CHARTS & INTERACTIVE SLD ==================== */}
      {!series.pFsys && !isJobLive ? (
        <div className="card-surface p-12 text-center space-y-2">
          <div className="text-sm font-bold text-[#0F2557]">พร้อมเริ่มการจำลอง</div>
          <div className="text-xs text-[#64748B]">
            กดปุ่ม <strong className="text-[#1D4ED8]">เริ่มจำลองพร้อมกัน (Adaptive + Fixed-GFL)</strong> ด้านบนเพื่อดูกราฟ V, f, P, Q, Mode และ Φ<sub>i</sub> แบบเรียลไทม์ หรือเลือกดูผลเก่าจากรายการ runs/
          </div>
        </div>
      ) : (
        <>
          {viewTab === "overview" && (
            <PaperTimeSeriesStack
              title={`${devId || "System"} — ${isJobLive ? "Real-Time Telemetry" : "Simulation Results"}${compareActive ? " (Adaptive vs Fixed-GFL)" : ""}`}
              xMin={series.xMin}
              xMax={series.xMax}
              isZoomed={zoomRange !== null}
              onZoomXRange={(a, b) => setZoomRange([a, b])}
              onResetZoom={() => setZoomRange(null)}
              events={eventLines}
              exportName={`${displayCaseId}_${devId}_overview`}
              legendItems={[
                { label: controlMethodLabel(activeJob?.primary_method || primaryMeta?.mode_events?.method || "adaptive_restoration"), color: PAPER_COLORS.primaryBlue },
                ...(compareActive ? [{ label: "Fixed-GFL Comparison", color: PAPER_COLORS.baselineGray }] : []),
                { label: "GFM Mode (m_i = 1)", color: PAPER_COLORS.primaryBlue, swatch: "box" },
              ]}
              modeGantt={
                ibrIds.length > 0
                  ? {
                      tag: "(a) Operating Mode m_i(t)",
                      ibrIds,
                      intervals: series.modeIntervals,
                    }
                  : null
              }
              panels={[
                {
                  id: "p",
                  tag: `(b) Active Power (${devId})`,
                  yLabel: "P (pu)",
                  traces: [
                    ...(series.bP ? [{ id: "bp", label: "Fixed-GFL", t: series.bP.t, y: series.bP.y, color: PAPER_COLORS.baselineGray, lineWidth: 1.5 }] : []),
                    ...(series.pP ? [{ id: "pp", label: "Primary", t: series.pP.t, y: series.pP.y, color: PAPER_COLORS.primaryBlue, lineWidth: 1.9 }] : []),
                  ],
                  haltedAtT: series.haltedAtT,
                },
                {
                  id: "q",
                  tag: `(c) Reactive Power (${devId})`,
                  yLabel: "Q (pu)",
                  traces: [
                    ...(series.bQ ? [{ id: "bq", label: "Fixed-GFL", t: series.bQ.t, y: series.bQ.y, color: PAPER_COLORS.baselineGray, lineWidth: 1.5 }] : []),
                    ...(series.pQ ? [{ id: "pq", label: "Primary", t: series.pQ.t, y: series.pQ.y, color: PAPER_COLORS.primaryBlue, lineWidth: 1.9 }] : []),
                  ],
                  haltedAtT: series.haltedAtT,
                },
                {
                  id: "v",
                  tag: isSelectedIbr ? `(d) Voltage (${devId})` : "(d) Network V_min",
                  yLabel: "V (pu)",
                  traces: [
                    ...(series.bV ? [{ id: "bv", label: "Fixed-GFL", t: series.bV.t, y: series.bV.y, color: PAPER_COLORS.baselineGray, lineWidth: 1.5 }] : []),
                    ...(series.pV ? [{ id: "pv", label: "Primary", t: series.pV.t, y: series.pV.y, color: PAPER_COLORS.primaryBlue, lineWidth: 1.9 }] : []),
                  ],
                  haltedAtT: series.haltedAtT,
                },
                {
                  id: "f",
                  tag: `(e) Frequency (${devId})`,
                  yLabel: "f (Hz)",
                  traces: [
                    ...(series.bF ? [{ id: "bf", label: "Fixed-GFL", t: series.bF.t, y: series.bF.y, color: PAPER_COLORS.baselineGray, lineWidth: 1.5 }] : []),
                    ...(series.pF ? [{ id: "pf", label: "Primary", t: series.pF.t, y: series.pF.y, color: PAPER_COLORS.primaryBlue, lineWidth: 1.9 }] : []),
                  ],
                  haltedAtT: series.haltedAtT,
                },
              ]}
            />
          )}

          {viewTab === "pqvf" && (
            <PaperPQVfGrid
              deviceLabel={devId || "Device"}
              gfmIntervals={devIntervals}
              xMin={series.xMin}
              xMax={series.xMax}
              isZoomed={zoomRange !== null}
              onZoomXRange={(a, b) => setZoomRange([a, b])}
              onResetZoom={() => setZoomRange(null)}
              hasBaseline={compareActive}
              events={eventLines}
              exportName={`${displayCaseId}_${devId}_pqvf`}
              panels={[
                {
                  tag: "(a) Active Power",
                  yLabel: "P (pu)",
                  traces: [
                    ...(series.bP ? [{ id: "bp", label: "Fixed-GFL", t: series.bP.t, y: series.bP.y, color: PAPER_COLORS.baselineGray, lineWidth: 1.5 }] : []),
                    ...(series.pP ? [{ id: "pp", label: "Primary", t: series.pP.t, y: series.pP.y, color: PAPER_COLORS.primaryBlue, lineWidth: 1.8 }] : []),
                  ],
                },
                {
                  tag: "(b) Reactive Power",
                  yLabel: "Q (pu)",
                  traces: [
                    ...(series.bQ ? [{ id: "bq", label: "Fixed-GFL", t: series.bQ.t, y: series.bQ.y, color: PAPER_COLORS.baselineGray, lineWidth: 1.5 }] : []),
                    ...(series.pQ ? [{ id: "pq", label: "Primary", t: series.pQ.t, y: series.pQ.y, color: PAPER_COLORS.primaryBlue, lineWidth: 1.8 }] : []),
                  ],
                },
                {
                  tag: isSelectedIbr ? "(c) Voltage" : "(c) System V_min",
                  yLabel: "V (pu)",
                  traces: [
                    ...(series.bV ? [{ id: "bv", label: "Fixed-GFL", t: series.bV.t, y: series.bV.y, color: PAPER_COLORS.baselineGray, lineWidth: 1.5 }] : []),
                    ...(series.pV ? [{ id: "pv", label: "Primary", t: series.pV.t, y: series.pV.y, color: PAPER_COLORS.primaryBlue, lineWidth: 1.8 }] : []),
                  ],
                },
                {
                  tag: "(d) Frequency",
                  yLabel: "f (Hz)",
                  traces: [
                    ...(series.bF ? [{ id: "bf", label: "Fixed-GFL", t: series.bF.t, y: series.bF.y, color: PAPER_COLORS.baselineGray, lineWidth: 1.5 }] : []),
                    ...(series.pF ? [{ id: "pf", label: "Primary", t: series.pF.t, y: series.pF.y, color: PAPER_COLORS.primaryBlue, lineWidth: 1.8 }] : []),
                  ],
                  haltedAtT: series.haltedAtT,
                },
              ]}
            />
          )}

          {viewTab === "freq" && (
            <PaperTimeSeriesStack
              title="System Frequency & Minimum Bus Voltage"
              xMin={series.xMin}
              xMax={series.xMax}
              isZoomed={zoomRange !== null}
              onZoomXRange={(a, b) => setZoomRange([a, b])}
              onResetZoom={() => setZoomRange(null)}
              events={eventLines}
              exportName={`${displayCaseId}_system_freq`}
              legendItems={[
                { label: controlMethodLabel(activeJob?.primary_method || primaryMeta?.mode_events?.method || "adaptive_restoration"), color: PAPER_COLORS.primaryBlue },
                ...(compareActive ? [{ label: "Fixed-GFL Comparison", color: PAPER_COLORS.baselineGray }] : []),
              ]}
              panels={[
                {
                  id: "fsys",
                  tag: "(a) System Frequency f_sys",
                  yLabel: "f_sys (Hz)",
                  height: 195,
                  referenceLines: [{ y: 60.0, color: PAPER_COLORS.refGray, dash: PAPER_DASH.guideDot }],
                  traces: [
                    ...(series.bFsys ? [{ id: "bfsys", label: "Fixed-GFL", t: series.bFsys.t, y: series.bFsys.y, color: PAPER_COLORS.baselineGray, lineWidth: 1.5 }] : []),
                    ...(series.pFsys ? [{ id: "pfsys", label: "Primary", t: series.pFsys.t, y: series.pFsys.y, color: PAPER_COLORS.primaryBlue, lineWidth: 1.9 }] : []),
                  ],
                  haltedAtT: series.haltedAtT,
                },
                {
                  id: "vmin",
                  tag: "(b) Network Minimum Voltage V_min",
                  yLabel: "V_min (pu)",
                  height: 180,
                  referenceLines: [{ y: 0.9, color: PAPER_COLORS.alertRed, dash: PAPER_DASH.limitDash }],
                  traces: [
                    ...(series.bVmin ? [{ id: "bvmin", label: "Fixed-GFL", t: series.bVmin.t, y: series.bVmin.y, color: PAPER_COLORS.baselineGray, lineWidth: 1.5 }] : []),
                    ...(series.pVmin ? [{ id: "pvmin", label: "Primary", t: series.pVmin.t, y: series.pVmin.y, color: PAPER_COLORS.primaryBlue, lineWidth: 1.9 }] : []),
                  ],
                },
              ]}
            />
          )}

          {viewTab === "severity" && (
            <PaperSeverityChart
              seriesList={series.sevList}
              thresholdOff={0.35}
              severitySource={series.sevSource}
              xMin={series.xMin}
              xMax={series.xMax}
              events={eventLines}
              exportName={`${displayCaseId}_severity_phi`}
            />
          )}

          {viewTab === "sld_events" && (
            <div className="grid grid-cols-1 xl:grid-cols-12 gap-5 items-start">
              <div className="xl:col-span-7 space-y-4">
                {viewTopo && (
                  <PaperTopologyView
                    topology={viewTopo}
                    liveSnapshot={liveSnapshot}
                    interactiveLive={Boolean(isJobLive && activeJob)}
                    defaultHeatmap="voltage"
                    defaultPowerFlowArrows
                    onTripSg={(sgIndex) =>
                      activeJob && controlJob(activeJob.job_id, "apply_event", { kind: "sg_trip", device_index: sgIndex }).catch(() => {})
                    }
                    onCloseSg={(sgIndex) =>
                      activeJob && controlJob(activeJob.job_id, "close_sg", sgIndex).catch(() => {})
                    }
                    onSwitchIbr={(ibrIndex, targetMode) =>
                      activeJob &&
                      controlJob(activeJob.job_id, "switch_ibr", { ibr_index: ibrIndex, target_mode: targetMode }).catch(() => {})
                    }
                    exportName={`${displayCaseId}_live_sld`}
                  />
                )}

                {activeJob?.latest_sssa && (
                  <div className="card-surface p-4 bg-[#EFF6FF] border-[#BFDBFE] flex flex-wrap items-center justify-between gap-3 text-xs font-mono">
                    <span className="font-bold text-[#0F2557]">SSSA Snapshot Evaluation:</span>
                    <span>
                      Pass:{" "}
                      <strong className={activeJob.latest_sssa.passed ? "text-[#15803D]" : "text-[#B91C1C]"}>
                        {activeJob.latest_sssa.passed ? "YES" : "NO"}
                      </strong>
                    </span>
                    <span>
                      ζ<sub>min</sub> = {(activeJob.latest_sssa.zeta_min * 100).toFixed(3)}%
                    </span>
                    <span>
                      Re<sub>max</sub> = {activeJob.latest_sssa.re_max.toExponential(3)}
                    </span>
                    <span>
                      f<sub>crit</sub> = {activeJob.latest_sssa.f_crit_hz.toFixed(3)} Hz
                    </span>
                  </div>
                )}
              </div>

              <div className="xl:col-span-5 card-surface overflow-hidden">
                <div className="px-4 py-3 border-b border-[#DCE6F4] flex items-center justify-between">
                  <h3 className="text-sm font-bold text-[#0F2557]">เหตุการณ์สลับโหมด IBR (GFL ↔ GFM)</h3>
                  {activeJob && (activeJob.status === "running" || activeJob.status === "paused") && (
                    <button
                      type="button"
                      onClick={() => controlJob(activeJob.job_id, "cancel").catch(() => {})}
                      className="text-xs text-[#B91C1C] font-semibold inline-flex items-center gap-1"
                    >
                      <XCircle className="w-3.5 h-3.5" /> หยุดจำลอง
                    </button>
                  )}
                </div>
                <div className="max-h-[420px] overflow-auto">
                  <table className="w-full text-xs">
                    <thead className="bg-[#F8FAFC] text-[#475569] border-b border-[#E2E8F0] sticky top-0">
                      <tr>
                        <th className="py-2 px-3 text-right font-semibold">t (s)</th>
                        <th className="py-2 px-3 text-left font-semibold">Device</th>
                        <th className="py-2 px-3 text-center font-semibold">Transition</th>
                        <th className="py-2 px-3 text-right font-semibold">
                          <HtmlMathText text="Φ_i" />
                        </th>
                      </tr>
                    </thead>
                    <tbody className="divide-y divide-[#F1F5F9] font-mono">
                      {useBinarySaved && primaryMeta
                        ? (primaryMeta.mode_events.events ?? []).map((ev, i) => (
                            <tr key={i} className="hover:bg-[#F8FAFC]">
                              <td className="py-2 px-3 text-right font-bold text-[#0F2557]">{ev.t.toFixed(4)}</td>
                              <td className="py-2 px-3">{primaryMeta.ibr_ids[ev.device] ?? `IBR_${ev.device}`}</td>
                              <td className="py-2 px-3 text-center">
                                <span
                                  className={`px-2 py-0.5 rounded font-semibold ${
                                    ev.to === 1 ? "bg-[#EFF6FF] text-[#0000CC]" : "bg-[#F1F5F9] text-[#334155]"
                                  }`}
                                >
                                  {ev.from === 1 ? "GFM" : "GFL"} → {ev.to === 1 ? "GFM" : "GFL"}
                                </span>
                              </td>
                              <td className="py-2 px-3 text-right">{ev.severity?.S_i?.toFixed(4) ?? "—"}</td>
                            </tr>
                          ))
                        : (priLive?.mode_events ?? []).map((ev, i) => (
                            <tr key={i} className="hover:bg-[#F8FAFC]">
                              <td className="py-2 px-3 text-right font-bold text-[#0F2557]">{ev.t.toFixed(3)}</td>
                              <td className="py-2 px-3">{ev.ibr_id}</td>
                              <td className="py-2 px-3 text-center">
                                <span
                                  className={`px-2 py-0.5 rounded font-semibold ${
                                    ev.to === 1 ? "bg-[#EFF6FF] text-[#0000CC]" : "bg-[#F1F5F9] text-[#334155]"
                                  }`}
                                >
                                  {ev.from === 1 ? "GFM" : "GFL"} → {ev.to === 1 ? "GFM" : "GFL"}
                                </span>
                              </td>
                              <td className="py-2 px-3 text-right">—</td>
                            </tr>
                          ))}
                      {((useBinarySaved ? primaryMeta?.mode_events?.events?.length : priLive?.mode_events?.length) ?? 0) === 0 && (
                        <tr>
                          <td colSpan={4} className="py-8 text-center text-[#64748B] font-sans">
                            ยังไม่มีเหตุการณ์สลับโหมดในรอบนี้
                          </td>
                        </tr>
                      )}
                    </tbody>
                  </table>
                </div>
              </div>
            </div>
          )}
        </>
      )}

      <LatexExportModal
        open={latexOpen}
        onClose={() => setLatexOpen(false)}
        kind="simulation"
        payload={{
          case_id: displayCaseId,
          case_name: caseDisplayName(displayCaseId),
          rows: (() => {
            const fBase = viewTopo?.f_base_hz ?? 60.0;
            const calcRow = (
              label: string,
              fArr?: ArrayLike<number> | null,
              vArr?: ArrayLike<number> | null,
              tArr?: ArrayLike<number> | null,
              status = "OK",
              duty: number | null = null
            ) => {
              let vMin: number | null = null;
              let maxDf: number | null = null;
              let tEnd: number | null = null;
              if (tArr && tArr.length > 0) tEnd = Number(tArr[tArr.length - 1]);
              if (vArr && vArr.length > 0) {
                vMin = 99;
                for (let i = 0; i < vArr.length; i++) if (Number.isFinite(vArr[i])) vMin = Math.min(vMin, vArr[i]);
                if (vMin > 50) vMin = null;
              }
              if (fArr && fArr.length > 0) {
                maxDf = 0;
                for (let i = 0; i < fArr.length; i++) if (Number.isFinite(fArr[i])) maxDf = Math.max(maxDf, Math.abs(fArr[i] - fBase));
              }
              return { label, t_end_s: tEnd, v_min_pu: vMin, max_df_hz: maxDf, gfm_duty_mvas: duty, status };
            };
            const dutyMvas = series.modeIntervals.reduce((acc, iv) => {
              const r = viewTopo?.ibrs.find((x) => x.id === iv.ibr_id);
              return acc + Math.max(0, iv.end_t - iv.start_t) * (r?.rating_mva ?? 100);
            }, 0);
            const out = [
              calcRow(
                controlMethodLabel(controlMethod),
                series.pFsys?.y,
                series.pVmin?.y,
                series.pFsys?.t,
                primaryMeta?.solver_failure ? "HALTED" : "PASS",
                dutyMvas
              ),
            ];
            if (compareActive && series.bFsys) {
              out.push(
                calcRow(
                  "Fixed-GFL Baseline",
                  series.bFsys.y,
                  series.bVmin?.y,
                  series.bFsys.t,
                  baselineMeta?.solver_failure || baseLive?.halted_at_t ? "LoS / HALT" : "PASS",
                  0.0
                )
              );
            }
            return out;
          })(),
        }}
        filename={`simulation_${displayCaseId}.tex`}
      />
    </div>
  );
}
