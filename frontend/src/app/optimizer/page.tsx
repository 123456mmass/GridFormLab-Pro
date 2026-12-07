"use client";

import React, { useEffect, useMemo, useState } from "react";
import { useRouter } from "next/navigation";
import {
  ArrowRight,
  Bookmark,
  CheckCircle2,
  ChevronDown,
  ChevronUp,
  Cpu,
  FileCode2,
  Leaf,
  Play,
  Save,
  Sliders,
  Sparkles,
  Target,
  Trash2,
  Zap,
} from "lucide-react";
import { BeforeAfterWaveformChart } from "@/components/plots/BeforeAfterWaveformChart";
import { ConvergenceChart } from "@/components/plots/ConvergenceChart";
import { ParetoFrontChart } from "@/components/plots/ParetoFrontChart";
import { LatexExportModal } from "@/components/ui/LatexExportModal";
import { SimulationProgressPanel } from "@/components/ui/SimulationProgressPanel";
import { caseDisplayName } from "@/lib/display-names";
import type {
  BackgroundJob,
  CustomConfigPreset,
  OptimizerParamSpec,
  OptimizerPresetsPayload,
  OptimizerReport,
  OptimizerTrial,
  SavedTunedProfile,
} from "@/lib/types";
import { useHybridWs } from "@/lib/ws-client";

const ALGO_CARDS = [
  {
    id: "nsga2" as const,
    name: "SSSA-Guided NSGA-II",
    badge: "Multi-Objective Pareto",
    desc: "หาเส้น Pareto Front ระหว่าง GFM Duty (MVA·s) กับ Severity Score พร้อม Deb Feasibility",
  },
  {
    id: "cmaes" as const,
    name: "Constrained CMA-ES",
    badge: "Single-Best + Deb's Rules",
    desc: "ปรับ Covariance Matrix หาชุดค่าดีที่สุดภายใต้ข้อจำกัดแข็ง I_peak, V_min, ζ_min",
  },
  {
    id: "bo" as const,
    name: "Parallel Batch GP-EI BO",
    badge: "Pure NumPy Matérn-5/2",
    desc: "Bayesian Optimization + Kriging Believer บน DAE C++17 จริง ประหยัดรอบสำหรับกริดขนาดใหญ่",
  },
];

const BUILTIN_ICONS: Record<string, typeof Zap> = {
  auto_fast: Zap,
  auto_eco_gfm: Leaf,
  auto_pareto: Target,
};

export default function OptimizerStudioPage() {
  const router = useRouter();
  const {
    connected,
    catalog,
    cpuCount,
    activeCaseId,
    request,
    jobs,
    activeOptimizerJobId,
    setActiveOptimizerJobId,
    setPendingSimOverride,
    telemetryVersion,
    getJobLiveReport,
    fetchJobDetail,
    controlJob,
    pushToast,
    refreshCatalog,
  } = useHybridWs();

  const [caseId, setCaseId] = useState(activeCaseId);
  const [presets, setPresets] = useState<OptimizerPresetsPayload>({
    builtin: [],
    custom_configs: [],
    saved_profiles: [],
  });
  const [paramSpecs, setParamSpecs] = useState<OptimizerParamSpec[]>([]);

  // Manual / Advanced Panel state (default collapsed so 1-Click Auto-Tune is front & center!)
  const [manualOpen, setManualOpen] = useState(false);
  const [algorithm, setAlgorithm] = useState<"nsga2" | "cmaes" | "bo">("cmaes");
  const [selectedParams, setSelectedParams] = useState<string[]>([
    "gamma_on",
    "gamma_off",
    "dwell_on_s",
    "dwell_off_s",
    "M",
    "Dv",
    "kQ",
  ]);
  const [customBounds, setCustomBounds] = useState<Record<string, [number, number]>>({});
  const [dutyWeightPct, setDutyWeightPct] = useState(35); // 35% Duty / 65% Severity
  const [popSize, setPopSize] = useState(6);
  const [nGens, setNGens] = useState(4);
  const [tEndS, setTEndS] = useState(5.0);
  const [dtS, setDtS] = useState(0.001);
  const [iMaxLim, setIMaxLim] = useState(1.2);
  const [vMinLim, setVMinLim] = useState(0.9);
  const [zetaLim, setZetaLim] = useState(5.0);
  const [checkSssa, setCheckSssa] = useState(false);

  // Save Preset / Save Profile inline dialogs
  const [savePresetName, setSavePresetName] = useState("");
  const [savePresetDesc, setSavePresetDesc] = useState("");
  const [savingPreset, setSavingPreset] = useState(false);

  const [saveProfileOpen, setSaveProfileOpen] = useState(false);
  const [saveProfileName, setSaveProfileName] = useState("");
  const [exportStudyCopy, setExportStudyCopy] = useState(true);
  const [savingProfile, setSavingProfile] = useState(false);

  const [selectedTrial, setSelectedTrial] = useState<OptimizerTrial | null>(null);
  const [launching, setLaunching] = useState(false);
  const [err, setErr] = useState<string | null>(null);
  const [latexOpen, setLatexOpen] = useState(false);

  useEffect(() => {
    setCaseId(activeCaseId);
    setTEndS(activeCaseId === "ieee9_hybrid" ? 3.0 : activeCaseId === "ieee118_hybrid" ? 5.0 : 6.0);
    setDtS(activeCaseId === "ieee118_hybrid" ? 0.002 : 0.001);
  }, [activeCaseId]);

  useEffect(() => {
    if (typeof window === "undefined") return;
    const jid = new URLSearchParams(window.location.search).get("job");
    if (jid) setActiveOptimizerJobId(jid);
  }, [setActiveOptimizerJobId]);

  useEffect(() => {
    if (!connected) return;
    request<{ specs: OptimizerParamSpec[] }>("get_optimizer_param_specs")
      .then((res) => {
        const list = res.specs ?? [];
        setParamSpecs(list);
        setCustomBounds((prev) => {
          const next = { ...prev };
          for (const sp of list) {
            if (!next[sp.key]) next[sp.key] = [sp.min, sp.max];
          }
          return next;
        });
      })
      .catch(() => {});
    request<OptimizerPresetsPayload>("list_optimizer_presets")
      .then((res) =>
        setPresets({
          builtin: res.builtin ?? [],
          custom_configs: res.custom_configs ?? [],
          saved_profiles: res.saved_profiles ?? [],
        })
      )
      .catch(() => {});
  }, [connected, request]);

  const optJobs = useMemo(() => jobs.filter((j) => j.kind === "optimizer"), [jobs]);
  const activeJob: BackgroundJob | null = useMemo(() => {
    if (activeOptimizerJobId) return optJobs.find((j) => j.job_id === activeOptimizerJobId) ?? null;
    return optJobs[0] ?? null;
  }, [optJobs, activeOptimizerJobId]);

  useEffect(() => {
    if (!connected || !activeJob) return;
    fetchJobDetail(activeJob.job_id).catch(() => {});
  }, [connected, activeJob?.job_id, fetchJobDetail]); // eslint-disable-line react-hooks/exhaustive-deps

  const report = useMemo<OptimizerReport | null>(() => {
    void telemetryVersion;
    if (!activeJob) return null;
    return (
      getJobLiveReport<OptimizerReport>(activeJob.job_id) ??
      ((activeJob.result?.report as OptimizerReport | undefined) ?? null)
    );
  }, [activeJob, getJobLiveReport, telemetryVersion]);

  const activeTrial = useMemo(() => {
    if (!report) return null;
    if (selectedTrial) {
      // Refresh trace from latest report if selected trial is in pareto_front or best/baseline
      const match =
        (report.baseline.trial_id === selectedTrial.trial_id ? report.baseline : null) ??
        (report.best.trial_id === selectedTrial.trial_id ? report.best : null) ??
        report.pareto_front.find((p) => p.trial_id === selectedTrial.trial_id);
      return match ?? selectedTrial;
    }
    return report.best;
  }, [report, selectedTrial]);

  const toggleParam = (k: string) => {
    setSelectedParams((prev) => (prev.includes(k) ? prev.filter((x) => x !== k) : [...prev, k]));
  };

  const handleLaunchAutoPreset = async (presetId: string) => {
    if (!connected) return;
    setLaunching(true);
    setErr(null);
    setSelectedTrial(null);
    try {
      const res = await request<{ job: BackgroundJob }>("start_autotune_preset_job", {
        case_id: caseId,
        preset_id: presetId,
      });
      setActiveOptimizerJobId(res.job.job_id);
    } catch (e) {
      setErr(e instanceof Error ? e.message : String(e));
    } finally {
      setLaunching(false);
    }
  };

  const handleLaunchManual = async () => {
    if (!connected || selectedParams.length === 0) return;
    setLaunching(true);
    setErr(null);
    setSelectedTrial(null);
    const boundsObj: Record<string, [number, number]> = {};
    for (const k of selectedParams) {
      if (customBounds[k]) boundsObj[k] = customBounds[k];
    }
    try {
      const res = await request<{ job: BackgroundJob }>("start_optimizer_job", {
        optimizer_request: {
          case_id: caseId,
          preset_name: `Manual (${algorithm.toUpperCase()})`,
          algorithm,
          param_keys: selectedParams,
          bounds: boundsObj,
          pop_size: popSize,
          n_generations: nGens,
          t_end_s: tEndS,
          dt_s: dtS,
          check_sssa: checkSssa,
          objective_weights: { severity: (100 - dutyWeightPct) / 100, duty: dutyWeightPct / 100 },
          constraints: { i_max_pu: iMaxLim, v_min_pu: vMinLim, zeta_min_pct: zetaLim },
        },
      });
      setActiveOptimizerJobId(res.job.job_id);
    } catch (e) {
      setErr(e instanceof Error ? e.message : String(e));
    } finally {
      setLaunching(false);
    }
  };

  const handleSaveManualPreset = async () => {
    if (!connected || !savePresetName.trim()) return;
    setSavingPreset(true);
    setErr(null);
    const boundsObj: Record<string, [number, number]> = {};
    for (const k of selectedParams) {
      if (customBounds[k]) boundsObj[k] = customBounds[k];
    }
    try {
      const res = await request<OptimizerPresetsPayload>("save_optimizer_preset", {
        name: savePresetName.trim(),
        description: savePresetDesc.trim() || `${algorithm.toUpperCase()} · ${selectedParams.length} params`,
        config: {
          algorithm,
          param_keys: selectedParams,
          bounds: boundsObj,
          pop_size: popSize,
          n_generations: nGens,
          t_end_s: tEndS,
          dt_s: dtS,
          check_sssa: checkSssa,
          objective_weights: { severity: (100 - dutyWeightPct) / 100, duty: dutyWeightPct / 100 },
          constraints: { i_max_pu: iMaxLim, v_min_pu: vMinLim, zeta_min_pct: zetaLim },
        },
      });
      setPresets({
        builtin: res.builtin ?? presets.builtin,
        custom_configs: res.custom_configs ?? [],
        saved_profiles: res.saved_profiles ?? presets.saved_profiles,
      });
      setSavePresetName("");
      setSavePresetDesc("");
      pushToast({
        kind: "success",
        title: "บันทึก Manual Preset สำเร็จ",
        message: "ผู้อื่นสามารถเลือกโหลดและกดรัน Preset นี้ได้ทันที",
      });
    } catch (e) {
      setErr(e instanceof Error ? e.message : String(e));
    } finally {
      setSavingPreset(false);
    }
  };

  const handleLoadCustomPresetIntoManual = (preset: CustomConfigPreset) => {
    const cfg = preset.config || {};
    if (cfg.algorithm) setAlgorithm(cfg.algorithm);
    if (cfg.param_keys && cfg.param_keys.length > 0) setSelectedParams(cfg.param_keys);
    if (cfg.bounds) setCustomBounds((prev) => ({ ...prev, ...cfg.bounds }));
    if (cfg.pop_size) setPopSize(cfg.pop_size);
    if (cfg.n_generations) setNGens(cfg.n_generations);
    if (cfg.t_end_s) setTEndS(cfg.t_end_s);
    if (cfg.dt_s) setDtS(cfg.dt_s);
    if (cfg.check_sssa !== undefined) setCheckSssa(cfg.check_sssa);
    if (cfg.objective_weights) {
      const s = cfg.objective_weights.severity + cfg.objective_weights.duty;
      if (s > 0) setDutyWeightPct(Math.round((cfg.objective_weights.duty / s) * 100));
    }
    if (cfg.constraints) {
      setIMaxLim(cfg.constraints.i_max_pu);
      setVMinLim(cfg.constraints.v_min_pu);
      setZetaLim(cfg.constraints.zeta_min_pct);
    }
    setManualOpen(true);
    pushToast({ kind: "info", title: `โหลด Preset: ${preset.name}`, message: "สามารถแก้ไขต่อหรือกดรันได้ทันที" });
  };

  const handleDeletePreset = async (presetId: string, bucket: "custom_configs" | "saved_profiles") => {
    if (!connected) return;
    try {
      const res = await request<OptimizerPresetsPayload>("delete_optimizer_preset", { preset_id: presetId, bucket });
      setPresets({
        builtin: res.builtin ?? presets.builtin,
        custom_configs: res.custom_configs ?? [],
        saved_profiles: res.saved_profiles ?? [],
      });
    } catch (e) {
      setErr(e instanceof Error ? e.message : String(e));
    }
  };

  const handleSaveTunedProfile = async () => {
    if (!connected || !report || !activeTrial) return;
    const pname = saveProfileName.trim() || `${caseId}_${report.algorithm}_T${activeTrial.trial_id}`;
    setSavingProfile(true);
    setErr(null);
    try {
      const res = await request<OptimizerPresetsPayload & { profile?: SavedTunedProfile }>("save_tuned_profile", {
        name: pname,
        case_id: report.case_id,
        algorithm: report.algorithm,
        trial: activeTrial,
        baseline: report.baseline,
        export_study_copy: exportStudyCopy,
      });
      setPresets({
        builtin: res.builtin ?? presets.builtin,
        custom_configs: res.custom_configs ?? presets.custom_configs,
        saved_profiles: res.saved_profiles ?? [],
      });
      setSaveProfileOpen(false);
      setSaveProfileName("");
      if (exportStudyCopy) refreshCatalog().catch(() => {});
      pushToast({
        kind: "success",
        title: "บันทึกชุดพารามิเตอร์ที่จูนได้แล้ว",
        message: res.profile?.exported_study
          ? `บันทึกโปรไฟล์และสร้าง Study ${res.profile.exported_study} เรียบร้อย`
          : `บันทึกโปรไฟล์ "${pname}" เก็บไว้ใช้งานต่อแล้ว`,
      });
    } catch (e) {
      setErr(e instanceof Error ? e.message : String(e));
    } finally {
      setSavingProfile(false);
    }
  };

  const handleApplyToSimulation = (trial: OptimizerTrial, labelOverride?: string) => {
    if (!trial.sim_override) return;
    setPendingSimOverride({
      sourceLabel:
        labelOverride ??
        `${report?.preset_name ?? report?.algorithm.toUpperCase() ?? "Optimizer"} Trial #${trial.trial_id} (Duty=${trial.gfm_duty_mvas.toFixed(1)} MVA·s)`,
      case_id: trial.sim_override.case_id,
      method: trial.sim_override.method,
      params: trial.sim_override.params,
      events: trial.sim_override.events,
      t_end_s: trial.sim_override.t_end_s,
      dt_s: trial.sim_override.dt_s,
    });
    router.push("/simulation");
  };

  const handleOpenSavedProfileInSim = (prof: SavedTunedProfile) => {
    if (!prof.sim_override) return;
    setPendingSimOverride({
      sourceLabel: `Saved Profile: ${prof.name}`,
      case_id: prof.sim_override.case_id,
      method: prof.sim_override.method,
      params: prof.sim_override.params,
      events: prof.sim_override.events,
      t_end_s: prof.sim_override.t_end_s,
      dt_s: prof.sim_override.dt_s,
    });
    router.push("/simulation");
  };

  const isRunning = activeJob?.status === "running";

  return (
    <div className="space-y-5">
      {/* ==================== 1. HERO 1-CLICK AUTO-TUNE BAR ==================== */}
      <div className="card-surface p-4 space-y-4">
        <div className="flex flex-wrap items-center justify-between gap-3">
          <div>
            <h2 className="text-sm font-bold text-[#0F2557] flex items-center gap-2">
              <Zap className="w-4 h-4 text-[#1D4ED8]" />
              1-Click Real-DAE Auto-Tune (กดปุ่มเดียวจบ — วัดผล Before vs. After บนหน้านี้ทันที)
            </h2>
            <p className="text-xs text-[#64748B] mt-0.5">
              ระบบตั้งค่า Horizon, อัลกอริทึม และขอบเขตให้เหมาะกับโครงข่ายอัตโนมัติ รันบนเอนจิน C++17 DAE จริงแบบขนาน
            </p>
          </div>
          <div className="flex flex-wrap items-center gap-2">
            <select
              value={caseId}
              onChange={(e) => setCaseId(e.target.value)}
              className="h-9 px-3 rounded-lg border border-[#CBD5E1] bg-white text-xs font-semibold text-[#0F2557]"
            >
              {(catalog?.cases ?? []).map((c) => (
                <option key={c.case_id} value={c.case_id}>
                  {caseDisplayName(c.case_id, c.name)}
                </option>
              ))}
            </select>
            <span className="h-9 px-3 rounded-lg bg-[#EFF6FF] border border-[#BFDBFE] font-mono text-[11px] font-semibold text-[#1D4ED8] inline-flex items-center gap-1.5">
              <Cpu className="w-3.5 h-3.5" /> {cpuCount} Threads Parallel
            </span>
          </div>
        </div>

        {/* 3 Big One-Click Built-In Preset Cards */}
        <div className="grid grid-cols-1 md:grid-cols-3 gap-3">
          {presets.builtin.map((bp, idx) => {
            const Icon = BUILTIN_ICONS[bp.id] ?? Sparkles;
            const isPrimary = idx === 0;
            return (
              <div
                key={bp.id}
                className={`p-4 rounded-xl border flex flex-col justify-between gap-3 transition-all ${
                  isPrimary
                    ? "bg-gradient-to-br from-[#EFF6FF] to-white border-[#93C5FD] shadow-xs"
                    : "bg-white border-[#DCE6F4] hover:border-[#93C5FD]"
                }`}
              >
                <div className="space-y-1.5">
                  <div className="flex items-center justify-between gap-2">
                    <span className="text-sm font-bold text-[#0F2557] inline-flex items-center gap-1.5">
                      <Icon className={`w-4 h-4 ${isPrimary ? "text-[#1D4ED8]" : bp.id === "auto_eco_gfm" ? "text-[#16A34A]" : "text-[#7C3AED]"}`} />
                      {bp.name}
                    </span>
                  </div>
                  <span className="inline-block px-2 py-0.5 rounded bg-[#F1F5F9] text-[#334155] font-mono text-[10px] font-semibold">
                    {bp.badge}
                  </span>
                  <p className="text-[11.5px] text-[#475569] leading-relaxed">{bp.description}</p>
                </div>
                <button
                  type="button"
                  disabled={!connected || launching || isRunning}
                  onClick={() => handleLaunchAutoPreset(bp.id)}
                  className={`h-9 px-3.5 rounded-lg text-xs font-bold inline-flex items-center justify-center gap-1.5 transition-colors disabled:opacity-50 ${
                    isPrimary
                      ? "bg-[#1D4ED8] hover:bg-[#1E40AF] text-white"
                      : "bg-[#0F2557] hover:bg-[#1E3A8A] text-white"
                  }`}
                >
                  <Play className="w-3.5 h-3.5" />
                  {isRunning ? `กำลังจูน ${activeJob?.pct.toFixed(0)}%` : "เริ่ม Auto-Tune ทันที"}
                </button>
              </div>
            );
          })}
        </div>

        {/* Saved Custom Presets & Saved Tuned Profiles Strip */}
        {(presets.custom_configs.length > 0 || presets.saved_profiles.length > 0) && (
          <div className="pt-3 border-t border-[#E2E8F0] grid grid-cols-1 lg:grid-cols-2 gap-3 text-xs">
            {presets.custom_configs.length > 0 && (
              <div className="space-y-1.5">
                <div className="font-bold text-[#0F2557] inline-flex items-center gap-1.5">
                  <Bookmark className="w-3.5 h-3.5 text-[#1D4ED8]" /> Custom Manual Presets ที่บันทึกไว้ ({presets.custom_configs.length})
                </div>
                <div className="flex flex-wrap gap-1.5">
                  {presets.custom_configs.map((cp) => (
                    <div
                      key={cp.id}
                      className="inline-flex items-center gap-1 px-2.5 py-1 rounded-lg bg-[#F8FAFC] border border-[#CBD5E1]"
                    >
                      <button
                        type="button"
                        onClick={() => handleLoadCustomPresetIntoManual(cp)}
                        title={cp.description}
                        className="font-semibold text-[#0F2557] hover:text-[#1D4ED8]"
                      >
                        {cp.name}
                      </button>
                      <button
                        type="button"
                        disabled={!connected || isRunning}
                        onClick={() => handleLaunchAutoPreset(cp.id)}
                        title="รัน Preset นี้ทันที"
                        className="p-0.5 text-[#16A34A] hover:text-[#15803D] disabled:opacity-40"
                      >
                        <Play className="w-3 h-3" />
                      </button>
                      <button
                        type="button"
                        onClick={() => handleDeletePreset(cp.id, "custom_configs")}
                        title="ลบ Preset"
                        className="p-0.5 text-[#94A3B8] hover:text-[#DC2626]"
                      >
                        <Trash2 className="w-3 h-3" />
                      </button>
                    </div>
                  ))}
                </div>
              </div>
            )}

            {presets.saved_profiles.length > 0 && (
              <div className="space-y-1.5">
                <div className="font-bold text-[#0F2557] inline-flex items-center gap-1.5">
                  <Save className="w-3.5 h-3.5 text-[#16A34A]" /> ผลลัพธ์ที่จูนเก็บไว้ ({presets.saved_profiles.length})
                </div>
                <div className="flex flex-wrap gap-1.5">
                  {presets.saved_profiles.map((pf) => (
                    <div
                      key={pf.id}
                      className="inline-flex items-center gap-1.5 px-2.5 py-1 rounded-lg bg-[#ECFDF5] border border-[#86EFAC]"
                    >
                      <span className="font-semibold text-[#166534]">{pf.name}</span>
                      <span className="font-mono text-[10px] text-[#15803D]">
                        ({pf.case_id} · {pf.metrics.gfm_duty_mvas?.toFixed(0) ?? "--"} MVA·s)
                      </span>
                      {pf.sim_override && (
                        <button
                          type="button"
                          onClick={() => handleOpenSavedProfileInSim(pf)}
                          className="text-[10px] font-bold text-[#1D4ED8] hover:underline"
                        >
                          จำลอง
                        </button>
                      )}
                      <button
                        type="button"
                        onClick={() => handleDeletePreset(pf.id, "saved_profiles")}
                        title="ลบโปรไฟล์"
                        className="p-0.5 text-[#64748B] hover:text-[#DC2626]"
                      >
                        <Trash2 className="w-3 h-3" />
                      </button>
                    </div>
                  ))}
                </div>
              </div>
            )}
          </div>
        )}
      </div>

      {/* ==================== 2. COLLAPSIBLE MANUAL / ADVANCED DRAWER ==================== */}
      <div className="card-surface overflow-hidden">
        <button
          type="button"
          onClick={() => setManualOpen((v) => !v)}
          className="w-full px-4 py-3 bg-[#F8FAFC] hover:bg-[#EFF6FF]/60 flex items-center justify-between text-left transition-colors"
        >
          <div className="flex items-center gap-2">
            <Sliders className="w-4 h-4 text-[#1D4ED8]" />
            <div>
              <div className="text-xs font-bold text-[#0F2557]">
                โหมด Manual &amp; บันทึก Preset เอง (เลือกอัลกอริทึม · ขอบเขตพารามิเตอร์ · ข้อจำกัดแข็ง)
              </div>
              <div className="text-[11px] text-[#64748B]">
                เปิดแผงนี้เมื่อต้องการกำหนดตัวแปรเอง หรือบันทึกชุดตั้งค่าไว้ให้คนอื่นกดจูนซ้ำ
              </div>
            </div>
          </div>
          <span className="text-xs font-semibold text-[#1D4ED8] inline-flex items-center gap-1">
            {manualOpen ? "พับเก็บ" : "เปิดโหมด Manual"}
            {manualOpen ? <ChevronUp className="w-4 h-4" /> : <ChevronDown className="w-4 h-4" />}
          </span>
        </button>

        {manualOpen && (
          <div className="p-4 border-t border-[#DCE6F4] space-y-4">
            {/* Algorithm Cards */}
            <div className="grid grid-cols-1 md:grid-cols-3 gap-2.5">
              {ALGO_CARDS.map((card) => {
                const active = algorithm === card.id;
                return (
                  <button
                    key={card.id}
                    type="button"
                    onClick={() => setAlgorithm(card.id)}
                    className={`text-left p-3 rounded-xl border transition-all ${
                      active
                        ? "bg-[#EFF6FF] border-[#1D4ED8] ring-1 ring-[#93C5FD]"
                        : "bg-white border-[#DCE6F4] hover:border-[#93C5FD]"
                    }`}
                  >
                    <div className="flex items-center justify-between gap-2">
                      <span className="text-xs font-bold text-[#0F2557]">{card.name}</span>
                      <span
                        className={`px-1.5 py-0.5 rounded text-[10px] font-bold ${
                          active ? "bg-[#1D4ED8] text-white" : "bg-[#F1F5F9] text-[#475569]"
                        }`}
                      >
                        {card.badge}
                      </span>
                    </div>
                    <p className="mt-1 text-[11px] text-[#475569]">{card.desc}</p>
                  </button>
                );
              })}
            </div>

            {/* Numeric Budget & Constraints */}
            <div className="grid grid-cols-2 sm:grid-cols-4 lg:grid-cols-7 gap-3 items-end">
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Pop / Batch</label>
                <input
                  type="number"
                  min={4}
                  max={28}
                  value={popSize}
                  onChange={(e) => setPopSize(Number(e.target.value) || 6)}
                  className="w-full h-8 px-2 rounded-lg border border-[#CBD5E1] font-mono text-xs"
                />
              </div>
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Generations</label>
                <input
                  type="number"
                  min={2}
                  max={30}
                  value={nGens}
                  onChange={(e) => setNGens(Number(e.target.value) || 4)}
                  className="w-full h-8 px-2 rounded-lg border border-[#CBD5E1] font-mono text-xs"
                />
              </div>
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">t_end (s)</label>
                <input
                  type="number"
                  step={0.5}
                  value={tEndS}
                  onChange={(e) => setTEndS(Number(e.target.value) || 4.0)}
                  className="w-full h-8 px-2 rounded-lg border border-[#CBD5E1] font-mono text-xs"
                />
              </div>
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">dt (s)</label>
                <input
                  type="number"
                  step={0.0005}
                  value={dtS}
                  onChange={(e) => setDtS(Number(e.target.value) || 0.001)}
                  className="w-full h-8 px-2 rounded-lg border border-[#CBD5E1] font-mono text-xs"
                />
              </div>
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">I_peak ≤ (pu)</label>
                <input
                  type="number"
                  step={0.05}
                  value={iMaxLim}
                  onChange={(e) => setIMaxLim(Number(e.target.value) || 1.2)}
                  className="w-full h-8 px-2 rounded-lg border border-[#CBD5E1] font-mono text-xs"
                />
              </div>
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">V_min ≥ (pu)</label>
                <input
                  type="number"
                  step={0.01}
                  value={vMinLim}
                  onChange={(e) => setVMinLim(Number(e.target.value) || 0.9)}
                  className="w-full h-8 px-2 rounded-lg border border-[#CBD5E1] font-mono text-xs"
                />
              </div>
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">ζ_min ≥ (%)</label>
                <input
                  type="number"
                  step={0.5}
                  value={zetaLim}
                  onChange={(e) => setZetaLim(Number(e.target.value) || 5.0)}
                  className="w-full h-8 px-2 rounded-lg border border-[#CBD5E1] font-mono text-xs"
                />
              </div>
            </div>

            {/* Objective Weight Slider */}
            <div className="flex flex-wrap items-center gap-4 text-xs bg-[#F8FAFC] p-3 rounded-lg border border-[#E2E8F0]">
              <span className="font-semibold text-[#0F2557]">สมดุลเป้าหมาย:</span>
              <span className="font-mono text-[#1D4ED8]">Severity {100 - dutyWeightPct}%</span>
              <input
                type="range"
                min={10}
                max={85}
                step={5}
                value={dutyWeightPct}
                onChange={(e) => setDutyWeightPct(Number(e.target.value))}
                className="flex-1 min-w-[140px] accent-[#1D4ED8]"
              />
              <span className="font-mono text-[#16A34A]">ประหยัด GFM Duty {dutyWeightPct}%</span>
              <label className="inline-flex items-center gap-1.5 text-[#334155] cursor-pointer ml-auto">
                <input
                  type="checkbox"
                  checked={checkSssa}
                  onChange={(e) => setCheckSssa(e.target.checked)}
                  className="accent-[#1D4ED8]"
                />
                ตรวจ SSSA (ζ ≥ {zetaLim}%) ทุกตัว
              </label>
            </div>

            {/* Parameter Checklist + Editable Bounds */}
            <div className="space-y-2">
              <div className="text-xs font-bold text-[#0F2557]">
                พารามิเตอร์ที่จูนได้และขอบเขต [Min, Max] ({selectedParams.length} ตัวที่เลือก):
              </div>
              <div className="grid grid-cols-1 sm:grid-cols-2 lg:grid-cols-3 gap-2">
                {paramSpecs.map((sp) => {
                  const on = selectedParams.includes(sp.key);
                  const b = customBounds[sp.key] ?? [sp.min, sp.max];
                  return (
                    <div
                      key={sp.key}
                      className={`p-2 rounded-lg border flex items-center justify-between gap-2 text-[11px] ${
                        on
                          ? sp.group === "policy"
                            ? "bg-[#EFF6FF] border-[#93C5FD]"
                            : "bg-[#ECFDF5] border-[#86EFAC]"
                          : "bg-white border-[#E2E8F0] opacity-70"
                      }`}
                    >
                      <label className="inline-flex items-center gap-1.5 cursor-pointer font-semibold text-[#0F2557] truncate">
                        <input
                          type="checkbox"
                          checked={on}
                          onChange={() => toggleParam(sp.key)}
                          className="accent-[#1D4ED8]"
                        />
                        <span className="truncate">{sp.label}</span>
                      </label>
                      {on && (
                        <div className="flex items-center gap-1 shrink-0 font-mono">
                          <input
                            type="number"
                            step="any"
                            value={b[0]}
                            onChange={(e) =>
                              setCustomBounds((prev) => ({
                                ...prev,
                                [sp.key]: [Number(e.target.value), b[1]],
                              }))
                            }
                            className="w-14 h-6 px-1 rounded border border-[#CBD5E1] bg-white text-[10.5px]"
                          />
                          <span>–</span>
                          <input
                            type="number"
                            step="any"
                            value={b[1]}
                            onChange={(e) =>
                              setCustomBounds((prev) => ({
                                ...prev,
                                [sp.key]: [b[0], Number(e.target.value)],
                              }))
                            }
                            className="w-14 h-6 px-1 rounded border border-[#CBD5E1] bg-white text-[10.5px]"
                          />
                        </div>
                      )}
                    </div>
                  );
                })}
              </div>
            </div>

            {/* Save Custom Preset + Launch Manual */}
            <div className="pt-3 border-t border-[#E2E8F0] flex flex-wrap items-center justify-between gap-3">
              <div className="flex flex-wrap items-center gap-2">
                <input
                  type="text"
                  placeholder="ตั้งชื่อ Preset (เช่น My NE39 Policy)"
                  value={savePresetName}
                  onChange={(e) => setSavePresetName(e.target.value)}
                  className="h-9 px-3 rounded-lg border border-[#CBD5E1] bg-white text-xs w-56"
                />
                <input
                  type="text"
                  placeholder="คำอธิบายสั้นๆ (ไม่บังคับ)"
                  value={savePresetDesc}
                  onChange={(e) => setSavePresetDesc(e.target.value)}
                  className="h-9 px-3 rounded-lg border border-[#CBD5E1] bg-white text-xs w-48"
                />
                <button
                  type="button"
                  disabled={!connected || savingPreset || !savePresetName.trim()}
                  onClick={handleSaveManualPreset}
                  className="h-9 px-3.5 rounded-lg border border-[#BFDBFE] bg-[#EFF6FF] hover:bg-[#DBEAFE] text-[#1D4ED8] text-xs font-bold inline-flex items-center gap-1.5 disabled:opacity-40"
                >
                  <Bookmark className="w-3.5 h-3.5" /> บันทึกเป็น Preset
                </button>
              </div>
              <button
                type="button"
                disabled={!connected || launching || isRunning || selectedParams.length === 0}
                onClick={handleLaunchManual}
                className="h-9 px-4 rounded-lg bg-[#1D4ED8] hover:bg-[#1E40AF] disabled:opacity-50 text-white text-xs font-bold inline-flex items-center gap-1.5"
              >
                <Play className="w-3.5 h-3.5" /> รันตามตั้งค่า Manual ({algorithm.toUpperCase()})
              </button>
            </div>
          </div>
        )}
      </div>

      {/* Live Background Progress */}
      {activeJob && activeJob.status === "running" && (
        <SimulationProgressPanel
          progress={{
            title: activeJob.title,
            stage: activeJob.stage,
            done: activeJob.done,
            total: activeJob.total,
            pct: activeJob.pct,
            elapsed_s: activeJob.elapsed_s,
            eta_s: activeJob.eta_s,
          }}
          onCancel={() => controlJob(activeJob.job_id, "cancel").catch(() => {})}
        />
      )}

      {err && <div className="p-3 rounded-xl bg-[#FEF2F2] border border-[#FECACA] text-xs text-[#991B1B]">{err}</div>}

      {/* ==================== 3. SINGLE-PAGE UNIFIED RESULTS VIEW ==================== */}
      {report && (
        <div className="space-y-5">
          {/* Selected Trial Actions Banner */}
          {activeTrial && (
            <div className="card-surface p-4 border-l-4 border-l-[#1D4ED8] space-y-3">
              <div className="flex flex-wrap items-center justify-between gap-3">
                <div className="space-y-1">
                  <div className="flex flex-wrap items-center gap-2 text-xs font-bold text-[#0F2557]">
                    <Sparkles className="w-4 h-4 text-[#1D4ED8]" />
                    {report.preset_name ? `${report.preset_name} · ` : ""}
                    ชุดพารามิเตอร์ที่เลือก: Trial #{activeTrial.trial_id}
                    <span
                      className={`px-2 py-0.5 rounded text-[10px] font-bold ${
                        activeTrial.feasible ? "bg-[#DCFCE7] text-[#166534]" : "bg-[#FEE2E2] text-[#991B1B]"
                      }`}
                    >
                      {activeTrial.feasible ? "FEASIBLE (ผ่านทุกเงื่อนไข)" : `CV = ${activeTrial.cv.toFixed(4)}`}
                    </span>
                  </div>
                  <div className="flex flex-wrap gap-1.5 text-[11px] font-mono text-[#334155]">
                    {Object.entries(activeTrial.params).map(([k, v]) => (
                      <span key={k} className="px-2 py-0.5 rounded bg-[#F8FAFC] border border-[#DCE6F4]">
                        {k} = <strong className="text-[#1D4ED8]">{v.toFixed(3)}</strong>
                      </span>
                    ))}
                  </div>
                </div>

                <div className="flex flex-wrap items-center gap-2">
                  <button
                    type="button"
                    onClick={() => {
                      setSaveProfileOpen((v) => !v);
                      setSaveProfileName(`${report.case_id}_${report.algorithm}_T${activeTrial.trial_id}`);
                    }}
                    className="h-9 px-3 rounded-lg border border-[#86EFAC] bg-[#ECFDF5] hover:bg-[#DCFCE7] text-[#166534] text-xs font-bold inline-flex items-center gap-1.5"
                  >
                    <Save className="w-3.5 h-3.5" /> บันทึกผลจูนนี้เก็บไว้
                  </button>
                  <button
                    type="button"
                    onClick={() => handleApplyToSimulation(activeTrial)}
                    className="h-9 px-3.5 rounded-lg bg-[#1D4ED8] hover:bg-[#1E40AF] text-white text-xs font-bold inline-flex items-center gap-1.5"
                  >
                    <CheckCircle2 className="w-3.5 h-3.5" /> เปิดต่อใน /simulation
                    <ArrowRight className="w-3.5 h-3.5" />
                  </button>
                  <button
                    type="button"
                    onClick={() => setLatexOpen(true)}
                    className="h-9 px-3 rounded-lg border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-xs font-semibold text-[#0F2557] inline-flex items-center gap-1.5"
                  >
                    <FileCode2 className="w-3.5 h-3.5 text-[#1D4ED8]" /> LaTeX
                  </button>
                </div>
              </div>

              {saveProfileOpen && (
                <div className="pt-3 border-t border-[#E2E8F0] flex flex-wrap items-center gap-3 text-xs">
                  <input
                    type="text"
                    value={saveProfileName}
                    onChange={(e) => setSaveProfileName(e.target.value)}
                    placeholder="ชื่อชุดผลลัพธ์..."
                    className="h-8 px-3 rounded-lg border border-[#CBD5E1] bg-white text-xs w-64"
                  />
                  <label className="inline-flex items-center gap-1.5 cursor-pointer text-[#334155]">
                    <input
                      type="checkbox"
                      checked={exportStudyCopy}
                      onChange={(e) => setExportStudyCopy(e.target.checked)}
                      className="accent-[#16A34A]"
                    />
                    สร้างไฟล์ Study (.json) ให้เลือกโหลดใน /simulation ด้วย
                  </label>
                  <button
                    type="button"
                    disabled={savingProfile}
                    onClick={handleSaveTunedProfile}
                    className="h-8 px-3.5 rounded-lg bg-[#16A34A] hover:bg-[#15803D] text-white font-bold text-xs"
                  >
                    {savingProfile ? "กำลังบันทึก..." : "ยืนยันบันทึก"}
                  </button>
                </div>
              )}
            </div>
          )}

          {/* SINGLE-PAGE BEFORE vs AFTER REAL-DAE WAVEFORM CHART */}
          <BeforeAfterWaveformChart
            baseline={report.baseline}
            selected={activeTrial}
            fBaseHz={report.f_base_hz ?? 60.0}
            vMinLimitPu={report.constraints?.v_min_pu ?? 0.9}
          />

          {/* Pareto Front + Convergence + KPI Table */}
          <div className="grid grid-cols-1 xl:grid-cols-12 gap-5 items-start">
            <div className="xl:col-span-7">
              <ParetoFrontChart
                trials={report.trials}
                paretoFront={report.pareto_front}
                baseline={report.baseline}
                selectedTrialId={activeTrial?.trial_id ?? null}
                onSelectTrial={(t) => setSelectedTrial(t)}
              />
            </div>

            <div className="xl:col-span-5 space-y-4">
              <ConvergenceChart points={report.convergence} algorithm={report.algorithm} />

              <div className="card-surface overflow-hidden">
                <div className="px-4 py-2.5 border-b border-[#DCE6F4] flex items-center justify-between">
                  <h3 className="text-xs font-bold text-[#0F2557]">ตารางเทียบ Before (Baseline) vs. After (Selected)</h3>
                  <span className="text-[11px] font-mono text-[#64748B]">
                    Feasible {report.n_feasible}/{report.n_evals} · {report.elapsed_s}s
                  </span>
                </div>
                <table className="w-full text-xs">
                  <thead className="bg-[#F8FAFC] text-[#475569] border-b border-[#E2E8F0]">
                    <tr>
                      <th className="py-2 px-3 text-left font-semibold">KPI</th>
                      <th className="py-2 px-3 text-right font-semibold">Baseline</th>
                      <th className="py-2 px-3 text-right font-semibold">Selected</th>
                      <th className="py-2 px-3 text-right font-semibold">Delta</th>
                    </tr>
                  </thead>
                  <tbody className="divide-y divide-[#F1F5F9] font-mono">
                    {[
                      { label: "GFM Duty (MVA·s)", k: "gfm_duty_mvas" as const, d: 1, lowerBetter: true },
                      { label: "Peak |Δf| (Hz)", k: "peak_df_hz" as const, d: 4, lowerBetter: true },
                      { label: "V_min (pu)", k: "v_min_pu" as const, d: 4, lowerBetter: false },
                      { label: "Peak I_conv (pu)", k: "i_peak_pu" as const, d: 3, lowerBetter: true },
                      { label: "Severity Score", k: "severity_score" as const, d: 4, lowerBetter: true },
                      { label: "Switches (#)", k: "n_switches" as const, d: 0, lowerBetter: true },
                    ].map((row) => {
                      const bv = Number(report.baseline[row.k] ?? 0);
                      const av = Number((activeTrial ?? report.best)[row.k] ?? 0);
                      const diff = av - bv;
                      const good = row.lowerBetter ? diff <= 0 : diff >= 0;
                      return (
                        <tr key={row.label}>
                          <td className="py-1.5 px-3 font-sans font-medium text-[#0F2557]">{row.label}</td>
                          <td className="py-1.5 px-3 text-right text-[#64748B]">{bv.toFixed(row.d)}</td>
                          <td className="py-1.5 px-3 text-right font-bold text-[#0F2557]">{av.toFixed(row.d)}</td>
                          <td className={`py-1.5 px-3 text-right font-bold ${good ? "text-[#16A34A]" : "text-[#DC2626]"}`}>
                            {diff >= 0 ? "+" : ""}
                            {diff.toFixed(row.d)}
                          </td>
                        </tr>
                      );
                    })}
                  </tbody>
                </table>
              </div>
            </div>
          </div>
        </div>
      )}

      <LatexExportModal
        open={latexOpen}
        onClose={() => setLatexOpen(false)}
        kind="optimizer"
        payload={{
          algorithm: report?.algorithm.toUpperCase() ?? algorithm.toUpperCase(),
          case_id: report?.case_id ?? caseId,
          baseline: report?.baseline ?? {},
          best: activeTrial ?? report?.best ?? {},
        }}
        filename={`optimizer_${report?.algorithm ?? algorithm}_${report?.case_id ?? caseId}.tex`}
      />
    </div>
  );
}
