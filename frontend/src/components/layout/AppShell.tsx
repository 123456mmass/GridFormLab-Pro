"use client";

import React, { useState } from "react";
import Link from "next/link";
import { usePathname } from "next/navigation";
import {
  Activity,
  ChevronLeft,
  ChevronRight,
  Cpu,
  FolderKanban,
  GitBranch,
  Loader2,
  Network,
  Radar,
  RefreshCw,
  ShieldAlert,
  SlidersHorizontal,
  Sparkles,
  Wifi,
  WifiOff,
  XCircle,
} from "lucide-react";
import { ToastDock } from "@/components/ui/ToastDock";
import { caseDisplayName } from "@/lib/display-names";
import { useHybridWs } from "@/lib/ws-client";

const NAV_ITEMS = [
  { href: "/", label: "Overview & Topology", sub: "ผังโครงข่ายและสรุประบบ", icon: Network },
  { href: "/power-flow", label: "Power Flow Lab", sub: "เทียบตัวแก้ PF 6 วิธี", icon: Cpu },
  { href: "/simulation", label: "Simulation & Real-Time", sub: "จำลองพลวัต สด และ Heatmap", icon: Activity },
  { href: "/ratio-analysis", label: "GFM:GFL Ratio", sub: "วิเคราะห์ขอบเขต M1/M2", icon: SlidersHorizontal },
  { href: "/sssa", label: "SSSA & Eigen Lab", sub: "รากเฉพาะ PF & Root-Locus", icon: Radar },
  { href: "/optimizer", label: "Real-DAE Optimizer", sub: "NSGA-II · CMA-ES · Batch BO", icon: Sparkles },
  { href: "/contingency", label: "N-1 & CCT Scanner", sub: "สแกนทริป/ฟอลต์ & Risk Map", icon: ShieldAlert },
  { href: "/cases", label: "Cases & Studies", sub: "สร้าง แก้ไข และนำเข้าเคส", icon: FolderKanban },
];

const ROUTE_TITLES: Record<string, { title: string; subtitle: string }> = {
  "/": {
    title: "System Overview & Topology Studio",
    subtitle: "ภาพรวมโครงข่าย Hybrid SG/IBR (9/14/39/118-Bus) และผัง Single-Line Diagram แบบ Interactive",
  },
  "/power-flow": {
    title: "Multi-Solver Power Flow Lab",
    subtitle: "เปรียบเทียบตัวแก้สมการ Power Flow ครบทั้ง 6 วิธีจาก Flat Start พร้อมโปรไฟล์แรงดันรายบัส",
  },
  "/simulation": {
    title: "Time-Domain Simulation & Real-Time Workbench",
    subtitle: "จำลอง Adaptive vs Fixed-GFL พร้อมกัน ดู V, f, P, Q, Live Heatmap และส่งออกตาราง LaTeX",
  },
  "/ratio-analysis": {
    title: "GFM:GFL Dual-Boundary Analyzer",
    subtitle: "วิเคราะห์เสถียรภาพ Small-Signal (M1) และ Large-Signal Transient (M2) แบบขนานหลายคอร์",
  },
  "/sssa": {
    title: "Small-Signal Eigenvalue & Participation Factor Lab",
    subtitle: "แผนที่รากเฉพาะ (σ ± jω) กรวย Damping 5% · Participation Factors · Mode Shape Compass · Root-Locus Sweep",
  },
  "/optimizer": {
    title: "Multi-Algorithm Real-DAE Optimization Studio",
    subtitle: "จูนพารามิเตอร์บน C++17 DAE จริงแบบขนาน (NSGA-II Pareto · Constrained CMA-ES · Batch GP-EI BO)",
  },
  "/contingency": {
    title: "Automated N-1 Contingency & CCT Scanner",
    subtitle: "สแกน SG Trip · สายส่ง N-1 · เวลาเคลียร์ฟอลต์วิกฤต (CCT) พร้อม SLD Risk Heatmap เทียบ Adaptive vs Fixed-GFL",
  },
  "/cases": {
    title: "Cases & Studies Manager",
    subtitle: "แก้ไขพารามิเตอร์โครงข่ายบนหน้าเว็บ นำเข้า MATPOWER (.m) / CSV และสร้างชุดทดลองใหม่",
  },
};

export function AppShell({ children }: { children: React.ReactNode }) {
  const pathname = usePathname() || "/";
  const [collapsed, setCollapsed] = useState(false);
  const [jobsOpen, setJobsOpen] = useState(false);
  const {
    connected,
    connecting,
    latencyMs,
    errorMsg,
    catalog,
    cpuCount,
    activeCaseId,
    setActiveCaseId,
    reconnect,
    jobs,
    controlJob,
  } = useHybridWs();

  const headerInfo = ROUTE_TITLES[pathname] ?? ROUTE_TITLES["/"];
  const cases = catalog?.cases ?? [];
  const activeJobs = jobs.filter((j) => j.status === "running" || j.status === "paused");
  const primaryActive = activeJobs[0] ?? null;

  return (
    <div className="min-h-screen flex bg-[#F5F8FC] text-[#1E293B]">
      {/* Left Crisp White Navigation Rail */}
      <aside
        className={`${
          collapsed ? "w-[74px]" : "w-[260px]"
        } shrink-0 bg-white border-r border-[#DCE6F4] flex flex-col transition-all duration-200 select-none`}
      >
        <div className="h-14 px-4 border-b border-[#DCE6F4] flex items-center justify-between">
          {!collapsed && (
            <div className="flex items-center gap-2.5 min-w-0">
              <div className="w-8 h-8 rounded-lg bg-[#0F2557] text-white flex items-center justify-center shrink-0 shadow-xs">
                <GitBranch className="w-4 h-4" />
              </div>
              <div className="truncate">
                <div className="text-sm font-bold tracking-tight text-[#0F2557]">GridFormLab Pro</div>
                <div className="text-[11px] font-medium text-[#1D4ED8] -mt-0.5">Next-Gen DAE Studio</div>
              </div>
            </div>
          )}
          {collapsed && (
            <div className="w-8 h-8 rounded-lg bg-[#0F2557] text-white flex items-center justify-center mx-auto">
              <GitBranch className="w-4 h-4" />
            </div>
          )}
          <button
            type="button"
            onClick={() => setCollapsed((v) => !v)}
            title={collapsed ? "ขยายแถบเมนู" : "ย่อแถบเมนู"}
            className="p-1.5 rounded-md text-[#64748B] hover:text-[#0F2557] hover:bg-[#EFF6FF] transition-colors"
          >
            {collapsed ? <ChevronRight className="w-4 h-4" /> : <ChevronLeft className="w-4 h-4" />}
          </button>
        </div>

        <nav className="flex-1 p-3 space-y-1.5">
          {NAV_ITEMS.map((item) => {
            const Icon = item.icon;
            const active = pathname === item.href;
            return (
              <Link
                key={item.href}
                href={item.href}
                className={`flex items-center gap-3 px-3 py-2.5 rounded-lg transition-colors border ${
                  active
                    ? "bg-[#EFF6FF] border-[#BFDBFE] text-[#1D4ED8]"
                    : "bg-transparent border-transparent text-[#475569] hover:bg-[#F8FAFC] hover:text-[#0F2557]"
                }`}
              >
                <Icon className={`w-4 h-4 shrink-0 ${active ? "text-[#1D4ED8]" : "text-[#64748B]"}`} />
                {!collapsed && (
                  <div className="min-w-0">
                    <div className={`text-[13px] font-semibold leading-tight truncate ${active ? "text-[#0F2557]" : ""}`}>
                      {item.label}
                    </div>
                    <div className="text-[11px] text-[#64748B] truncate mt-0.5">{item.sub}</div>
                  </div>
                )}
              </Link>
            );
          })}
        </nav>

        {!collapsed && (
          <div className="p-3 border-t border-[#DCE6F4]">
            <div className="rounded-lg bg-[#F5F8FC] border border-[#DCE6F4] p-3 text-xs space-y-1.5">
              <div className="flex items-center justify-between">
                <span className="font-semibold text-[#0F2557]">C++17 / OpenMP Core</span>
                <span className="px-1.5 py-0.5 rounded bg-[#E6EFFD] text-[#1D4ED8] font-mono text-[10px] font-semibold">
                  {cpuCount} Threads
                </span>
              </div>
              <div className="text-[11px] text-[#64748B] leading-relaxed">
                PF {catalog?.solvers.pf_methods.length ?? 6} วิธี · TS {catalog?.solvers.ts_integrators.length ?? 6} วิธี · Background Workers
              </div>
            </div>
          </div>
        )}
      </aside>

      {/* Main Content Area */}
      <div className="flex-1 min-w-0 flex flex-col">
        <header className="h-14 bg-white border-b border-[#DCE6F4] px-6 flex items-center justify-between gap-4 shrink-0 relative z-30">
          <div className="min-w-0">
            <h1 className="text-[15px] font-bold text-[#0F2557] truncate">{headerInfo.title}</h1>
            <p className="text-xs text-[#64748B] truncate">{headerInfo.subtitle}</p>
          </div>

          <div className="flex items-center gap-2.5 shrink-0">
            {/* Persistent Background Jobs Pill (stays visible across all pages!) */}
            {activeJobs.length > 0 && (
              <div className="relative">
                <button
                  type="button"
                  onClick={() => setJobsOpen((v) => !v)}
                  className="h-8 px-3 rounded-lg border border-[#93C5FD] bg-[#EFF6FF] hover:bg-[#DBEAFE] text-xs font-semibold text-[#1D4ED8] flex items-center gap-2 transition-colors"
                >
                  <Loader2 className="w-3.5 h-3.5 animate-spin shrink-0" />
                  <span>
                    กำลังรัน {activeJobs.length} งาน
                    {primaryActive ? ` · ${primaryActive.pct.toFixed(0)}%` : ""}
                  </span>
                </button>

                {jobsOpen && (
                  <div className="absolute right-0 mt-2 w-80 rounded-xl bg-white border border-[#DCE6F4] shadow-xl p-3 space-y-2.5 z-50">
                    <div className="flex items-center justify-between text-xs font-bold text-[#0F2557]">
                      <span>งานเบื้องหลัง (Background Tasks)</span>
                      <button
                        type="button"
                        onClick={() => setJobsOpen(false)}
                        className="text-[11px] font-normal text-[#64748B] hover:text-[#0F2557]"
                      >
                        ปิด
                      </button>
                    </div>
                    <div className="space-y-2 max-h-64 overflow-auto">
                      {jobs.slice(0, 6).map((j) => (
                        <div key={j.job_id} className="p-2.5 rounded-lg border border-[#E2E8F0] bg-[#F8FAFC] space-y-1.5">
                          <div className="flex items-center justify-between gap-2 text-[11px]">
                            <span className="font-bold text-[#0F2557] truncate">{j.title}</span>
                            <span className="font-mono font-bold text-[#1D4ED8] shrink-0">{j.pct.toFixed(0)}%</span>
                          </div>
                          <div className="w-full h-1.5 rounded-full bg-[#DCE6F4] overflow-hidden">
                            <div
                              className={`h-full rounded-full ${
                                j.status === "completed"
                                  ? "bg-[#16A34A]"
                                  : j.status === "failed"
                                    ? "bg-[#DC2626]"
                                    : "bg-[#1D4ED8]"
                              }`}
                              style={{ width: `${Math.max(2, Math.min(100, j.pct))}%` }}
                            />
                          </div>
                          <div className="flex items-center justify-between text-[10px] text-[#64748B]">
                            <span className="truncate">{j.stage}</span>
                            <div className="flex items-center gap-2 shrink-0">
                              <Link
                                href={
                                  j.kind === "ratio_sweep"
                                    ? `/ratio-analysis?job=${encodeURIComponent(j.job_id)}`
                                    : j.kind === "sssa_sweep"
                                      ? `/sssa?job=${encodeURIComponent(j.job_id)}`
                                      : j.kind === "optimizer"
                                        ? `/optimizer?job=${encodeURIComponent(j.job_id)}`
                                        : j.kind === "contingency"
                                          ? `/contingency?job=${encodeURIComponent(j.job_id)}`
                                          : `/simulation?job=${encodeURIComponent(j.job_id)}`
                                }
                                onClick={() => setJobsOpen(false)}
                                className="font-semibold text-[#1D4ED8] hover:underline"
                              >
                                เปิดดู
                              </Link>
                              {(j.status === "running" || j.status === "paused") && (
                                <button
                                  type="button"
                                  onClick={() => controlJob(j.job_id, "cancel").catch(() => {})}
                                  className="text-[#DC2626] hover:underline inline-flex items-center gap-0.5"
                                >
                                  <XCircle className="w-3 h-3" /> หยุด
                                </button>
                              )}
                            </div>
                          </div>
                        </div>
                      ))}
                    </div>
                  </div>
                )}
              </div>
            )}

            {/* Global Active Case Selector */}
            <label className="flex items-center gap-2 text-xs text-[#475569]">
              <span className="hidden sm:inline font-medium">เคสใช้งาน:</span>
              <select
                value={activeCaseId}
                onChange={(e) => setActiveCaseId(e.target.value)}
                className="h-8 px-2.5 rounded-lg bg-[#F8FAFC] border border-[#CBD5E1] text-xs font-medium text-[#0F2557] focus:outline-none focus:border-[#1D4ED8] max-w-[260px]"
              >
                {cases.length > 0 ? (
                  cases.map((c) => (
                    <option key={c.case_id} value={c.case_id}>
                      {caseDisplayName(c.case_id, c.name)} ({c.n_sg} SG · {c.n_ibr} IBR)
                    </option>
                  ))
                ) : (
                  <option value={activeCaseId}>{caseDisplayName(activeCaseId)}</option>
                )}
              </select>
            </label>

            {/* WebSocket Status Badge */}
            <div
              className={`h-8 px-3 rounded-lg border flex items-center gap-2 text-xs font-medium ${
                connected
                  ? "bg-[#EFF6FF] border-[#BFDBFE] text-[#1E40AF]"
                  : "bg-[#FEF2F2] border-[#FECACA] text-[#B91C1C]"
              }`}
              title={errorMsg ?? "สถานะการเชื่อมต่อ Python WebSocket"}
            >
              {connected ? (
                <>
                  <span className="w-2 h-2 rounded-full bg-[#10B981]" />
                  <Wifi className="w-3.5 h-3.5" />
                  <span className="tabular-nums">WS เชื่อมต่อแล้ว{latencyMs ? ` · ${latencyMs} ms` : ""}</span>
                </>
              ) : (
                <>
                  <WifiOff className="w-3.5 h-3.5" />
                  <span>{connecting ? "กำลังเชื่อมต่อ WS..." : "ไม่ได้เชื่อมต่อ WS"}</span>
                </>
              )}
              <button
                type="button"
                onClick={reconnect}
                title="เชื่อมต่อ WebSocket ใหม่"
                className="ml-1 p-1 rounded hover:bg-white/70 transition-colors"
              >
                <RefreshCw className={`w-3 h-3 ${connecting ? "animate-spin" : ""}`} />
              </button>
            </div>
          </div>
        </header>

        <main className="flex-1 p-5 overflow-auto">{children}</main>
      </div>

      {/* Global Pop-Up Notification Toasts */}
      <ToastDock />
    </div>
  );
}
