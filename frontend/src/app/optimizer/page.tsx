"use client";

import React, { useEffect, useMemo, useState } from "react";
import { useRouter } from "next/navigation";
import { ArrowRight, CheckCircle2, Cpu, FileCode2, Play, Sparkles, Sliders } from "lucide-react";
import { ConvergenceChart } from "@/components/plots/ConvergenceChart";
import { ParetoFrontChart } from "@/components/plots/ParetoFrontChart";
import { LatexExportModal } from "@/components/ui/LatexExportModal";
import { SimulationProgressPanel } from "@/components/ui/SimulationProgressPanel";
import { caseDisplayName } from "@/lib/display-names";
import type { BackgroundJob, OptimizerParamSpec, OptimizerReport, OptimizerTrial } from "@/lib/types";
import { useHybridWs } from "@/lib/ws-client";

const ALGO_CARDS = [
  {
    id: "nsga2" as const,
    name: "SSSA-Guided NSGA-II",
    badge: "Multi-Objective Pareto",
    desc: "หาเส้น Pareto Front ระหว่าง GFM Duty (MVA·s) กับ Frequency/Voltage Severity พร้อม Deb Feasibility",
  },
  {
    id: "cmaes" as const,
    name: "Constrained CMA-ES",
    badge: "Single-Best + Deb's Rules",
    desc: "ปรับ Covariance Matrix หาชุดค่าดีที่สุดภายใต้ข้อจำกัดแข็ง I_peak ≤ 1.2 pu, V_min ≥ 0.90 pu, ζ ≥ 5%",
  },
  {
    id: "bo" as const,
    name: "Parallel Batch GP-EI BO",
    badge: "Pure NumPy Matérn-5/2",
    desc: "Bayesian Optimization + Kriging Believer บน DAE C++17 จริง (ไม่ใช่ Surrogate หลอก!) สำหรับเทียบ Benchmark",
  },
];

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
  } = useHybridWs();

  const [caseId, setCaseId] = useState(activeCaseId);
  const [algorithm, setAlgorithm] = useState<"nsga2" | "cmaes" | "bo">("nsga2");
  const [paramSpecs, setParamSpecs] = useState<OptimizerParamSpec[]>([]);
  const [selectedParams, setSelectedParams] = useState<string[]>(["gamma_on", "gamma_off", "dwell_on_s", "M", "Dv", "kQ"]);
  const [popSize, setPopSize] = useState(8);
  const [nGens, setNGens] = useState(5);
  const [tEndS, setTEndS] = useState(4.0);
  const [dtS, setDtS] = useState(0.001);
  const [iMaxLim, setIMaxLim] = useState(1.2);
  const [vMinLim, setVMinLim] = useState(0.9);
  const [zetaLim, setZetaLim] = useState(5.0);
  const [checkSssa, setCheckSssa] = useState(false);

  const [selectedTrial, setSelectedTrial] = useState<OptimizerTrial | null>(null);
  const [launching, setLaunching] = useState(false);
  const [err, setErr] = useState<string | null>(null);
  const [latexOpen, setLatexOpen] = useState(false);

  useEffect(() => {
    setCaseId(activeCaseId);
    setTEndS(activeCaseId === "ieee9_hybrid" ? 3.0 : 8.0);
  }, [activeCaseId]);

  useEffect(() => {
    if (typeof window === "undefined") return;
    const jid = new URLSearchParams(window.location.search).get("job");
    if (jid) setActiveOptimizerJobId(jid);
  }, [setActiveOptimizerJobId]);

  useEffect(() => {
    if (!connected) return;
    request<{ specs: OptimizerParamSpec[] }>("get_optimizer_param_specs")
      .then((res) => setParamSpecs(res.specs ?? []))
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

  const activeTrial = selectedTrial ?? report?.best ?? null;

  const toggleParam = (k: string) => {
    setSelectedParams((prev) => (prev.includes(k) ? prev.filter((x) => x !== k) : [...prev, k]));
  };

  const handleStartOptimizer = async () => {
    if (!connected || selectedParams.length === 0) return;
    setLaunching(true);
    setErr(null);
    setSelectedTrial(null);
    try {
      const res = await request<{ job: BackgroundJob }>("start_optimizer_job", {
        optimizer_request: {
          case_id: caseId,
          algorithm,
          param_keys: selectedParams,
          pop_size: popSize,
          n_generations: nGens,
          t_end_s: tEndS,
          dt_s: dtS,
          check_sssa: checkSssa,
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

  const handleApplyToSimulation = (trial: OptimizerTrial) => {
    if (!trial.sim_override) return;
    setPendingSimOverride({
      sourceLabel: `${report?.algorithm.toUpperCase() ?? "Optimizer"} Trial #${trial.trial_id} (Duty=${trial.gfm_duty_mvas.toFixed(1)} MVA·s)`,
      case_id: trial.sim_override.case_id,
      method: trial.sim_override.method,
      params: trial.sim_override.params,
      events: trial.sim_override.events,
      t_end_s: trial.sim_override.t_end_s,
      dt_s: trial.sim_override.dt_s,
    });
    router.push("/simulation");
  };

  return (
    <div className="space-y-5">
      {/* Algorithm Picker */}
      <div className="grid grid-cols-1 md:grid-cols-3 gap-3">
        {ALGO_CARDS.map((card) => {
          const active = algorithm === card.id;
          return (
            <button
              key={card.id}
              type="button"
              onClick={() => setAlgorithm(card.id)}
              className={`text-left p-4 rounded-xl border transition-all ${
                active
                  ? "bg-[#EFF6FF] border-[#1D4ED8] shadow-sm ring-1 ring-[#93C5FD]"
                  : "bg-white border-[#DCE6F4] hover:border-[#93C5FD]"
              }`}
            >
              <div className="flex items-center justify-between gap-2">
                <span className="text-sm font-bold text-[#0F2557]">{card.name}</span>
                <span
                  className={`px-2 py-0.5 rounded text-[10px] font-bold ${
                    active ? "bg-[#1D4ED8] text-white" : "bg-[#F1F5F9] text-[#475569]"
                  }`}
                >
                  {card.badge}
                </span>
              </div>
              <p className="mt-1.5 text-[11.5px] text-[#475569] leading-relaxed">{card.desc}</p>
            </button>
          );
        })}
      </div>

      {/* Configuration Panel */}
      <div className="card-surface p-4 space-y-4">
        <div className="grid grid-cols-2 sm:grid-cols-4 lg:grid-cols-8 gap-3 items-end">
          <div className="col-span-2">
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">โครงข่าย (Case)</label>
            <select
              value={caseId}
              onChange={(e) => setCaseId(e.target.value)}
              className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white text-xs font-semibold text-[#0F2557]"
            >
              {(catalog?.cases ?? []).map((c) => (
                <option key={c.case_id} value={c.case_id}>
                  {caseDisplayName(c.case_id, c.name)}
                </option>
              ))}
            </select>
          </div>
          <div>
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Pop / Batch</label>
            <input
              type="number"
              min={4}
              max={28}
              value={popSize}
              onChange={(e) => setPopSize(Number(e.target.value) || 8)}
              className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] font-mono text-xs"
            />
          </div>
          <div>
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Generations</label>
            <input
              type="number"
              min={2}
              max={30}
              value={nGens}
              onChange={(e) => setNGens(Number(e.target.value) || 5)}
              className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] font-mono text-xs"
            />
          </div>
          <div>
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">t_end (s)</label>
            <input
              type="number"
              step={0.5}
              value={tEndS}
              onChange={(e) => setTEndS(Number(e.target.value) || 4.0)}
              className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] font-mono text-xs"
            />
          </div>
          <div>
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">I_peak ≤ (pu)</label>
            <input
              type="number"
              step={0.05}
              value={iMaxLim}
              onChange={(e) => setIMaxLim(Number(e.target.value) || 1.2)}
              className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] font-mono text-xs"
            />
          </div>
          <div>
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">V_min ≥ (pu)</label>
            <input
              type="number"
              step={0.01}
              value={vMinLim}
              onChange={(e) => setVMinLim(Number(e.target.value) || 0.9)}
              className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] font-mono text-xs"
            />
          </div>
          <div>
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">ζ_min ≥ (%)</label>
            <input
              type="number"
              step={0.5}
              value={zetaLim}
              onChange={(e) => setZetaLim(Number(e.target.value) || 5.0)}
              className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] font-mono text-xs"
            />
          </div>
        </div>

        {/* Parameter Checklist */}
        <div className="pt-3 border-t border-[#E2E8F0] space-y-2">
          <div className="flex flex-wrap items-center justify-between gap-2">
            <span className="text-xs font-bold text-[#0F2557] inline-flex items-center gap-1.5">
              <Sliders className="w-3.5 h-3.5 text-[#1D4ED8]" />
              พารามิเตอร์ที่ต้องการจูนบน DAE จริง ({selectedParams.length} ตัวแปร):
            </span>
            <div className="flex flex-wrap items-center gap-3">
              <label className="inline-flex items-center gap-1.5 text-xs text-[#334155] cursor-pointer">
                <input
                  type="checkbox"
                  checked={checkSssa}
                  onChange={(e) => setCheckSssa(e.target.checked)}
                  className="accent-[#1D4ED8]"
                />
                ตรวจ SSSA (ζ_min ≥ {zetaLim}%) ทุก Candidate
              </label>
              <span className="px-2.5 py-1 rounded bg-[#EFF6FF] border border-[#BFDBFE] font-mono text-[11px] font-semibold text-[#1D4ED8] inline-flex items-center gap-1">
                <Cpu className="w-3 h-3" /> {cpuCount} Threads Parallel
              </span>
              <button
                type="button"
                disabled={!connected || launching || activeJob?.status === "running" || selectedParams.length === 0}
                onClick={handleStartOptimizer}
                className="h-9 px-4 rounded-lg bg-[#1D4ED8] hover:bg-[#1E40AF] disabled:opacity-50 text-white text-xs font-bold inline-flex items-center gap-1.5"
              >
                <Play className="w-3.5 h-3.5" />
                {activeJob?.status === "running" ? `กำลังจูน ${activeJob.pct.toFixed(0)}%` : `เริ่มจูน (${algorithm.toUpperCase()})`}
              </button>
              <button
                type="button"
                disabled={!report}
                onClick={() => setLatexOpen(true)}
                className="h-9 px-3 rounded-lg border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-xs font-semibold text-[#0F2557] inline-flex items-center gap-1.5 disabled:opacity-40"
              >
                <FileCode2 className="w-3.5 h-3.5 text-[#1D4ED8]" /> LaTeX
              </button>
            </div>
          </div>

          <div className="flex flex-wrap gap-1.5">
            {paramSpecs.map((sp) => {
              const on = selectedParams.includes(sp.key);
              return (
                <button
                  key={sp.key}
                  type="button"
                  onClick={() => toggleParam(sp.key)}
                  className={`px-2.5 py-1 rounded-lg border text-[11px] font-medium transition-colors ${
                    on
                      ? sp.group === "policy"
                        ? "bg-[#EFF6FF] border-[#1D4ED8] text-[#1E40AF] font-semibold"
                        : "bg-[#ECFDF5] border-[#16A34A] text-[#166534] font-semibold"
                      : "bg-white border-[#E2E8F0] text-[#64748B] hover:border-[#CBD5E1]"
                  }`}
                >
                  {sp.label} [{sp.min}–{sp.max}]
                </button>
              );
            })}
          </div>
        </div>
      </div>

      {/* Live Progress */}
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

      {/* Results Dashboard */}
      {report && (
        <div className="space-y-5">
          {/* Selected Trial Transfer Banner */}
          {activeTrial && (
            <div className="card-surface p-4 border-l-4 border-l-[#1D4ED8] flex flex-wrap items-center justify-between gap-4">
              <div className="space-y-1">
                <div className="flex items-center gap-2 text-xs font-bold text-[#0F2557]">
                  <Sparkles className="w-4 h-4 text-[#1D4ED8]" />
                  ชุดพารามิเตอร์ที่เลือก: Trial #{activeTrial.trial_id}
                  <span
                    className={`px-2 py-0.5 rounded text-[10px] font-bold ${
                      activeTrial.feasible ? "bg-[#DCFCE7] text-[#166534]" : "bg-[#FEE2E2] text-[#991B1B]"
                    }`}
                  >
                    {activeTrial.feasible ? "FEASIBLE (ผ่านทุกเงื่อนไข)" : `CV = ${activeTrial.cv.toFixed(4)}`}
                  </span>
                </div>
                <div className="flex flex-wrap gap-2 text-[11px] font-mono text-[#334155]">
                  {Object.entries(activeTrial.params).map(([k, v]) => (
                    <span key={k} className="px-2 py-0.5 rounded bg-[#F8FAFC] border border-[#DCE6F4]">
                      {k} = <strong className="text-[#1D4ED8]">{v.toFixed(3)}</strong>
                    </span>
                  ))}
                </div>
              </div>
              <button
                type="button"
                onClick={() => handleApplyToSimulation(activeTrial)}
                className="h-10 px-4 rounded-lg bg-[#16A34A] hover:bg-[#15803D] text-white text-xs font-bold inline-flex items-center gap-2 shadow-sm shrink-0"
              >
                <CheckCircle2 className="w-4 h-4" />
                นำพารามิเตอร์นี้ไปจำลองจริงใน /simulation
                <ArrowRight className="w-4 h-4" />
              </button>
            </div>
          )}

          {/* Plots Row */}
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

              {/* Before vs After KPI Table */}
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
          case_id: caseId,
          baseline: report?.baseline ?? {},
          best: activeTrial ?? report?.best ?? {},
        }}
        filename={`optimizer_${algorithm}_${caseId}.tex`}
      />
    </div>
  );
}
