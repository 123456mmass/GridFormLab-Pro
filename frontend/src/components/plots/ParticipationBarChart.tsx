"use client";

import React, { useState } from "react";
import type { SssaModalMode } from "@/lib/types";

interface ParticipationBarChartProps {
  mode: SssaModalMode | null;
}

export function ParticipationBarChart({ mode }: ParticipationBarChartProps) {
  const [groupBy, setGroupBy] = useState<"device" | "state">("device");

  if (!mode) {
    return (
      <div className="card-surface p-4 text-xs text-[#64748B] h-full flex items-center justify-center">
        เลือกโหมดจากแผนที่รากเฉพาะ (Eigenvalue Map) เพื่อดู Participation Factors
      </div>
    );
  }

  const rows =
    groupBy === "device"
      ? mode.top_devices.map((d) => ({ label: d.device, sub: "Device Total", pf: d.pf }))
      : mode.top_states.map((s) => ({ label: s.state, sub: s.device, pf: s.pf }));

  const maxPf = Math.max(0.05, ...rows.map((r) => r.pf));

  return (
    <div className="card-surface p-4 space-y-3">
      <div className="flex flex-wrap items-center justify-between gap-2">
        <div>
          <h3 className="text-xs font-bold text-[#0F2557]">Participation Factors (ต้นเหตุของโหมดสั่น)</h3>
          <div className="text-[11px] font-mono text-[#475569]">
            λ = {mode.sigma.toFixed(4)} ± j{Math.abs(mode.omega).toFixed(3)} · f = {mode.f_hz.toFixed(3)} Hz · ζ ={" "}
            <strong className={mode.zeta_pct < 5 ? "text-[#DC2626]" : "text-[#16A34A]"}>
              {mode.zeta_pct.toFixed(2)}%
            </strong>
          </div>
        </div>
        <div className="inline-flex rounded-lg border border-[#CBD5E1] overflow-hidden text-[11px] font-semibold">
          <button
            type="button"
            onClick={() => setGroupBy("device")}
            className={`px-2.5 py-1 ${groupBy === "device" ? "bg-[#1D4ED8] text-white" : "bg-white text-[#475569]"}`}
          >
            รายเครื่อง (Device)
          </button>
          <button
            type="button"
            onClick={() => setGroupBy("state")}
            className={`px-2.5 py-1 ${groupBy === "state" ? "bg-[#1D4ED8] text-white" : "bg-white text-[#475569]"}`}
          >
            รายตัวแปร (State)
          </button>
        </div>
      </div>

      <div className="space-y-2">
        {rows.slice(0, 8).map((r, i) => {
          const isIbr = r.label.toUpperCase().includes("IBR") || r.sub.toUpperCase().includes("IBR");
          const pct = r.pf * 100;
          const barW = Math.min(100, (r.pf / maxPf) * 100);
          return (
            <div key={`${r.label}-${i}`} className="space-y-0.5">
              <div className="flex items-center justify-between text-[11px]">
                <span className="font-mono font-semibold text-[#0F2557] truncate">
                  {r.label}{" "}
                  {groupBy === "state" && <span className="text-[#64748B] font-normal">({r.sub})</span>}
                </span>
                <span className="font-mono font-bold text-[#1E3A8A] tabular-nums">{pct.toFixed(1)}%</span>
              </div>
              <div className="w-full h-2 rounded-full bg-[#EEF2FF] overflow-hidden">
                <div
                  className={`h-full rounded-full transition-all duration-200 ${
                    isIbr ? "bg-[#1D4ED8]" : "bg-[#DC2626]"
                  }`}
                  style={{ width: `${Math.max(2, barW)}%` }}
                />
              </div>
            </div>
          );
        })}
        {rows.length === 0 && <div className="text-xs text-[#64748B]">ไม่มีข้อมูล Participation Factors</div>}
      </div>
    </div>
  );
}
