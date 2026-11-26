"use client";

import React, { useEffect, useMemo, useState } from "react";
import { useRouter } from "next/navigation";
import { ArrowRight, Cpu, FileCode2, Play, ShieldAlert } from "lucide-react";
import { PaperTopologyView } from "@/components/topology/PaperTopologyView";
import { LatexExportModal } from "@/components/ui/LatexExportModal";
import { SimulationProgressPanel } from "@/components/ui/SimulationProgressPanel";
import { caseDisplayName } from "@/lib/display-names";
import type { BackgroundJob, ContingencyItem, ContingencyReport, TopologyGraph } from "@/lib/types";
import { useHybridWs } from "@/lib/ws-client";

export default function ContingencyScannerPage() {
  const router = useRouter();
  const {
    connected,
    catalog,
    cpuCount,
    activeCaseId,
    request,
    jobs,
    activeContingencyJobId,
    setActiveContingencyJobId,
    setPendingSimOverride,
    telemetryVersion,
    getJobLiveReport,
    fetchJobDetail,
    controlJob,
  } = useHybridWs();

  const [caseId, setCaseId] = useState(activeCaseId);
  const [topology, setTopology] = useState<TopologyGraph | null>(null);
  const [scanSg, setScanSg] = useState(true);
  const [scanLines, setScanLines] = useState(true);
  const [scanCct, setScanCct] = useState(true);
  const [compareFixed, setCompareFixed] = useState(true);
  const [tEndS, setTEndS] = useState(4.0);
  const [maxLines, setMaxLines] = useState(12);
  const [maxBuses, setMaxBuses] = useState(10);
  const [launching, setLaunching] = useState(false);
  const [err, setErr] = useState<string | null>(null);
  const [latexOpen, setLatexOpen] = useState(false);

  useEffect(() => {
    setCaseId(activeCaseId);
    setTEndS(activeCaseId === "ieee9_hybrid" ? 2.5 : 4.5);
  }, [activeCaseId]);

  useEffect(() => {
    if (typeof window === "undefined") return;
    const jid = new URLSearchParams(window.location.search).get("job");
    if (jid) setActiveContingencyJobId(jid);
  }, [setActiveContingencyJobId]);

  useEffect(() => {
    if (!connected || !caseId) return;
    let alive = true;
    request<{ topology: TopologyGraph }>("get_topology", { case_id: caseId })
      .then((res) => {
        if (alive) setTopology(res.topology);
      })
      .catch(() => {
        if (alive) setTopology(null);
      });
    return () => {
      alive = false;
    };
  }, [connected, caseId, request]);

  const contJobs = useMemo(() => jobs.filter((j) => j.kind === "contingency"), [jobs]);
  const activeJob: BackgroundJob | null = useMemo(() => {
    if (activeContingencyJobId) return contJobs.find((j) => j.job_id === activeContingencyJobId) ?? null;
    return contJobs[0] ?? null;
  }, [contJobs, activeContingencyJobId]);

  useEffect(() => {
    if (!connected || !activeJob) return;
    fetchJobDetail(activeJob.job_id).catch(() => {});
  }, [connected, activeJob?.job_id, fetchJobDetail]); // eslint-disable-line react-hooks/exhaustive-deps

  const report = useMemo<ContingencyReport | null>(() => {
    void telemetryVersion;
    if (!activeJob) return null;
    return (
      getJobLiveReport<ContingencyReport>(activeJob.job_id) ??
      ((activeJob.result?.report as ContingencyReport | undefined) ?? null)
    );
  }, [activeJob, getJobLiveReport, telemetryVersion]);

  const handleStartScan = async () => {
    if (!connected) return;
    setLaunching(true);
    setErr(null);
    try {
      const res = await request<{ job: BackgroundJob }>("start_contingency_job", {
        contingency_request: {
          case_id: caseId,
          scan_sg_trips: scanSg,
          scan_line_outages: scanLines,
          scan_bus_cct: scanCct,
          compare_fixed: compareFixed,
          t_fault_s: 0.4,
          t_end_s: tEndS,
          dt_s: 0.001,
          cct_min_s: 0.02,
          cct_max_s: 0.34,
          cct_iters: 4,
          max_lines: maxLines,
          max_buses: maxBuses,
        },
      });
      setActiveContingencyJobId(res.job.job_id);
    } catch (e) {
      setErr(e instanceof Error ? e.message : String(e));
    } finally {
      setLaunching(false);
    }
  };

  const handleJumpToSim = (item: ContingencyItem) => {
    setPendingSimOverride({
      sourceLabel: `Contingency: ${item.label}`,
      case_id: report?.case_id ?? caseId,
      events: item.sim_events,
      t_end_s: Math.max(10.0, tEndS),
      dt_s: 0.001,
    });
    router.push("/simulation");
  };

  const badgeClass = (st: string) => {
    if (st === "PASS") return "bg-[#DCFCE7] text-[#166534]";
    if (st === "MARGINAL") return "bg-[#FEF3C7] text-[#92400E]";
    if (st === "FAIL") return "bg-[#FEE2E2] text-[#991B1B]";
    return "bg-[#F1F5F9] text-[#64748B]";
  };

  return (
    <div className="space-y-5">
      {/* Scanner Controls */}
      <div className="card-surface p-4 space-y-3">
        <div className="grid grid-cols-1 md:grid-cols-12 gap-3 items-end">
          <div className="md:col-span-3">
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
          <div className="md:col-span-1">
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">t_end (s)</label>
            <input
              type="number"
              step={0.5}
              value={tEndS}
              onChange={(e) => setTEndS(Number(e.target.value) || 4.0)}
              className="w-full h-9 px-2 rounded-lg border border-[#CBD5E1] font-mono text-xs"
            />
          </div>
          <div className="md:col-span-1">
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Max Lines</label>
            <input
              type="number"
              min={0}
              value={maxLines}
              onChange={(e) => setMaxLines(Number(e.target.value))}
              className="w-full h-9 px-2 rounded-lg border border-[#CBD5E1] font-mono text-xs"
            />
          </div>
          <div className="md:col-span-1">
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Max Buses</label>
            <input
              type="number"
              min={0}
              value={maxBuses}
              onChange={(e) => setMaxBuses(Number(e.target.value))}
              className="w-full h-9 px-2 rounded-lg border border-[#CBD5E1] font-mono text-xs"
            />
          </div>

          <div className="md:col-span-6 flex flex-wrap items-center justify-end gap-2">
            <span className="h-9 px-2.5 rounded-lg bg-[#EFF6FF] border border-[#BFDBFE] font-mono text-[11px] font-semibold text-[#1D4ED8] inline-flex items-center gap-1">
              <Cpu className="w-3.5 h-3.5" /> {cpuCount} Threads
            </span>
            <button
              type="button"
              disabled={!connected || launching || activeJob?.status === "running"}
              onClick={handleStartScan}
              className="h-9 px-4 rounded-lg bg-[#DC2626] hover:bg-[#B91C1C] disabled:opacity-50 text-white text-xs font-bold inline-flex items-center gap-1.5"
            >
              <Play className="w-3.5 h-3.5" />
              {activeJob?.status === "running" ? `กำลังสแกน ${activeJob.pct.toFixed(0)}%` : "เริ่มสแกน N-1 & CCT"}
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

        <div className="pt-2 border-t border-[#E2E8F0] flex flex-wrap items-center gap-4 text-xs text-[#334155]">
          <label className="inline-flex items-center gap-1.5 cursor-pointer font-medium">
            <input type="checkbox" checked={scanSg} onChange={(e) => setScanSg(e.target.checked)} className="accent-[#1D4ED8]" />
            ทุก SG Trip (N-1 Generator)
          </label>
          <label className="inline-flex items-center gap-1.5 cursor-pointer font-medium">
            <input type="checkbox" checked={scanLines} onChange={(e) => setScanLines(e.target.checked)} className="accent-[#1D4ED8]" />
            สายส่ง N-1 (อัตโนมัติข้าม Radial/Islanding)
          </label>
          <label className="inline-flex items-center gap-1.5 cursor-pointer font-medium">
            <input type="checkbox" checked={scanCct} onChange={(e) => setScanCct(e.target.checked)} className="accent-[#1D4ED8]" />
            หา Critical Clearing Time (CCT) รายบัส
          </label>
          <label className="inline-flex items-center gap-1.5 cursor-pointer font-medium text-[#1D4ED8]">
            <input
              type="checkbox"
              checked={compareFixed}
              onChange={(e) => setCompareFixed(e.target.checked)}
              className="accent-[#1D4ED8]"
            />
            เปรียบเทียบ Adaptive vs. Fixed-GFL
          </label>
        </div>
      </div>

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

      {/* Summary KPI Cards */}
      {report && (
        <div className="grid grid-cols-2 sm:grid-cols-5 gap-3">
          <div className="card-surface p-3">
            <div className="text-[11px] text-[#64748B]">Adaptive Survival Rate</div>
            <div className="text-xl font-bold font-mono text-[#16A34A]">
              {report.summary.adaptive_survival_pct.toFixed(1)}%
            </div>
            <div className="text-[11px] text-[#64748B]">
              {report.summary.adaptive_pass}/{report.summary.total_contingencies} รอดชีวิต
            </div>
          </div>
          <div className="card-surface p-3">
            <div className="text-[11px] text-[#64748B]">Fixed-GFL Survival Rate</div>
            <div className="text-xl font-bold font-mono text-[#DC2626]">
              {report.summary.fixed_survival_pct !== null && report.summary.fixed_survival_pct !== undefined
                ? `${report.summary.fixed_survival_pct.toFixed(1)}%`
                : "--"}
            </div>
            <div className="text-[11px] text-[#64748B]">
              {report.summary.fixed_pass !== null && report.summary.fixed_pass !== undefined
                ? `${report.summary.fixed_pass}/${report.summary.total_contingencies} รอดชีวิต`
                : "ไม่ได้เปิดเทียบ"}
            </div>
          </div>
          <div className="card-surface p-3">
            <div className="text-[11px] text-[#64748B]">Mean CCT (Adaptive)</div>
            <div className="text-xl font-bold font-mono text-[#1D4ED8]">
              {report.summary.avg_cct_adaptive_s ? `${(report.summary.avg_cct_adaptive_s * 1000).toFixed(0)} ms` : "--"}
            </div>
          </div>
          <div className="card-surface p-3">
            <div className="text-[11px] text-[#64748B]">Mean CCT (Fixed-GFL)</div>
            <div className="text-xl font-bold font-mono text-[#475569]">
              {report.summary.avg_cct_fixed_s ? `${(report.summary.avg_cct_fixed_s * 1000).toFixed(0)} ms` : "--"}
            </div>
          </div>
          <div className="card-surface p-3">
            <div className="text-[11px] text-[#64748B]">จุดเปราะบางที่สุด (Worst Case)</div>
            <div className="text-sm font-bold text-[#DC2626] truncate mt-1 flex items-center gap-1">
              <ShieldAlert className="w-4 h-4 shrink-0" />
              {report.summary.worst_case?.label ?? "--"}
            </div>
          </div>
        </div>
      )}

      {/* SLD Risk Heatmap */}
      {topology && (
        <PaperTopologyView
          topology={topology}
          defaultHeatmap={report ? "risk" : "off"}
          busRiskMap={report?.bus_risk_map ?? null}
          branchRiskMap={report?.branch_risk_map ?? null}
          defaultPowerFlowArrows={false}
          exportName={`contingency_risk_${caseId}`}
        />
      )}

      {/* Vulnerability Table */}
      {report && report.items.length > 0 && (
        <div className="card-surface overflow-hidden">
          <div className="px-4 py-3 border-b border-[#DCE6F4] flex items-center justify-between">
            <h2 className="text-sm font-bold text-[#0F2557]">
              ตารางสรุปจุดเปราะบาง N-1 &amp; CCT (เรียงจากความเสี่ยงสูงสุด)
            </h2>
            <span className="text-xs text-[#64748B]">
              ข้ามสายส่ง Radial/Islanding {report.summary.n_skipped_islanding} เส้น · ใช้เวลา {report.elapsed_s}s
            </span>
          </div>
          <div className="overflow-x-auto">
            <table className="w-full text-xs">
              <thead className="bg-[#F8FAFC] text-[#475569] border-b border-[#E2E8F0]">
                <tr>
                  <th className="py-2 px-3 text-left font-semibold">Contingency</th>
                  <th className="py-2 px-2 text-center font-semibold">Type</th>
                  <th className="py-2 px-2 text-center font-semibold">Adaptive</th>
                  <th className="py-2 px-2 text-center font-semibold">Fixed-GFL</th>
                  <th className="py-2 px-2 text-right font-semibold">Adap. V_min</th>
                  <th className="py-2 px-2 text-right font-semibold">Adap. |Δf|</th>
                  <th className="py-2 px-2 text-right font-semibold">CCT (Adap / Fix)</th>
                  <th className="py-2 px-3 text-right font-semibold">Action</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-[#F1F5F9] font-mono">
                {report.items.map((it) => (
                  <tr key={it.id} className="hover:bg-[#F8FAFC]">
                    <td className="py-2 px-3 font-sans font-semibold text-[#0F2557]">{it.label}</td>
                    <td className="py-2 px-2 text-center text-[11px] text-[#64748B]">{it.kind}</td>
                    <td className="py-2 px-2 text-center">
                      <span className={`px-1.5 py-0.5 rounded text-[10px] font-bold ${badgeClass(it.adaptive_status)}`}>
                        {it.adaptive_status}
                      </span>
                    </td>
                    <td className="py-2 px-2 text-center">
                      <span className={`px-1.5 py-0.5 rounded text-[10px] font-bold ${badgeClass(it.fixed_status)}`}>
                        {it.fixed_status}
                      </span>
                    </td>
                    <td className="py-2 px-2 text-right">
                      {it.adaptive_v_min_pu !== null && it.adaptive_v_min_pu !== undefined
                        ? it.adaptive_v_min_pu.toFixed(4)
                        : "--"}
                    </td>
                    <td className="py-2 px-2 text-right">
                      {it.adaptive_max_df_hz !== null && it.adaptive_max_df_hz !== undefined
                        ? `${it.adaptive_max_df_hz.toFixed(3)} Hz`
                        : "--"}
                    </td>
                    <td className="py-2 px-2 text-right">
                      {it.kind === "bus_cct"
                        ? `${it.cct_adaptive_s ? (it.cct_adaptive_s * 1000).toFixed(0) : "--"} / ${
                            it.cct_fixed_s ? (it.cct_fixed_s * 1000).toFixed(0) : "--"
                          } ms`
                        : "--"}
                    </td>
                    <td className="py-2 px-3 text-right">
                      <button
                        type="button"
                        onClick={() => handleJumpToSim(it)}
                        className="px-2 py-1 rounded bg-[#EFF6FF] hover:bg-[#DBEAFE] border border-[#BFDBFE] text-[#1D4ED8] font-sans text-[11px] font-semibold inline-flex items-center gap-1"
                      >
                        จำลอง <ArrowRight className="w-3 h-3" />
                      </button>
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        </div>
      )}

      <LatexExportModal
        open={latexOpen}
        onClose={() => setLatexOpen(false)}
        kind="contingency"
        payload={{ case_id: caseId, items: report?.items ?? [] }}
        filename={`contingency_${caseId}.tex`}
      />
    </div>
  );
}
