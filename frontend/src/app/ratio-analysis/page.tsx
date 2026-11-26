"use client";

import React, { useEffect, useMemo, useState } from "react";
import { Cpu, Play } from "lucide-react";
import { EventBuilder } from "@/components/events/EventBuilder";
import { PaperRatioChart } from "@/components/plots/PaperRatioChart";
import { SimulationProgressPanel } from "@/components/ui/SimulationProgressPanel";
import { caseDisplayName, eventKindLabel } from "@/lib/display-names";
import type { BackgroundJob, RatioReport, ScheduledEventItem, TopologyGraph } from "@/lib/types";
import { useHybridWs } from "@/lib/ws-client";

export default function RatioAnalysisPage() {
  const {
    connected,
    catalog,
    cpuCount,
    activeCaseId,
    request,
    jobs,
    activeRatioJobId,
    setActiveRatioJobId,
    telemetryVersion,
    getRatioLiveReport,
    fetchJobDetail,
    controlJob,
  } = useHybridWs();

  const ratioRuns = useMemo(() => (catalog?.runs ?? []).filter((r) => r.has_ratio), [catalog]);
  const [selectedRunId, setSelectedRunId] = useState("ratio_ne39_verify");
  const [loadedReport, setLoadedReport] = useState<RatioReport | null>(null);
  const [selectedRho, setSelectedRho] = useState<number | null>(50);

  // Sweep parameters form (default = NE39 Paper Section IV-B scenario)
  const [sweepCase, setSweepCase] = useState(activeCaseId);
  const [sweepTopology, setSweepTopology] = useState<TopologyGraph | null>(null);
  const [sweepEvents, setSweepEvents] = useState<ScheduledEventItem[]>([
    { t_s: 1.0, kind: "sg_trip", device_index: 0, device_id: "SG31" },
  ]);
  const [sharesStr, setSharesStr] = useState("0, 10, 20, 50, 100");
  const [kzStr, setKzStr] = useState("1.0");
  const [findCrit, setFindCrit] = useState(false);
  const [fastMode, setFastMode] = useState(true);
  const [zetaTarget, setZetaTarget] = useState("5.0");
  const [angleLimit, setAngleLimit] = useState("180.0");
  const [observeS, setObserveS] = useState("20.0");
  const [launching, setLaunching] = useState(false);
  const [err, setErr] = useState<string | null>(null);

  useEffect(() => {
    if (typeof window === "undefined") return;
    const jid = new URLSearchParams(window.location.search).get("job");
    if (jid) setActiveRatioJobId(jid);
  }, [setActiveRatioJobId]);

  useEffect(() => {
    setSweepCase(activeCaseId);
  }, [activeCaseId]);

  // Fetch topology for sweepCase so EventBuilder lists exact SG IDs (e.g. SG31 — Bus 31)
  useEffect(() => {
    if (!connected || !sweepCase) return;
    let alive = true;
    request<{ topology: TopologyGraph }>("get_topology", { case_id: sweepCase })
      .then((res) => {
        if (!alive) return;
        setSweepTopology(res.topology);
        const sg0 = res.topology.sgs[0];
        if (sg0) {
          setSweepEvents((prev) => {
            const matched = prev.find(
              (ev) => ev.kind === "sg_trip" && res.topology.sgs.some((s) => s.index === ev.device_index)
            );
            if (matched) {
              return prev.map((ev) => {
                if (ev.kind === "sg_trip") {
                  const found = res.topology.sgs.find((s) => s.index === ev.device_index);
                  return found ? { ...ev, device_id: found.id } : ev;
                }
                return ev;
              });
            }
            return [{ t_s: 1.0, kind: "sg_trip", device_index: sg0.index, device_id: sg0.id }];
          });
        }
      })
      .catch(() => {
        if (alive) setSweepTopology(null);
      });
    return () => {
      alive = false;
    };
  }, [connected, sweepCase, request]);

  const ratioJobs = useMemo(() => jobs.filter((j) => j.kind === "ratio_sweep"), [jobs]);
  const activeJob: BackgroundJob | null = useMemo(() => {
    if (activeRatioJobId) return ratioJobs.find((j) => j.job_id === activeRatioJobId) ?? null;
    return ratioJobs.find((j) => j.status === "running") ?? null;
  }, [ratioJobs, activeRatioJobId]);

  // Re-hydrate live partial/completed report when returning from another page
  useEffect(() => {
    if (!connected || !activeJob) return;
    fetchJobDetail(activeJob.job_id).catch(() => {});
  }, [connected, activeJob?.job_id, fetchJobDetail]); // eslint-disable-line react-hooks/exhaustive-deps

  // Auto-select saved run_id once active job finishes
  useEffect(() => {
    if (activeJob?.status === "completed" && activeJob.result?.run_id) {
      setSelectedRunId(activeJob.result.run_id);
      if (activeJob.result.report) setLoadedReport(activeJob.result.report as RatioReport);
    }
  }, [activeJob?.status, activeJob?.result?.run_id, activeJob?.result?.report]);

  useEffect(() => {
    if (!connected || !selectedRunId) return;
    request<{ report: RatioReport }>("load_run", { run_id: selectedRunId })
      .then((res) => setLoadedReport(res.report))
      .catch((e) => setErr(e instanceof Error ? e.message : String(e)));
  }, [connected, selectedRunId, request]);

  const liveJobReport = useMemo<RatioReport | undefined>(() => {
    void telemetryVersion;
    if (!activeJob) return undefined;
    return getRatioLiveReport(activeJob.job_id) ?? ((activeJob.result?.report as RatioReport | undefined) ?? undefined);
  }, [activeJob, getRatioLiveReport, telemetryVersion]);

  const report: RatioReport | null =
    activeJob && (activeJob.status === "running" || activeJob.job_id === activeRatioJobId) && liveJobReport
      ? liveJobReport
      : loadedReport;

  const handleRunSweep = async () => {
    if (!connected) return;
    setLaunching(true);
    setErr(null);
    const shares = sharesStr
      .split(",")
      .map((s) => Number(s.trim()))
      .filter((n) => Number.isFinite(n));
    const kzs = kzStr
      .split(",")
      .map((s) => Number(s.trim()))
      .filter((n) => Number.isFinite(n));

    try {
      const firstSgTrip = sweepEvents.find((ev) => ev.kind === "sg_trip");
      const res = await request<{ job: BackgroundJob }>("start_ratio_job", {
        ratio_request: {
          case_id: sweepCase,
          shares_pct: shares.length ? shares : [0, 20, 50, 100],
          k_z_grid: kzs.length ? kzs : [1.0],
          find_critical_scr: findCrit,
          fast_mode: fastMode,
          zeta_target_pct: Number(zetaTarget) || 5.0,
          angle_limit_deg: Number(angleLimit) || 180.0,
          observe_s: Number(observeS) || 20.0,
          trip_sg_index: firstSgTrip?.device_index ?? 0,
          event_t_s: firstSgTrip?.t_s ?? 1.0,
          events: sweepEvents,
        },
      });
      setActiveRatioJobId(res.job.job_id);
    } catch (e) {
      setErr(e instanceof Error ? e.message : String(e));
    } finally {
      setLaunching(false);
    }
  };

  const selectedPoint = useMemo(() => {
    if (!report || selectedRho === null) return null;
    return report.points.find((p) => Math.abs(p.rho_gfm_pct - selectedRho) < 1e-6) ?? null;
  }, [report, selectedRho]);

  return (
    <div className="space-y-5">
      {/* Top Bar: Existing Ratio Results + Multi-Core Parallel Sweep Launcher */}
      <div className="card-surface p-4 space-y-4">
        <div className="flex flex-wrap items-end justify-between gap-4">
          <div className="flex flex-wrap items-end gap-3">
            <div>
              <label className="block text-[11px] font-semibold text-[#64748B] mb-1">
                โหลดผล GFM:GFL Ratio ที่บันทึกไว้
              </label>
              <select
                value={selectedRunId}
                onChange={(e) => {
                  setSelectedRunId(e.target.value);
                  setActiveRatioJobId(null);
                }}
                className="h-9 px-3 rounded-lg border border-[#CBD5E1] bg-white font-mono text-xs font-semibold text-[#0F2557]"
              >
                {ratioRuns.map((r) => (
                  <option key={r.run_id} value={r.run_id}>
                    {r.run_id}
                  </option>
                ))}
                {ratioRuns.length === 0 && <option value="ratio_ne39_verify">ratio_ne39_verify</option>}
              </select>
            </div>
            <span className="h-9 px-3 rounded-lg bg-[#EFF6FF] border border-[#BFDBFE] font-mono text-[11px] font-semibold text-[#1D4ED8] inline-flex items-center gap-1.5">
              <Cpu className="w-3.5 h-3.5" /> รันขนาน {cpuCount} Threads (Lossless Coloring)
            </span>
            <button
              type="button"
              onClick={() => {
                setSweepCase("ne39_5sg5ibr");
                setSharesStr("0, 10, 20, 50, 100");
                setKzStr("1.0");
                setZetaTarget("5.0");
                setAngleLimit("180.0");
                setObserveS("20.0");
                setFindCrit(false);
                setFastMode(true);
                setSweepEvents([{ t_s: 1.0, kind: "sg_trip", device_index: 0, device_id: "SG31" }]);
              }}
              className="h-9 px-3 rounded-lg border border-[#BFDBFE] bg-white hover:bg-[#EFF6FF] text-xs font-semibold text-[#1D4ED8]"
            >
              รีเซ็ตตามเปเปอร์ (NE39 · SG31 Trip @ 1s)
            </button>
          </div>

          {selectedPoint && (
            <div className="flex flex-wrap items-center gap-3 px-3.5 py-2 rounded-lg bg-[#EFF6FF] border border-[#BFDBFE] text-xs font-mono">
              <span className="font-bold text-[#0000CC]">
                Selected χ<sub>S</sub> = {selectedPoint.rho_gfm_pct}%
              </span>
              <span>
                M1 ζ<sub>min</sub> = <strong>{selectedPoint.zeta_min_pct.toFixed(3)}%</strong> (
                {selectedPoint.m1_passed ? "Pass" : "Fail"})
              </span>
              <span>
                M2 Δθ<sub>max</sub> = <strong>{selectedPoint.dtheta_observe_deg.toFixed(2)}°</strong> (
                {selectedPoint.m2_passed ? "Pass" : "Fail"})
              </span>
              <span>
                V<sub>min</sub> = {selectedPoint.v_min_pu.toFixed(4)} pu
              </span>
            </div>
          )}
        </div>

        <div className="pt-3 border-t border-[#E2E8F0] grid grid-cols-2 sm:grid-cols-4 lg:grid-cols-8 gap-3 items-end">
          <div className="col-span-2 lg:col-span-2">
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">โครงข่าย (Case)</label>
            <select
              value={sweepCase}
              onChange={(e) => setSweepCase(e.target.value)}
              className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white text-xs font-medium text-[#0F2557]"
            >
              {(catalog?.cases ?? [{ case_id: "ne39_5sg5ibr", name: "ne39_5sg5ibr" } as { case_id: string; name: string }]).map(
                (c) => (
                  <option key={c.case_id} value={c.case_id}>
                    {caseDisplayName(c.case_id, c.name)}
                  </option>
                )
              )}
            </select>
          </div>
          <div className="col-span-2">
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">
              Shares χ<sub>S</sub> (%)
            </label>
            <input
              type="text"
              value={sharesStr}
              onChange={(e) => setSharesStr(e.target.value)}
              className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-mono text-xs"
            />
          </div>
          <div>
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">
              k<sub>z</sub> Grid
            </label>
            <input
              type="text"
              value={kzStr}
              onChange={(e) => setKzStr(e.target.value)}
              className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-mono text-xs"
            />
          </div>
          <div>
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">
              ζ<sub>min</sub> Limit (%)
            </label>
            <input
              type="text"
              value={zetaTarget}
              onChange={(e) => setZetaTarget(e.target.value)}
              className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-mono text-xs"
            />
          </div>
          <div>
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Δθ Limit (°)</label>
            <input
              type="text"
              value={angleLimit}
              onChange={(e) => setAngleLimit(e.target.value)}
              className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-mono text-xs"
            />
          </div>
          <div>
            <div className="flex items-center gap-2 mb-1">
              <label className="inline-flex items-center gap-1 text-[11px] font-medium text-[#334155] cursor-pointer">
                <input
                  type="checkbox"
                  checked={findCrit}
                  onChange={(e) => setFindCrit(e.target.checked)}
                  className="rounded border-[#CBD5E1] accent-[#1D4ED8]"
                />
                SCR
              </label>
              <label className="inline-flex items-center gap-1 text-[11px] font-medium text-[#1D4ED8] cursor-pointer">
                <input
                  type="checkbox"
                  checked={fastMode}
                  onChange={(e) => setFastMode(e.target.checked)}
                  className="rounded border-[#CBD5E1] accent-[#1D4ED8]"
                />
                Fast
              </label>
            </div>
            <div className="flex items-center gap-1.5">
              <input
                type="text"
                value={observeS}
                onChange={(e) => setObserveS(e.target.value)}
                title="Observe horizon after event (s)"
                className="w-14 h-8 px-1.5 rounded border border-[#CBD5E1] bg-white font-mono text-[11px]"
              />
              <button
                type="button"
                disabled={!connected || launching || activeJob?.status === "running"}
                onClick={handleRunSweep}
                className="flex-1 h-8 px-3 rounded-lg bg-[#1D4ED8] hover:bg-[#1E40AF] disabled:opacity-50 text-white text-xs font-bold flex items-center justify-center gap-1"
              >
                <Play className="w-3.5 h-3.5" />
                {activeJob?.status === "running" ? `${activeJob.pct.toFixed(0)}%` : "Run Sweep"}
              </button>
            </div>
          </div>
        </div>

        {/* Disturbance Scenario Builder (SG Trip + Additional Load Step / Line Trip / SC Fault) */}
        <EventBuilder
          topology={sweepTopology}
          events={sweepEvents}
          onChange={setSweepEvents}
          compact
          title={`เหตุการณ์รบกวนใน M2 Large-Signal (${sweepEvents.length} Event — เลือก SG ทริปและเพิ่มเหตุการณ์ร่วมได้)`}
        />

        {sweepEvents.length > 0 && (
          <div className="text-[11px] text-[#475569] flex flex-wrap items-center gap-2">
            <span className="font-semibold text-[#0F2557]">ลำดับเหตุการณ์ที่จะส่งเข้า M2:</span>
            {sweepEvents.map((ev, i) => (
              <span key={i} className="px-2 py-0.5 rounded bg-[#F8FAFC] border border-[#DCE6F4] font-mono">
                @{ev.t_s}s {eventKindLabel(ev.kind)}
                {ev.device_id ? ` (${ev.device_id})` : ev.bus_ext ? ` (Bus ${ev.bus_ext})` : ""}
              </span>
            ))}
          </div>
        )}
      </div>

      {/* Persistent Background Ratio Progress Bar */}
      {activeJob && activeJob.status === "running" && (
        <SimulationProgressPanel
          progress={{
            title: `${activeJob.title} (${activeJob.cpu_threads} Threads)`,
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

      {report && (
        <div className="grid grid-cols-1 xl:grid-cols-12 gap-5 items-start">
          <div className="xl:col-span-7">
            <PaperRatioChart
              report={report}
              zetaTargetPct={Number(zetaTarget) || 5.0}
              angleLimitDeg={Number(angleLimit) || 180.0}
              selectedRhoPct={selectedRho}
              onSelectRhoPct={(rho) => setSelectedRho(rho)}
            />
          </div>

          <div className="xl:col-span-5 card-surface overflow-hidden">
            <div className="px-4 py-3 border-b border-[#DCE6F4]">
              <h2 className="text-sm font-bold text-[#0F2557]">ตารางผลวิเคราะห์ M1 (SSSA) &amp; M2 (TDS)</h2>
            </div>
            <div className="overflow-x-auto">
              <table className="w-full text-xs">
                <thead className="bg-[#F8FAFC] text-[#475569] border-b border-[#E2E8F0]">
                  <tr>
                    <th className="py-2 px-3 text-right font-semibold">
                      χ<sub>S</sub> (%)
                    </th>
                    <th className="py-2 px-2 text-right font-semibold">
                      k<sub>z</sub>
                    </th>
                    <th className="py-2 px-2 text-right font-semibold">
                      ζ<sub>min</sub> (%)
                    </th>
                    <th className="py-2 px-2 text-center font-semibold">M1</th>
                    <th className="py-2 px-2 text-right font-semibold">
                      Δθ<sub>max</sub> (°)
                    </th>
                    <th className="py-2 px-2 text-center font-semibold">M2</th>
                    <th className="py-2 px-3 text-right font-semibold">
                      V<sub>min</sub>
                    </th>
                  </tr>
                </thead>
                <tbody className="divide-y divide-[#F1F5F9] font-mono">
                  {report.points.map((p) => {
                    const isSel = selectedRho !== null && Math.abs(p.rho_gfm_pct - selectedRho) < 1e-6;
                    return (
                      <tr
                        key={p.label}
                        onClick={() => setSelectedRho(p.rho_gfm_pct)}
                        className={`cursor-pointer ${isSel ? "bg-[#EFF6FF]" : "hover:bg-[#F8FAFC]"}`}
                      >
                        <td className="py-2 px-3 text-right font-bold text-[#0F2557]">{p.rho_gfm_pct.toFixed(1)}</td>
                        <td className="py-2 px-2 text-right">{p.k_z.toFixed(2)}</td>
                        <td className="py-2 px-2 text-right">{p.zeta_min_pct.toFixed(3)}</td>
                        <td className="py-2 px-2 text-center">
                          <span
                            className={`px-1.5 py-0.5 rounded text-[10px] font-bold ${
                              p.m1_passed ? "bg-[#DCFCE7] text-[#166534]" : "bg-[#FEE2E2] text-[#991B1B]"
                            }`}
                          >
                            {p.m1_passed ? "PASS" : "FAIL"}
                          </span>
                        </td>
                        <td className="py-2 px-2 text-right">{p.dtheta_observe_deg.toFixed(2)}</td>
                        <td className="py-2 px-2 text-center">
                          <span
                            className={`px-1.5 py-0.5 rounded text-[10px] font-bold ${
                              p.m2_passed ? "bg-[#DCFCE7] text-[#166534]" : "bg-[#FEE2E2] text-[#991B1B]"
                            }`}
                          >
                            {p.m2_passed ? "PASS" : "FAIL"}
                          </span>
                        </td>
                        <td className="py-2 px-3 text-right">{p.v_min_pu.toFixed(4)}</td>
                      </tr>
                    );
                  })}
                </tbody>
              </table>
            </div>
          </div>
        </div>
      )}
    </div>
  );
}
