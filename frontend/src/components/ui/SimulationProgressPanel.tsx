"use client";

import React from "react";
import { Loader2, XCircle } from "lucide-react";

export interface ProgressSnapshot {
  title: string;
  stage?: string;
  t_s?: number;
  t_end_s?: number;
  done?: number;
  total?: number;
  pct: number;
  elapsed_s?: number;
  eta_s?: number | null;
  f_sys_hz?: number;
  v_min_pu?: number;
  n_gfm?: number;
  n_ibr?: number;
  logs?: string[];
}

export function SimulationProgressPanel({
  progress,
  onCancel,
}: {
  progress: ProgressSnapshot;
  onCancel?: () => void;
}) {
  const pctClamped = Math.max(0, Math.min(100, Number.isFinite(progress.pct) ? progress.pct : 0));

  return (
    <div className="card-surface p-4 border-[#93C5FD] bg-[#F8FAFF] space-y-3">
      <div className="flex flex-wrap items-center justify-between gap-3">
        <div className="flex items-center gap-2.5 min-w-0">
          <Loader2 className="w-4 h-4 text-[#1D4ED8] animate-spin shrink-0" />
          <div className="min-w-0">
            <div className="text-xs font-bold text-[#0F2557] truncate">{progress.title}</div>
            <div className="text-[11px] font-mono text-[#475569] flex flex-wrap items-center gap-x-2">
              <span>
                {progress.t_s !== undefined && progress.t_end_s !== undefined
                  ? `เวลาจำลอง: ${progress.t_s.toFixed(3)} / ${progress.t_end_s.toFixed(1)} s`
                  : progress.done !== undefined && progress.total !== undefined
                    ? `ความคืบหน้า: ${progress.done} / ${progress.total}`
                    : progress.stage || "กำลังประมวลผล..."}
              </span>
              {progress.elapsed_s !== undefined && (
                <span>· ใช้เวลา {progress.elapsed_s.toFixed(1)} s</span>
              )}
              {progress.eta_s !== undefined && progress.eta_s !== null && (
                <span>· คงเหลือ ~{progress.eta_s.toFixed(0)} s</span>
              )}
            </div>
          </div>
        </div>

        <div className="flex items-center gap-3 shrink-0">
          {progress.f_sys_hz !== undefined && (
            <div className="hidden md:flex items-center gap-2 font-mono text-[11px] px-2.5 py-1 rounded-md bg-white border border-[#DCE6F4] text-[#0F2557]">
              <span>
                f<sub>sys</sub> = {progress.f_sys_hz.toFixed(3)} Hz
              </span>
              {progress.v_min_pu !== undefined && (
                <span>
                  · V<sub>min</sub> = {progress.v_min_pu.toFixed(3)} pu
                </span>
              )}
              {progress.n_gfm !== undefined && (
                <span className="text-[#1D4ED8] font-semibold">
                  · GFM {progress.n_gfm}/{progress.n_ibr ?? "?"}
                </span>
              )}
            </div>
          )}

          <div className="px-2.5 py-0.5 rounded-md bg-[#EFF6FF] border border-[#BFDBFE] text-base font-mono font-bold text-[#1D4ED8] tabular-nums">
            {pctClamped.toFixed(1)}%
          </div>

          {onCancel && (
            <button
              type="button"
              onClick={onCancel}
              className="h-7 px-2.5 rounded-md border border-[#FECACA] bg-[#FEF2F2] hover:bg-[#FEE2E2] text-xs font-semibold text-[#B91C1C] flex items-center gap-1"
            >
              <XCircle className="w-3.5 h-3.5" />
              ยกเลิก
            </button>
          )}
        </div>
      </div>

      {/* Smooth Cobalt Progress Track */}
      <div className="w-full h-3 rounded-full bg-[#DCE6F4] overflow-hidden">
        <div
          className="h-full bg-[#1D4ED8] transition-all duration-150 ease-out rounded-full"
          style={{ width: `${Math.max(2, pctClamped)}%` }}
        />
      </div>
    </div>
  );
}
