"use client";

import React, { useEffect, useMemo, useState } from "react";
import { Activity, FileCode2, Play, Radar, Sliders } from "lucide-react";
import { EigenvalueMapChart } from "@/components/plots/EigenvalueMapChart";
import { ModeShapeCompass } from "@/components/plots/ModeShapeCompass";
import { ParticipationBarChart } from "@/components/plots/ParticipationBarChart";
import { LatexExportModal } from "@/components/ui/LatexExportModal";
import { SimulationProgressPanel } from "@/components/ui/SimulationProgressPanel";
import { caseDisplayName } from "@/lib/display-names";
import type { BackgroundJob, RootLocusReport, SssaModalMode, SssaModalReport, TopologyGraph } from "@/lib/types";
import { useHybridWs } from "@/lib/ws-client";

export default function SssaLabPage() {
  const {
    connected,
    catalog,
    cpuCount,
    activeCaseId,
    request,
    jobs,
    activeSssaJobId,
    setActiveSssaJobId,
    telemetryVersion,
    getJobLiveReport,
    fetchJobDetail,
    controlJob,
  } = useHybridWs();

  const [caseId, setCaseId] = useState(activeCaseId);
  const [topology, setTopology] = useState<TopologyGraph | null>(null);
  const [gfmIndices, setGfmIndices] = useState<number[]>([0]);
  const [kzVal, setKzVal] = useState(1.0);
  const [tripSgIdx, setTripSgIdx] = useState<number>(-1);
  const [zetaTarget, setZetaTarget] = useState(5.0);
  const [sweepParam, setSweepParam] = useState<"k_z" | "gfm_count">("k_z");

  const [modalReport, setModalReport] = useState<SssaModalReport | null>(null);
  const [selectedMode, setSelectedMode] = useState<SssaModalMode | null>(null);
  const [loadingModal, setLoadingModal] = useState(false);
  const [err, setErr] = useState<string | null>(null);
  const [activeSliderIdx, setActiveSliderIdx] = useState<number | null>(null);
  const [latexOpen, setLatexOpen] = useState(false);

  useEffect(() => {
    setCaseId(activeCaseId);
  }, [activeCaseId]);

  useEffect(() => {
    if (typeof window === "undefined") return;
    const jid = new URLSearchParams(window.location.search).get("job");
    if (jid) setActiveSssaJobId(jid);
  }, [setActiveSssaJobId]);

  // Load topology & default GFM selection whenever caseId changes
  useEffect(() => {
    if (!connected || !caseId) return;
    let alive = true;
    request<{ topology: TopologyGraph }>("get_topology", { case_id: caseId })
      .then((res) => {
        if (!alive) return;
        setTopology(res.topology);
        const initGfm = res.topology.ibrs
          .filter((r) => r.initial_mode === "GFM")
          .map((r) => r.index);
        setGfmIndices(initGfm.length > 0 ? initGfm : res.topology.ibrs.length > 0 ? [0] : []);
        setTripSgIdx(-1);
      })
      .catch(() => {
        if (alive) setTopology(null);
      });
    return () => {
      alive = false;
    };
  }, [connected, caseId, request]);

  const handleRunModal = async (overrideGfm?: number[], overrideKz?: number) => {
    if (!connected || !caseId) return;
    setLoadingModal(true);
    setErr(null);
    try {
      const res = await request<{ report: SssaModalReport }>("run_sssa_modal", {
        case_id: caseId,
        gfm_indices: overrideGfm ?? gfmIndices,
        k_z: overrideKz ?? kzVal,
        trip_sg_index: tripSgIdx >= 0 ? tripSgIdx : null,
        solve_equil: true,
        zeta_target_pct: zetaTarget,
      });
      setModalReport(res.report);
      if (res.report.valid) {
        setSelectedMode(res.report.critical_mode ?? res.report.modes[0] ?? null);
      } else {
        setErr(res.report.error ?? "State matrix linearization failed.");
      }
    } catch (e) {
      setErr(e instanceof Error ? e.message : String(e));
    } finally {
      setLoadingModal(false);
    }
  };

  // Auto-run initial modal analysis when topology finishes loading
  useEffect(() => {
    if (connected && topology && topology.case_id === caseId) {
      handleRunModal();
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [connected, topology?.case_id]);

  // Active Root-Locus sweep background job
  const sssaJobs = useMemo(() => jobs.filter((j) => j.kind === "sssa_sweep"), [jobs]);
  const activeJob: BackgroundJob | null = useMemo(() => {
    if (activeSssaJobId) return sssaJobs.find((j) => j.job_id === activeSssaJobId) ?? null;
    return sssaJobs[0] ?? null;
  }, [sssaJobs, activeSssaJobId]);

  useEffect(() => {
    if (!connected || !activeJob) return;
    fetchJobDetail(activeJob.job_id).catch(() => {});
  }, [connected, activeJob?.job_id, fetchJobDetail]); // eslint-disable-line react-hooks/exhaustive-deps

  const sweepReport = useMemo<RootLocusReport | null>(() => {
    void telemetryVersion;
    if (!activeJob) return null;
    return (
      getJobLiveReport<RootLocusReport>(activeJob.job_id) ??
      ((activeJob.result?.report as RootLocusReport | undefined) ?? null)
    );
  }, [activeJob, getJobLiveReport, telemetryVersion]);

  const handleStartSweep = async () => {
    if (!connected || !caseId) return;
    setErr(null);
    setActiveSliderIdx(null);
    try {
      const res = await request<{ job: BackgroundJob }>("start_sssa_sweep_job", {
        sssa_request: {
          case_id: caseId,
          sweep_param: sweepParam,
          gfm_indices: gfmIndices,
          k_z: kzVal,
          trip_sg_index: tripSgIdx >= 0 ? tripSgIdx : null,
          zeta_target_pct: zetaTarget,
          k_z_values: [0.65, 0.8, 1.0, 1.2, 1.4, 1.6, 1.85, 2.1],
        },
      });
      setActiveSssaJobId(res.job.job_id);
    } catch (e) {
      setErr(e instanceof Error ? e.message : String(e));
    }
  };

  const toggleIbrGfm = (idx: number) => {
    setErr(null);
    setGfmIndices((prev) => (prev.includes(idx) ? prev.filter((x) => x !== idx) : [...prev, idx].sort((a, b) => a - b)));
  };

  const oscillatoryModes = useMemo(
    () => (modalReport?.modes ?? []).filter((m) => !m.is_lower_conj),
    [modalReport]
  );

  const sliderStep =
    sweepReport && activeSliderIdx !== null && sweepReport.steps[activeSliderIdx]
      ? sweepReport.steps[activeSliderIdx]
      : null;

  return (
    <div className="space-y-5">
      {/* Control Panel */}
      <div className="card-surface p-4 space-y-4">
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

          <div className="md:col-span-3">
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">
              ความอ่อนแอของกริด k<sub>z</sub> = <strong className="font-mono text-[#1D4ED8]">{kzVal.toFixed(2)}×</strong>
            </label>
            <input
              type="range"
              min={0.6}
              max={2.2}
              step={0.05}
              value={kzVal}
              onChange={(e) => setKzVal(Number(e.target.value))}
              className="w-full accent-[#1D4ED8]"
            />
          </div>

          <div className="md:col-span-2">
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">เงื่อนไข SG Trip (N-1)</label>
            <select
              value={tripSgIdx}
              onChange={(e) => {
                setErr(null);
                setTripSgIdx(Number(e.target.value));
              }}
              className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white text-xs text-[#0F2557]"
            >
              <option value={-1}>ปกติ (All SG Online)</option>
              {(topology?.sgs ?? []).map((sg) => (
                <option key={sg.id} value={sg.index}>
                  Trip {sg.id} (Bus {sg.bus})
                </option>
              ))}
            </select>
          </div>

          <div className="md:col-span-4 flex flex-wrap items-center justify-end gap-2">
            <button
              type="button"
              disabled={!connected || loadingModal}
              onClick={() => handleRunModal()}
              className="h-9 px-3.5 rounded-lg bg-[#1D4ED8] hover:bg-[#1E40AF] disabled:opacity-50 text-white text-xs font-bold inline-flex items-center gap-1.5"
            >
              <Radar className="w-3.5 h-3.5" />
              {loadingModal ? "กำลังคำนวณ..." : "วิเคราะห์ Eigenvalues"}
            </button>

            <div className="inline-flex items-center rounded-lg border border-[#BFDBFE] bg-[#EFF6FF] overflow-hidden">
              <select
                value={sweepParam}
                onChange={(e) => setSweepParam(e.target.value as "k_z" | "gfm_count")}
                className="h-9 px-2 bg-transparent text-xs font-semibold text-[#1E40AF] focus:outline-none"
              >
                <option value="k_z">Sweep k_z</option>
                <option value="gfm_count">Sweep GFM Count</option>
              </select>
              <button
                type="button"
                disabled={!connected || activeJob?.status === "running"}
                onClick={handleStartSweep}
                className="h-9 px-3 bg-[#0F2557] hover:bg-[#1E3A8A] text-white text-xs font-bold inline-flex items-center gap-1"
              >
                <Play className="w-3 h-3" /> Root-Locus ({cpuCount}T)
              </button>
            </div>

            <button
              type="button"
              disabled={!modalReport?.valid}
              onClick={() => setLatexOpen(true)}
              className="h-9 px-3 rounded-lg border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-xs font-semibold text-[#0F2557] inline-flex items-center gap-1.5 disabled:opacity-40"
            >
              <FileCode2 className="w-3.5 h-3.5 text-[#1D4ED8]" /> LaTeX
            </button>
          </div>
        </div>

        {/* Interactive IBR Mode Selector */}
        {topology && topology.ibrs.length > 0 && (
          <div className="pt-2.5 border-t border-[#E2E8F0] flex flex-wrap items-center gap-2 text-xs">
            <span className="font-semibold text-[#475569] inline-flex items-center gap-1">
              <Sliders className="w-3.5 h-3.5 text-[#1D4ED8]" /> โหมด IBR ({gfmIndices.length}/{topology.ibrs.length} GFM):
            </span>
            {topology.ibrs.map((ibr) => {
              const isGfm = gfmIndices.includes(ibr.index);
              return (
                <button
                  key={ibr.id}
                  type="button"
                  onClick={() => toggleIbrGfm(ibr.index)}
                  className={`px-2.5 py-1 rounded-md border font-mono text-[11px] font-semibold transition-colors ${
                    isGfm
                      ? "bg-[#1D4ED8] border-[#1D4ED8] text-white"
                      : "bg-white border-[#CBD5E1] text-[#475569] hover:border-[#93C5FD]"
                  }`}
                >
                  {ibr.id}: {isGfm ? "GFM" : "GFL"}
                </button>
              );
            })}
            <button
              type="button"
              onClick={() => setGfmIndices(topology.ibrs.map((r) => r.index))}
              className="text-[11px] font-semibold text-[#1D4ED8] hover:underline ml-2"
            >
              All GFM
            </button>
            <button
              type="button"
              onClick={() => setGfmIndices([])}
              className="text-[11px] font-semibold text-[#64748B] hover:underline"
            >
              All GFL
            </button>
            <div className="ml-auto flex items-center gap-1.5">
              <span className="text-[11px] text-[#64748B]">ζ_target (%):</span>
              <input
                type="number"
                step={0.5}
                value={zetaTarget}
                onChange={(e) => setZetaTarget(Number(e.target.value) || 5.0)}
                className="w-16 h-7 px-2 rounded border border-[#CBD5E1] font-mono text-xs"
              />
            </div>
          </div>
        )}
      </div>

      {/* Live Root-Locus Sweep Progress */}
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

      {/* KPI Strip */}
      {modalReport?.valid && (
        <div className="grid grid-cols-2 sm:grid-cols-3 lg:grid-cols-6 gap-3">
          <div className="card-surface p-3">
            <div className="text-[11px] text-[#64748B]">สถานะ Small-Signal</div>
            <div className={`text-base font-bold ${modalReport.passed ? "text-[#16A34A]" : "text-[#DC2626]"}`}>
              {modalReport.passed ? "STABLE PASS" : "MARGINAL / FAIL"}
            </div>
          </div>
          <div className="card-surface p-3">
            <div className="text-[11px] text-[#64748B]">Min Damping (ζ_min)</div>
            <div className="text-base font-bold font-mono text-[#0F2557]">
              {modalReport.zeta_min_pct?.toFixed(3)}%
            </div>
          </div>
          <div className="card-surface p-3">
            <div className="text-[11px] text-[#64748B]">Rightmost Pole (σ_max)</div>
            <div className="text-base font-bold font-mono text-[#0F2557]">
              {modalReport.re_max?.toFixed(4)} 1/s
            </div>
          </div>
          <div className="card-surface p-3">
            <div className="text-[11px] text-[#64748B]">Equilibrium Freq (f_ss)</div>
            <div className="text-base font-bold font-mono text-[#1E3A8A]">
              {(modalReport.f_equil_hz ?? modalReport.f_base_hz ?? 60).toFixed(3)} Hz
            </div>
            {modalReport.df_equil_hz !== undefined && Math.abs(modalReport.df_equil_hz) > 1e-4 && (
              <div className="text-[10px] font-mono text-[#64748B]">
                Δf_ss = {modalReport.df_equil_hz >= 0 ? "+" : ""}
                {modalReport.df_equil_hz.toFixed(4)} Hz
              </div>
            )}
          </div>
          <div className="card-surface p-3">
            <div className="text-[11px] text-[#64748B]">Active DAE States</div>
            <div className="text-base font-bold font-mono text-[#1D4ED8]">
              {modalReport.nx_active} states
            </div>
          </div>
          <div className="card-surface p-3">
            <div className="text-[11px] text-[#64748B]">Critical Dominant Unit</div>
            <div className="text-base font-bold font-mono text-[#DC2626] truncate">
              {modalReport.critical_mode?.dominant_device ?? "--"}
            </div>
          </div>
        </div>
      )}

      {/* Interactive Root-Locus Sweep Slider */}
      {sweepReport && sweepReport.steps.length > 0 && (
        <div className="card-surface p-3.5 flex flex-wrap items-center gap-4">
          <div className="flex items-center gap-2 text-xs font-bold text-[#0F2557]">
            <Activity className="w-4 h-4 text-[#1D4ED8]" />
            Root-Locus Slider ({sweepReport.sweep_param === "k_z" ? "Grid Impedance k_z" : "GFM Count"}):
          </div>
          <input
            type="range"
            min={0}
            max={sweepReport.steps.length - 1}
            step={1}
            value={activeSliderIdx ?? 0}
            onChange={(e) => setActiveSliderIdx(Number(e.target.value))}
            className="flex-1 min-w-[180px] accent-[#1D4ED8]"
          />
          <button
            type="button"
            onClick={() => setActiveSliderIdx(null)}
            className="px-2.5 py-1 rounded border border-[#CBD5E1] bg-white text-[11px] font-semibold text-[#475569]"
          >
            แสดงทุกจุดพร้อมกัน
          </button>
          {sliderStep && (
            <div className="text-xs font-mono text-[#1E3A8A] bg-[#EFF6FF] border border-[#BFDBFE] px-3 py-1 rounded-lg">
              {sliderStep.label} · ζ_min = <strong>{sliderStep.zeta_min_pct?.toFixed(2) ?? "--"}%</strong> · σ_max ={" "}
              {sliderStep.re_max?.toFixed(4) ?? "--"}
            </div>
          )}
        </div>
      )}

      {/* Main Visualization Grid */}
      {modalReport?.valid && (
        <div className="grid grid-cols-1 xl:grid-cols-12 gap-5 items-start">
          <div className="xl:col-span-7">
            <EigenvalueMapChart
              modes={modalReport.modes}
              selectedModeId={selectedMode?.id ?? null}
              onSelectMode={(m) => setSelectedMode(m)}
              zetaTargetPct={zetaTarget}
              rootLocusSteps={sweepReport?.steps}
              activeStepIdx={activeSliderIdx}
            />
          </div>
          <div className="xl:col-span-5 space-y-4">
            <ParticipationBarChart mode={selectedMode} />
            <ModeShapeCompass mode={selectedMode} />
          </div>
        </div>
      )}

      {/* Critical Modes Table */}
      {oscillatoryModes.length > 0 && (
        <div className="card-surface overflow-hidden">
          <div className="px-4 py-3 border-b border-[#DCE6F4] flex items-center justify-between">
            <h2 className="text-sm font-bold text-[#0F2557]">
              ตารางโหมดเสถียรภาพเรียงตาม Damping Ratio ต่ำสุด (คลิกแถวเพื่อดู PF &amp; Compass)
            </h2>
            <span className="text-xs text-[#64748B]">ทั้งหมด {oscillatoryModes.length} โหมดหลัก</span>
          </div>
          <div className="overflow-x-auto max-h-72 overflow-y-auto">
            <table className="w-full text-xs">
              <thead className="bg-[#F8FAFC] text-[#475569] border-b border-[#E2E8F0] sticky top-0">
                <tr>
                  <th className="py-2 px-3 text-left font-semibold">#</th>
                  <th className="py-2 px-3 text-right font-semibold">σ (1/s)</th>
                  <th className="py-2 px-3 text-right font-semibold">f_osc (Hz)</th>
                  <th className="py-2 px-3 text-right font-semibold">ζ (%)</th>
                  <th className="py-2 px-3 text-left font-semibold">Dominant Unit</th>
                  <th className="py-2 px-3 text-left font-semibold">Top Participating State (PF)</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-[#F1F5F9] font-mono">
                {oscillatoryModes.slice(0, 25).map((m, idx) => {
                  const isSel = selectedMode?.id === m.id;
                  const topS = m.top_states[0];
                  return (
                    <tr
                      key={m.id}
                      onClick={() => setSelectedMode(m)}
                      className={`cursor-pointer ${isSel ? "bg-[#EFF6FF]" : "hover:bg-[#F8FAFC]"}`}
                    >
                      <td className="py-2 px-3 text-[#64748B]">{idx + 1}</td>
                      <td className={`py-2 px-3 text-right font-semibold ${m.sigma > 0 ? "text-[#DC2626]" : "text-[#0F2557]"}`}>
                        {m.sigma.toFixed(4)}
                      </td>
                      <td className="py-2 px-3 text-right">{m.f_hz.toFixed(4)}</td>
                      <td className="py-2 px-3 text-right">
                        <span
                          className={`px-1.5 py-0.5 rounded font-bold ${
                            m.sigma > 0
                              ? "bg-[#FEE2E2] text-[#991B1B]"
                              : m.zeta_pct < zetaTarget
                                ? "bg-[#FEF3C7] text-[#92400E]"
                                : "bg-[#DCFCE7] text-[#166534]"
                          }`}
                        >
                          {m.zeta_pct.toFixed(2)}%
                        </span>
                      </td>
                      <td className="py-2 px-3 font-bold text-[#1E3A8A]">{m.dominant_device}</td>
                      <td className="py-2 px-3 text-[#334155]">
                        {topS ? `${topS.state} (${(topS.pf * 100).toFixed(1)}%)` : "--"}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>
        </div>
      )}

      <LatexExportModal
        open={latexOpen}
        onClose={() => setLatexOpen(false)}
        kind="sssa"
        payload={{ case_id: caseId, modes: oscillatoryModes.slice(0, 10) }}
        filename={`sssa_modes_${caseId}.tex`}
      />
    </div>
  );
}
