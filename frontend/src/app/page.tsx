"use client";

import React, { useEffect, useState } from "react";
import Link from "next/link";
import { Activity, ArrowRight, Cpu, Layers, Network, SlidersHorizontal } from "lucide-react";
import { PaperTopologyView } from "@/components/topology/PaperTopologyView";
import { caseDisplayName, deviceKindLabel } from "@/lib/display-names";
import { HtmlMathText } from "@/lib/paper-math";
import type { PfSolverRow, TopologyGraph } from "@/lib/types";
import { useHybridWs } from "@/lib/ws-client";

export default function OverviewPage() {
  const { connected, catalog, activeCaseId, request } = useHybridWs();
  const [topology, setTopology] = useState<TopologyGraph | null>(null);
  const [pfRow, setPfRow] = useState<PfSolverRow | null>(null);
  const [loading, setLoading] = useState(false);
  const [err, setErr] = useState<string | null>(null);

  useEffect(() => {
    if (!connected) return;
    let alive = true;
    setLoading(true);
    setErr(null);
    Promise.all([
      request<{ topology: TopologyGraph }>("get_topology", { case_id: activeCaseId }),
      request<{ solvers: PfSolverRow[] }>("solve_pf", {
        case_id: activeCaseId,
        methods: ["newton_raphson"],
        tol: 1e-12,
        flat_start: true,
      }),
    ])
      .then(([topoRes, pfRes]) => {
        if (!alive) return;
        setTopology(topoRes.topology);
        setPfRow(pfRes.solvers[0] ?? null);
      })
      .catch((e) => {
        if (alive) setErr(e instanceof Error ? e.message : String(e));
      })
      .finally(() => {
        if (alive) setLoading(false);
      });
    return () => {
      alive = false;
    };
  }, [connected, activeCaseId, request]);

  const trajRuns = catalog?.runs.filter((r) => r.has_traj) ?? [];
  const ratioRuns = catalog?.runs.filter((r) => r.has_ratio) ?? [];

  return (
    <div className="space-y-5">
      {err && (
        <div className="p-3 rounded-xl bg-[#FEF2F2] border border-[#FECACA] text-xs text-[#991B1B] font-medium">
          ข้อผิดพลาดการเชื่อมต่อ: {err}
        </div>
      )}

      {/* Top KPI Cards */}
      <div className="grid grid-cols-1 sm:grid-cols-2 xl:grid-cols-4 gap-4">
        <div className="card-surface p-4 flex items-start justify-between">
          <div>
            <div className="text-xs font-medium text-[#64748B]">โครงข่ายไฟฟ้า (Buses / Branches)</div>
            <div className="mt-1 text-2xl font-bold text-[#0F2557] tabular-nums">
              {topology ? `${topology.buses.length} / ${topology.branches.length}` : "—"}
            </div>
            <div className="mt-1 text-[11px] font-medium text-[#1D4ED8] truncate max-w-[200px]">
              {caseDisplayName(activeCaseId, topology?.name)}
            </div>
          </div>
          <div className="w-9 h-9 rounded-lg bg-[#EFF6FF] text-[#1D4ED8] flex items-center justify-center">
            <Network className="w-4 h-4" />
          </div>
        </div>

        <div className="card-surface p-4 flex items-start justify-between">
          <div>
            <div className="text-xs font-medium text-[#64748B]">อุปกรณ์ผลิตไฟฟ้า (SG / IBR)</div>
            <div className="mt-1 text-2xl font-bold text-[#0F2557] tabular-nums">
              {topology ? `${topology.sgs.length} SG + ${topology.ibrs.length} IBR` : "—"}
            </div>
            <div className="mt-1 text-[11px] text-[#475569]">
              Base {topology?.system_base_mva ?? 100} MVA · {topology?.f_base_hz ?? 60} Hz
            </div>
          </div>
          <div className="w-9 h-9 rounded-lg bg-[#EFF6FF] text-[#1D4ED8] flex items-center justify-center">
            <Cpu className="w-4 h-4" />
          </div>
        </div>

        <div className="card-surface p-4 flex items-start justify-between">
          <div>
            <div className="text-xs font-medium text-[#64748B]">สถานะ Power Flow (Full AC NR)</div>
            <div className="mt-1 flex items-baseline gap-2">
              <span className="text-2xl font-bold text-[#0F2557] tabular-nums">
                {pfRow ? (pfRow.converged ? "Converged" : "Failed") : "—"}
              </span>
            </div>
            <div className="mt-1 text-[11px] font-mono text-[#475569]">
              {pfRow ? (
                <>
                  {pfRow.iterations} iters · <HtmlMathText text="‖ΔS‖_∞" /> = {pfRow.max_mismatch?.toExponential(2) ?? "—"}
                </>
              ) : (
                "รอผล PF"
              )}
            </div>
          </div>
          <div className="w-9 h-9 rounded-lg bg-[#EFF6FF] text-[#1D4ED8] flex items-center justify-center">
            <Activity className="w-4 h-4" />
          </div>
        </div>

        <div className="card-surface p-4 flex items-start justify-between">
          <div>
            <div className="text-xs font-medium text-[#64748B]">ชุดผลจำลองใน runs/</div>
            <div className="mt-1 text-2xl font-bold text-[#0F2557] tabular-nums">
              {catalog ? `${trajRuns.length} TDS · ${ratioRuns.length} Ratio` : "—"}
            </div>
            <div className="mt-1 text-[11px] text-[#475569]">บันทึกแบบไม่เขียนทับของเดิม</div>
          </div>
          <div className="w-9 h-9 rounded-lg bg-[#EFF6FF] text-[#1D4ED8] flex items-center justify-center">
            <Layers className="w-4 h-4" />
          </div>
        </div>
      </div>

      {/* Main Split: SLD Topology + Actions & Device Summary */}
      <div className="grid grid-cols-1 xl:grid-cols-12 gap-5 items-start">
        <div className="xl:col-span-8">
          {topology ? (
            <PaperTopologyView
              topology={topology}
              pfResult={pfRow}
              exportName={`${activeCaseId}_topology_sld`}
            />
          ) : (
            <div className="card-surface h-[440px] flex items-center justify-center text-sm text-[#64748B]">
              {loading ? "กำลังโหลดผังโครงข่ายและคำนวณ Power Flow..." : "รอการเชื่อมต่อ Python WebSocket..."}
            </div>
          )}
        </div>

        <div className="xl:col-span-4 space-y-4">
          {/* Quick Workflows */}
          <div className="card-surface p-4 space-y-3">
            <h2 className="text-sm font-bold text-[#0F2557]">ทางลัดการทำงานหลัก</h2>
            <div className="space-y-2">
              <Link
                href="/power-flow"
                className="flex items-center justify-between p-3 rounded-lg bg-[#EFF6FF] hover:bg-[#DBEAFE] border border-[#BFDBFE] transition-colors"
              >
                <div>
                  <div className="text-xs font-bold text-[#0F2557]">เปรียบเทียบ PF Solvers 6 วิธี</div>
                  <div className="text-[11px] text-[#1E40AF]">NR, Damped NR, Gauss-Seidel, FDLF XB/BX, DC</div>
                </div>
                <ArrowRight className="w-4 h-4 text-[#1D4ED8]" />
              </Link>

              <Link
                href="/simulation"
                className="flex items-center justify-between p-3 rounded-lg bg-white hover:bg-[#EFF6FF] border border-[#DCE6F4] transition-colors"
              >
                <div>
                  <div className="text-xs font-bold text-[#0F2557]">จำลอง Time-Domain (Adaptive vs Fixed-GFL)</div>
                  <div className="text-[11px] text-[#64748B]">
                    จำลองพร้อมกัน ดู V, f, P, Q, Mode และ Φ<sub>i</sub> แบบเรียลไทม์
                  </div>
                </div>
                <ArrowRight className="w-4 h-4 text-[#1D4ED8]" />
              </Link>

              <Link
                href="/ratio-analysis"
                className="flex items-center justify-between p-3 rounded-lg bg-white hover:bg-[#EFF6FF] border border-[#DCE6F4] transition-colors"
              >
                <div className="flex items-center gap-2">
                  <SlidersHorizontal className="w-4 h-4 text-[#1D4ED8] shrink-0" />
                  <div>
                    <div className="text-xs font-bold text-[#0F2557]">วิเคราะห์ขอบเขต GFM:GFL (M1 / M2)</div>
                    <div className="text-[11px] text-[#64748B]">รัน Sweep แบบขนานหลายคอร์พร้อมตั้งค่า SG Trip + Event</div>
                  </div>
                </div>
                <ArrowRight className="w-4 h-4 text-[#1D4ED8]" />
              </Link>

              <Link
                href="/cases"
                className="flex items-center justify-between p-3 rounded-lg bg-white hover:bg-[#EFF6FF] border border-[#DCE6F4] transition-colors"
              >
                <div>
                  <div className="text-xs font-bold text-[#0F2557]">จัดการเคส แก้ไขพารามิเตอร์ &amp; นำเข้า (.m / CSV)</div>
                  <div className="text-[11px] text-[#64748B]">แก้ตาราง Buses / Branches / SG / IBR บนหน้าเว็บได้ทันที</div>
                </div>
                <ArrowRight className="w-4 h-4 text-[#1D4ED8]" />
              </Link>
            </div>
          </div>

          {/* Device Roster */}
          {topology && (
            <div className="card-surface p-4 space-y-3">
              <div className="flex items-center justify-between gap-2">
                <h2 className="text-sm font-bold text-[#0F2557]">รายการเครื่องกำเนิดไฟฟ้าและ IBR</h2>
                <span className="text-[11px] font-medium text-[#64748B] truncate max-w-[170px]">
                  {caseDisplayName(topology.case_id, topology.name)}
                </span>
              </div>
              <div className="max-h-[290px] overflow-auto border border-[#E2E8F0] rounded-lg">
                <table className="w-full text-xs">
                  <thead className="bg-[#F8FAFC] text-[#475569] sticky top-0 border-b border-[#E2E8F0]">
                    <tr>
                      <th className="py-2 px-2.5 text-left font-semibold">ID</th>
                      <th className="py-2 px-2 text-left font-semibold">ประเภทอุปกรณ์</th>
                      <th className="py-2 px-2 text-right font-semibold">Bus</th>
                      <th className="py-2 px-2.5 text-right font-semibold">พิกัด (MVA)</th>
                    </tr>
                  </thead>
                  <tbody className="divide-y divide-[#F1F5F9]">
                    {topology.sgs.map((s) => (
                      <tr key={s.id} className="hover:bg-[#F8FAFC]">
                        <td className="py-1.5 px-2.5 font-mono font-bold text-[#B91C1C]">{s.id}</td>
                        <td className="py-1.5 px-2 text-[#475569]">{deviceKindLabel(s.kind)}</td>
                        <td className="py-1.5 px-2 text-right font-mono">{s.bus}</td>
                        <td className="py-1.5 px-2.5 text-right font-mono">{s.mbase_mva.toFixed(1)}</td>
                      </tr>
                    ))}
                    {topology.ibrs.map((r) => (
                      <tr key={r.id} className="hover:bg-[#F8FAFC]">
                        <td className="py-1.5 px-2.5 font-mono font-bold text-[#0000CC]">{r.id}</td>
                        <td className="py-1.5 px-2 text-[#475569]">
                          <div className="flex items-center gap-1.5 flex-wrap">
                            <span>Dual-Mode IBR</span>
                            <span
                              className={`inline-flex px-1.5 py-0.5 rounded text-[10px] font-bold ${
                                r.initial_mode === "GFM"
                                  ? "bg-[#DBEAFE] text-[#1E40AF]"
                                  : "bg-[#F1F5F9] text-[#475569]"
                              }`}
                            >
                              {r.initial_mode}
                            </span>
                          </div>
                        </td>
                        <td className="py-1.5 px-2 text-right font-mono">{r.bus}</td>
                        <td className="py-1.5 px-2.5 text-right font-mono">{r.rating_mva.toFixed(1)}</td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            </div>
          )}
        </div>
      </div>
    </div>
  );
}
