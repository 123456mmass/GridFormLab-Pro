"use client";

import React, { useCallback, useEffect, useMemo, useRef, useState } from "react";
import { Download, Image as ImageIcon, Play, RefreshCw } from "lucide-react";
import { SimulationProgressPanel, type ProgressSnapshot } from "@/components/ui/SimulationProgressPanel";
import { caseDisplayName, pfMethodLabel } from "@/lib/display-names";
import { HtmlMathText } from "@/lib/paper-math";
import { PAPER_COLORS, computeNiceTicks, formatTickNumber } from "@/lib/paper-theme";
import { exportSvgElement, exportSvgToPng } from "@/lib/svg-export";
import type { PfSolverRow, TopologyGraph } from "@/lib/types";
import { useHybridWs } from "@/lib/ws-client";

const ALL_PF_METHODS = [
  "newton_raphson",
  "damped_newton",
  "gauss_seidel",
  "fast_decoupled_xb",
  "fast_decoupled_bx",
  "dc_power_flow",
];

function PfProfilePlot({
  busIds,
  primaryRow,
  nrRow,
  exportName,
}: {
  busIds: number[];
  primaryRow: PfSolverRow;
  nrRow?: PfSolverRow | null;
  exportName: string;
}) {
  const svgRef = useRef<SVGSVGElement | null>(null);
  const W = 780;
  const H = 390;
  const L = 86;
  const R = 28;
  const pw = W - L - R;
  const pH = 132;
  const p1Top = 32;
  const p2Top = 206;

  const n = busIds.length;
  const mapX = (i: number) => {
    if (n <= 1) return L + pw / 2;
    return L + ((i + 0.45) / (n - 0.1)) * pw;
  };

  const vmVals = [...primaryRow.v_mag, ...(nrRow?.v_mag ?? [])].filter(Number.isFinite);
  const vMin = Math.min(0.88, ...(vmVals.length ? vmVals : [0.95])) - 0.02;
  const vMax = Math.max(1.12, ...(vmVals.length ? vmVals : [1.05])) + 0.02;
  const vTicks = computeNiceTicks(vMin, vMax, 5);
  const mapYv = (v: number) => p1Top + pH - ((v - vMin) / Math.max(vMax - vMin, 1e-6)) * pH;

  const angVals = [...primaryRow.v_ang_deg, ...(nrRow?.v_ang_deg ?? [])].filter(Number.isFinite);
  const aMin = Math.min(-5, ...(angVals.length ? angVals : [-10])) - 2;
  const aMax = Math.max(5, ...(angVals.length ? angVals : [10])) + 2;
  const aTicks = computeNiceTicks(aMin, aMax, 5);
  const mapYa = (a: number) => p2Top + pH - ((a - aMin) / Math.max(aMax - aMin, 1e-6)) * pH;

  const xTickStep = n <= 16 ? 1 : n <= 25 ? 2 : 4;

  const polyV = primaryRow.v_mag.map((v, i) => `${mapX(i).toFixed(1)},${mapYv(v).toFixed(1)}`).join(" ");
  const polyA = primaryRow.v_ang_deg.map((a, i) => `${mapX(i).toFixed(1)},${mapYa(a).toFixed(1)}`).join(" ");

  const nrPolyV =
    nrRow && nrRow.method !== primaryRow.method
      ? nrRow.v_mag.map((v, i) => `${mapX(i).toFixed(1)},${mapYv(v).toFixed(1)}`).join(" ")
      : null;
  const nrPolyA =
    nrRow && nrRow.method !== primaryRow.method
      ? nrRow.v_ang_deg.map((a, i) => `${mapX(i).toFixed(1)},${mapYa(a).toFixed(1)}`).join(" ")
      : null;

  return (
    <div className="paper-plot-frame flex flex-col">
      <div className="px-4 py-2.5 border-b border-[#DCE6F4] flex flex-wrap items-center justify-between gap-2">
        <span className="text-xs font-bold text-[#0F2557] uppercase tracking-wider">
          Bus Voltage &amp; Angle Profile — {pfMethodLabel(primaryRow.method)}
        </span>
        <div className="flex items-center gap-1.5">
          <button
            type="button"
            onClick={() => svgRef.current && exportSvgElement(svgRef.current, `${exportName}.svg`)}
            className="h-7 px-2.5 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-xs font-medium text-[#0F2557] flex items-center gap-1"
          >
            <Download className="w-3.5 h-3.5 text-[#1D4ED8]" />
            SVG
          </button>
          <button
            type="button"
            onClick={() => svgRef.current && exportSvgToPng(svgRef.current, `${exportName}.png`, 3)}
            className="h-7 px-2.5 rounded-md border border-[#1D4ED8] bg-[#1D4ED8] hover:bg-[#1E40AF] text-xs font-medium text-white flex items-center gap-1"
          >
            <ImageIcon className="w-3.5 h-3.5" />
            PNG 300dpi
          </button>
        </div>
      </div>

      <div className="p-3 bg-white rounded-b-xl">
        <svg ref={svgRef} viewBox={`0 0 ${W} ${H}`} className="w-full h-auto block font-paper" style={{ background: "#FFFFFF" }}>
          {/* Legend */}
          <g transform={`translate(${L}, 4)`}>
            <rect x={0} y={0} width={pw} height={20} fill="#FFFFFF" stroke="#000000" strokeWidth={0.8} />
            <line x1={12} y1={10} x2={34} y2={10} stroke={PAPER_COLORS.primaryBlue} strokeWidth={2} />
            <text x={40} y={13.5} fontSize={10.5} fill="#000000">
              Selected: {pfMethodLabel(primaryRow.method)}
            </text>
            {nrRow && nrRow.method !== primaryRow.method && (
              <>
                <line x1={272} y1={10} x2={294} y2={10} stroke={PAPER_COLORS.baselineGray} strokeWidth={1.8} strokeDasharray="4,3" />
                <text x={300} y={13.5} fontSize={10.5} fill="#000000">
                  Reference: {nrRow.method === "newton_raphson" ? "Newton-Raphson" : "Damped NR"}
                </text>
              </>
            )}
            <line x1={495} y1={10} x2={517} y2={10} stroke={PAPER_COLORS.alertRed} strokeWidth={1.5} strokeDasharray="5,3" />
            <text x={523} y={13.5} fontSize={10.5} fill={PAPER_COLORS.alertRed}>
              0.90 / 1.10 pu limits
            </text>
          </g>

          {/* Panel (a) Voltage */}
          {vTicks.map((yt) => (
            <line key={`vg-${yt}`} x1={L} y1={mapYv(yt)} x2={L + pw} y2={mapYv(yt)} stroke={PAPER_COLORS.gridGray} strokeWidth={0.8} strokeDasharray="4,3" />
          ))}
          <line x1={L} y1={mapYv(0.9)} x2={L + pw} y2={mapYv(0.9)} stroke={PAPER_COLORS.alertRed} strokeWidth={1.3} strokeDasharray="5,3" />
          <line x1={L} y1={mapYv(1.1)} x2={L + pw} y2={mapYv(1.1)} stroke={PAPER_COLORS.alertRed} strokeWidth={1.3} strokeDasharray="5,3" />
          {nrPolyV && <polyline points={nrPolyV} fill="none" stroke={PAPER_COLORS.baselineGray} strokeWidth={1.6} strokeDasharray="4,3" />}
          {polyV && <polyline points={polyV} fill="none" stroke={PAPER_COLORS.primaryBlue} strokeWidth={2.0} />}
          {primaryRow.v_mag.map((v, i) => (
            <circle key={`vc-${i}`} cx={mapX(i)} cy={mapYv(v)} r={2.8} fill="#FFFFFF" stroke={PAPER_COLORS.primaryBlue} strokeWidth={1.5} />
          ))}
          <polyline points={`${L},${p1Top} ${L},${p1Top + pH} ${L + pw},${p1Top + pH}`} fill="none" stroke="#000000" strokeWidth={1.4} />
          {vTicks.map((yt) => (
            <g key={`vt-${yt}`}>
              <line x1={L} y1={mapYv(yt)} x2={L - 4.5} y2={mapYv(yt)} stroke="#000000" strokeWidth={1.1} />
              <text x={L - 7} y={mapYv(yt) + 3.5} textAnchor="end" fontSize={10.5} fill="#000000">
                {formatTickNumber(yt)}
              </text>
            </g>
          ))}
          <text transform={`rotate(-90 22 ${p1Top + pH / 2})`} x={22} y={p1Top + pH / 2} textAnchor="middle" fontSize={12} fontWeight="bold" fill="#000000">
            |V| (pu)
          </text>
          <rect x={L + pw - 32} y={p1Top + 3} width={24} height={16} rx={3} fill="rgba(255,255,255,0.92)" />
          <text x={L + pw - 10} y={p1Top + 15} textAnchor="end" fontSize={11.5} fontWeight="bold" fill="#000000">
            (a)
          </text>

          {/* Panel (b) Angle */}
          {aTicks.map((yt) => (
            <line key={`ag-${yt}`} x1={L} y1={mapYa(yt)} x2={L + pw} y2={mapYa(yt)} stroke={PAPER_COLORS.gridGray} strokeWidth={0.8} strokeDasharray="4,3" />
          ))}
          {nrPolyA && <polyline points={nrPolyA} fill="none" stroke={PAPER_COLORS.baselineGray} strokeWidth={1.6} strokeDasharray="4,3" />}
          {polyA && <polyline points={polyA} fill="none" stroke={PAPER_COLORS.analyticBlue} strokeWidth={2.0} />}
          {primaryRow.v_ang_deg.map((a, i) => (
            <circle key={`ac-${i}`} cx={mapX(i)} cy={mapYa(a)} r={2.8} fill="#FFFFFF" stroke={PAPER_COLORS.analyticBlue} strokeWidth={1.5} />
          ))}
          <polyline points={`${L},${p2Top} ${L},${p2Top + pH} ${L + pw},${p2Top + pH}`} fill="none" stroke="#000000" strokeWidth={1.4} />
          {aTicks.map((yt) => (
            <g key={`at-${yt}`}>
              <line x1={L} y1={mapYa(yt)} x2={L - 4.5} y2={mapYa(yt)} stroke="#000000" strokeWidth={1.1} />
              <text x={L - 7} y={mapYa(yt) + 3.5} textAnchor="end" fontSize={10.5} fill="#000000">
                {formatTickNumber(yt)}
              </text>
            </g>
          ))}
          {busIds.map((bid, i) =>
            i % xTickStep === 0 || i === n - 1 ? (
              <g key={`bx-${bid}`}>
                <line x1={mapX(i)} y1={p2Top + pH} x2={mapX(i)} y2={p2Top + pH + 4.5} stroke="#000000" strokeWidth={1.1} />
                <text x={mapX(i)} y={p2Top + pH + 16} textAnchor="middle" fontSize={10.5} fill="#000000">
                  {bid}
                </text>
              </g>
            ) : null
          )}
          <text transform={`rotate(-90 22 ${p2Top + pH / 2})`} x={22} y={p2Top + pH / 2} textAnchor="middle" fontSize={12} fontWeight="bold" fill="#000000">
            Angle (°)
          </text>
          <rect x={L + pw - 32} y={p2Top + 3} width={24} height={16} rx={3} fill="rgba(255,255,255,0.92)" />
          <text x={L + pw - 10} y={p2Top + 15} textAnchor="end" fontSize={11.5} fontWeight="bold" fill="#000000">
            (b)
          </text>
          <text x={L + pw / 2} y={H - 10} textAnchor="middle" fontSize={12} fontWeight="bold" fill="#000000">
            Bus Index (ID)
          </text>
        </svg>
      </div>
    </div>
  );
}

export default function PowerFlowLabPage() {
  const { connected, catalog, activeCaseId, request, subscribe, pushToast } = useHybridWs();
  const [topology, setTopology] = useState<TopologyGraph | null>(null);
  const [rows, setRows] = useState<PfSolverRow[]>([]);
  const [selectedMethod, setSelectedMethod] = useState("newton_raphson");
  const [tol, setTol] = useState("1e-12");
  const [gsAccel, setGsAccel] = useState("1.25");
  const [flatStart, setFlatStart] = useState(true);
  const [loadScaleStr, setLoadScaleStr] = useState("1.00");
  const [solvedAt, setSolvedAt] = useState<string | null>(null);
  const [running, setRunning] = useState(false);
  const [pfProgress, setPfProgress] = useState<ProgressSnapshot | null>(null);
  const [err, setErr] = useState<string | null>(null);

  const methods = catalog?.solvers.pf_methods ?? ALL_PF_METHODS;

  useEffect(() => {
    return subscribe((msg) => {
      if (msg.type === "pf_progress") {
        const done = Number(msg.done ?? 0);
        const total = Math.max(1, Number(msg.total ?? methods.length));
        const methodName = String(msg.method ?? "");
        setPfProgress({
          title: `กำลังคำนวณ Power Flow (${flatStart ? "Flat Start 1.0 ∠ 0°" : "Warm Start"} · Load ×${loadScaleStr})`,
          stage: pfMethodLabel(methodName),
          done,
          total,
          pct: (done / total) * 100,
        });
      }
    });
  }, [subscribe, methods.length, flatStart, loadScaleStr]);

  const runBenchmark = useCallback(
    async (whichMethods?: string[], scaleOverride?: string, notifyDone = false) => {
      if (!connected) return;
      const list = whichMethods ?? methods;
      const lscale = Math.max(0.1, Number(scaleOverride ?? loadScaleStr) || 1.0);
      setRunning(true);
      setErr(null);
      setPfProgress({
        title: `กำลังแก้สมการ Power Flow (${flatStart ? "Flat Start 1.0 ∠ 0°" : "Warm Start"} · Load ×${lscale.toFixed(2)})`,
        stage: "เตรียมสมการโครงข่าย...",
        done: 0,
        total: list.length,
        pct: 4,
      });
      try {
        const [topoRes, pfRes] = await Promise.all([
          request<{ topology: TopologyGraph }>("get_topology", { case_id: activeCaseId }),
          request<{ solvers: PfSolverRow[]; solved_at?: string }>("solve_pf", {
            case_id: activeCaseId,
            methods: list,
            tol: Number(tol) || 1e-12,
            gs_accel: Number(gsAccel) || 1.25,
            flat_start: flatStart,
            load_scale: lscale,
          }),
        ]);
        setTopology(topoRes.topology);
        setRows(pfRes.solvers);
        setSolvedAt(pfRes.solved_at ?? new Date().toLocaleTimeString());
        if (pfRes.solvers.length > 0) {
          const cur = pfRes.solvers.find((r) => r.method === selectedMethod);
          if (!cur || !cur.converged) {
            const pref =
              pfRes.solvers.find((r) => r.method === "newton_raphson" && r.converged) ??
              pfRes.solvers.find((r) => r.method === "damped_newton" && r.converged) ??
              pfRes.solvers.find((r) => r.converged) ??
              pfRes.solvers[0];
            setSelectedMethod(pref.method);
          }
        }
        if (notifyDone) {
          const nConv = pfRes.solvers.filter((s) => s.converged).length;
          pushToast({
            kind: nConv === pfRes.solvers.length ? "success" : "info",
            title: "คำนวณ Power Flow เสร็จสิ้น",
            message: `${caseDisplayName(activeCaseId)} · ลู่เข้า ${nConv}/${pfRes.solvers.length} วิธี (Load ×${lscale.toFixed(2)})`,
          });
        }
      } catch (e) {
        setErr(e instanceof Error ? e.message : String(e));
      } finally {
        setRunning(false);
        setPfProgress(null);
      }
    },
    [connected, activeCaseId, methods, tol, gsAccel, flatStart, loadScaleStr, request, selectedMethod, pushToast]
  );

  useEffect(() => {
    if (connected) {
      runBenchmark(methods);
    }
  }, [connected, activeCaseId]); // eslint-disable-line react-hooks/exhaustive-deps

  const activeRow = useMemo(() => rows.find((r) => r.method === selectedMethod) ?? rows[0] ?? null, [rows, selectedMethod]);
  const nrRow = useMemo(
    () =>
      rows.find((r) => r.method === "newton_raphson" && r.converged) ??
      rows.find((r) => r.method === "damped_newton" && r.converged) ??
      null,
    [rows]
  );

  return (
    <div className="space-y-5">
      {/* Control Bar */}
      <div className="card-surface p-4 flex flex-wrap items-end justify-between gap-4">
        <div className="flex flex-wrap items-end gap-3">
          <div>
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Tolerance</label>
            <input
              type="text"
              value={tol}
              onChange={(e) => setTol(e.target.value)}
              className="h-9 w-24 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-mono text-xs text-[#0F2557]"
            />
          </div>
          <div>
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">GS Accel (ω)</label>
            <input
              type="text"
              value={gsAccel}
              onChange={(e) => setGsAccel(e.target.value)}
              className="h-9 w-20 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-mono text-xs text-[#0F2557]"
            />
          </div>
          <div>
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Load Multiplier</label>
            <div className="flex items-center gap-1">
              <input
                type="number"
                step="0.05"
                min="0.1"
                value={loadScaleStr}
                onChange={(e) => setLoadScaleStr(e.target.value)}
                className="h-9 w-20 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-mono text-xs text-[#0F2557]"
              />
              {["1.00", "1.20", "1.40"].map((preset) => (
                <button
                  key={preset}
                  type="button"
                  disabled={!connected || running}
                  onClick={() => {
                    setLoadScaleStr(preset);
                    runBenchmark(methods, preset, true);
                  }}
                  className={`h-9 px-2 rounded-lg border text-[11px] font-mono font-semibold ${
                    loadScaleStr === preset
                      ? "bg-[#EFF6FF] border-[#BFDBFE] text-[#1D4ED8]"
                      : "bg-white border-[#E2E8F0] text-[#475569] hover:bg-[#F8FAFC]"
                  }`}
                >
                  ×{preset}
                </button>
              ))}
            </div>
          </div>

          <label className="h-9 px-3 rounded-lg border border-[#CBD5E1] bg-[#F8FAFC] flex items-center gap-2 text-xs font-medium text-[#0F2557] cursor-pointer">
            <input
              type="checkbox"
              checked={flatStart}
              onChange={(e) => setFlatStart(e.target.checked)}
              className="w-4 h-4 accent-[#1D4ED8]"
            />
            <span>Flat Start (1.0 ∠ 0°)</span>
          </label>

          <button
            type="button"
            disabled={!connected || running}
            onClick={() => runBenchmark(methods, undefined, true)}
            className="h-9 px-4 rounded-lg bg-[#1D4ED8] hover:bg-[#1E40AF] disabled:opacity-50 text-white text-xs font-semibold flex items-center gap-2 transition-colors"
          >
            {running ? <RefreshCw className="w-3.5 h-3.5 animate-spin" /> : <Play className="w-3.5 h-3.5" />}
            {running ? "กำลังคำนวณสด..." : "คำนวณใหม่ทั้ง 6 วิธี"}
          </button>
        </div>

        <div className="flex flex-col items-end gap-0.5 text-xs">
          <div className="font-semibold text-[#0F2557]">{caseDisplayName(activeCaseId, topology?.name)}</div>
          {solvedAt && (
            <span className="text-[11px] font-mono text-[#1D4ED8]">
              คำนวณสดเมื่อ {solvedAt} ({flatStart ? "Flat Start" : "Warm Start"} · Load ×{loadScaleStr})
            </span>
          )}
        </div>
      </div>

      {running && pfProgress && <SimulationProgressPanel progress={pfProgress} />}

      {err && (
        <div className="p-3 rounded-xl bg-[#FEF2F2] border border-[#FECACA] text-xs text-[#991B1B] font-medium">
          {err}
        </div>
      )}

      {/* Comparison Table */}
      <div className="card-surface overflow-hidden">
        <div className="px-4 py-3 border-b border-[#DCE6F4] flex flex-wrap items-center justify-between gap-2">
          <h2 className="text-sm font-bold text-[#0F2557]">ผลเปรียบเทียบตัวแก้สมการ Power Flow (คลิกแถวเพื่อดูกราฟ)</h2>
          <span className="text-[11px] text-[#64748B]">
            เปิด Flat Start (1.0 ∠ 0°) เพื่อให้ทุกอัลกอริทึมวนรอบแก้สมการจริงจากศูนย์
          </span>
        </div>
        <div className="overflow-x-auto">
          <table className="w-full text-xs">
            <thead className="bg-[#F8FAFC] text-[#475569] border-b border-[#E2E8F0]">
              <tr>
                <th className="py-2.5 px-4 text-left font-semibold">Method</th>
                <th className="py-2.5 px-3 text-center font-semibold">สถานะ</th>
                <th className="py-2.5 px-3 text-right font-semibold">Iterations</th>
                <th className="py-2.5 px-3 text-right font-semibold">
                  Max Mismatch <HtmlMathText text="‖ΔS‖_∞" />
                </th>
                <th className="py-2.5 px-3 text-right font-semibold">
                  Max |ΔV| vs {nrRow?.method === "damped_newton" ? "Damped NR" : "NR"} (pu)
                </th>
                <th className="py-2.5 px-4 text-right font-semibold">Runtime (ms)</th>
              </tr>
            </thead>
            <tbody className="divide-y divide-[#F1F5F9]">
              {rows.map((r) => {
                const isSel = r.method === activeRow?.method;
                return (
                  <tr
                    key={r.method}
                    onClick={() => setSelectedMethod(r.method)}
                    className={`cursor-pointer transition-colors ${isSel ? "bg-[#EFF6FF]" : "hover:bg-[#F8FAFC]"}`}
                  >
                    <td className="py-2.5 px-4 font-bold text-[#0F2557]">{pfMethodLabel(r.method)}</td>
                    <td className="py-2.5 px-3 text-center">
                      <div className="inline-flex flex-col items-center gap-0.5">
                        <span
                          title={r.error ?? undefined}
                          className={`inline-flex px-2 py-0.5 rounded-full text-[11px] font-semibold ${
                            r.converged ? "bg-[#DCFCE7] text-[#166534]" : "bg-[#FEE2E2] text-[#991B1B]"
                          }`}
                        >
                          {r.converged ? "Converged" : "ไม่ลู่เข้า"}
                        </span>
                        {!r.converged && r.error && (
                          <span className="text-[10px] text-[#991B1B] font-mono">
                            {r.error.includes("Gauss-Seidel")
                              ? "เกิน 4000 รอบ (ระบบขนาดใหญ่)"
                              : r.error.replace(/^solve_pf failed \(rc=\d+\):\s*/, "")}
                          </span>
                        )}
                      </div>
                    </td>
                    <td className="py-2.5 px-3 text-right font-mono tabular-nums font-semibold text-[#0F2557]">
                      {r.converged ? r.iterations : "—"}
                    </td>
                    <td className="py-2.5 px-3 text-right font-mono tabular-nums">
                      {r.max_mismatch !== null ? r.max_mismatch.toExponential(3) : "—"}
                    </td>
                    <td className="py-2.5 px-3 text-right font-mono tabular-nums">
                      {r.max_dv_vs_nr !== null && r.max_dv_vs_nr !== undefined ? r.max_dv_vs_nr.toExponential(3) : "—"}
                    </td>
                    <td className="py-2.5 px-4 text-right font-mono tabular-nums">{r.runtime_ms.toFixed(3)}</td>
                  </tr>
                );
              })}
              {rows.length === 0 && (
                <tr>
                  <td colSpan={6} className="py-8 text-center text-[#64748B]">
                    ยังไม่มีผลคำนวณ กรุณากดปุ่มคำนวณด้านบน
                  </td>
                </tr>
              )}
            </tbody>
          </table>
        </div>
      </div>

      {/* Plots + Bus Table */}
      {topology && activeRow && activeRow.v_mag.length > 0 && (
        <div className="grid grid-cols-1 xl:grid-cols-12 gap-5 items-start">
          <div className="xl:col-span-7">
            <PfProfilePlot
              busIds={topology.buses.map((b) => b.id)}
              primaryRow={activeRow}
              nrRow={nrRow}
              exportName={`${activeCaseId}_pf_${activeRow.method}`}
            />
          </div>

          <div className="xl:col-span-5 card-surface overflow-hidden">
            <div className="px-4 py-3 border-b border-[#DCE6F4]">
              <h2 className="text-sm font-bold text-[#0F2557]">ตารางแรงดันรายบัส ({pfMethodLabel(activeRow.method)})</h2>
            </div>
            <div className="max-h-[410px] overflow-auto">
              <table className="w-full text-xs">
                <thead className="bg-[#F8FAFC] text-[#475569] sticky top-0 border-b border-[#E2E8F0]">
                  <tr>
                    <th className="py-2 px-3 text-left font-semibold">Bus</th>
                    <th className="py-2 px-2 text-left font-semibold">Type</th>
                    <th className="py-2 px-3 text-right font-semibold">|V| (pu)</th>
                    <th className="py-2 px-3 text-right font-semibold">Angle (°)</th>
                  </tr>
                </thead>
                <tbody className="divide-y divide-[#F1F5F9]">
                  {topology.buses.map((b, bi) => (
                    <tr key={b.id} className="hover:bg-[#F8FAFC]">
                      <td className="py-1.5 px-3 font-mono font-bold text-[#0F2557]">{b.id}</td>
                      <td className="py-1.5 px-2 text-[#64748B]">{b.type}</td>
                      <td className="py-1.5 px-3 text-right font-mono tabular-nums text-[#1D4ED8] font-semibold">
                        {activeRow.v_mag[bi]?.toFixed(5) ?? "—"}
                      </td>
                      <td className="py-1.5 px-3 text-right font-mono tabular-nums">
                        {activeRow.v_ang_deg[bi]?.toFixed(3) ?? "—"}
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </div>
        </div>
      )}
    </div>
  );
}
