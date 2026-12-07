"use client";

import React, { useMemo, useRef } from "react";
import { Download, Image as ImageIcon } from "lucide-react";
import { exportSvgElement, exportSvgToPng } from "@/lib/svg-export";
import type { OptimizerTrial } from "@/lib/types";

interface BeforeAfterWaveformChartProps {
  baseline: OptimizerTrial | null;
  selected: OptimizerTrial | null;
  fBaseHz?: number;
  vMinLimitPu?: number;
}

function buildPolyline(
  t: number[],
  y: number[],
  sx: (v: number) => number,
  sy: (v: number) => number
): string {
  if (!t.length || !y.length) return "";
  const n = Math.min(t.length, y.length);
  const parts: string[] = [];
  for (let i = 0; i < n; i++) {
    if (!Number.isFinite(t[i]) || !Number.isFinite(y[i])) continue;
    parts.push(`${parts.length === 0 ? "M" : "L"}${sx(t[i]).toFixed(1)},${sy(y[i]).toFixed(1)}`);
  }
  return parts.join(" ");
}

function buildArea(
  t: number[],
  y: number[],
  sx: (v: number) => number,
  sy: (v: number) => number,
  y0Px: number
): string {
  if (!t.length || !y.length) return "";
  const line = buildPolyline(t, y, sx, sy);
  if (!line) return "";
  return `${line} L${sx(t[t.length - 1]).toFixed(1)},${y0Px.toFixed(1)} L${sx(t[0]).toFixed(1)},${y0Px.toFixed(1)} Z`;
}

export function BeforeAfterWaveformChart({
  baseline,
  selected,
  fBaseHz = 60.0,
  vMinLimitPu = 0.9,
}: BeforeAfterWaveformChartProps) {
  const svgRef = useRef<SVGSVGElement | null>(null);
  const bTr = baseline?.trace ?? null;
  const sTr = selected?.trace ?? null;

  const W = 820;
  const H = 430;
  const padL = 68;
  const padR = 22;
  const plotW = W - padL - padR;

  const panels = [
    { top: 28, h: 108, label: "System Frequency f_sys (Hz)", unit: "Hz" },
    { top: 158, h: 108, label: "Min Bus Voltage V_min (pu)", unit: "pu" },
    { top: 288, h: 100, label: "Active GFM Capacity (MVA)", unit: "MVA" },
  ];

  const tMax = useMemo(() => {
    const bt = bTr?.t ?? [];
    const st = sTr?.t ?? [];
    return Math.max(0.5, bt[bt.length - 1] ?? 0, st[st.length - 1] ?? 0);
  }, [bTr, sTr]);

  const fBounds = useMemo(() => {
    const vals = [...(bTr?.f_sys_hz ?? []), ...(sTr?.f_sys_hz ?? []), fBaseHz].filter(Number.isFinite);
    const lo = Math.min(...vals);
    const hi = Math.max(...vals);
    const span = Math.max(0.15, (hi - lo) * 0.2);
    return { lo: lo - span, hi: hi + span };
  }, [bTr, sTr, fBaseHz]);

  const vBounds = useMemo(() => {
    const vals = [...(bTr?.v_min_pu ?? []), ...(sTr?.v_min_pu ?? []), vMinLimitPu, 1.0].filter(Number.isFinite);
    const lo = Math.min(...vals);
    const hi = Math.max(...vals);
    const span = Math.max(0.02, (hi - lo) * 0.2);
    return { lo: Math.max(0, lo - span), hi: Math.min(1.15, hi + span) };
  }, [bTr, sTr, vMinLimitPu]);

  const gBounds = useMemo(() => {
    const vals = [...(bTr?.gfm_mva ?? []), ...(sTr?.gfm_mva ?? []), 0].filter(Number.isFinite);
    const hi = Math.max(50, ...vals);
    return { lo: 0, hi: hi * 1.12 };
  }, [bTr, sTr]);

  if (!bTr && !sTr) {
    return null;
  }

  const sx = (v: number) => padL + (Math.max(0, v) / Math.max(1e-9, tMax)) * plotW;
  const makeSy = (top: number, h: number, lo: number, hi: number) => (v: number) =>
    top + ((hi - v) / Math.max(1e-9, hi - lo)) * h;

  const syF = makeSy(panels[0].top, panels[0].h, fBounds.lo, fBounds.hi);
  const syV = makeSy(panels[1].top, panels[1].h, vBounds.lo, vBounds.hi);
  const syG = makeSy(panels[2].top, panels[2].h, gBounds.lo, gBounds.hi);

  const xTicks = Array.from({ length: 7 }, (_, i) => (i / 6) * tMax);

  const isSameTrial = baseline && selected && baseline.trial_id === selected.trial_id;

  return (
    <div className="paper-plot-frame flex flex-col">
      <div className="px-4 py-2.5 border-b border-[#DCE6F4] flex flex-wrap items-center justify-between gap-2">
        <div>
          <div className="text-xs font-bold text-[#0F2557]">
            Before vs. After Real-DAE Waveforms (Baseline vs.{" "}
            {selected ? `Trial #${selected.trial_id}` : "Optimized"})
          </div>
          <div className="text-[11px] text-[#64748B]">
            เปรียบเทียบคลื่นจริงจากเอนจิน C++17 DAE · คลิกจุดอื่นบน Pareto Front เพื่อสลับเทียบคลื่นทันที
          </div>
        </div>
        <div className="flex items-center gap-2">
          <div className="hidden sm:flex items-center gap-3 text-[11px] mr-2">
            <span className="inline-flex items-center gap-1.5 text-[#DC2626] font-semibold">
              <span className="w-4 border-t-2 border-dashed border-[#DC2626]" /> Baseline (Before)
            </span>
            <span className="inline-flex items-center gap-1.5 text-[#1D4ED8] font-semibold">
              <span className="w-4 border-t-2 border-[#1D4ED8]" /> Selected (After)
            </span>
          </div>
          <button
            type="button"
            onClick={() => svgRef.current && exportSvgElement(svgRef.current, "before_after_waveforms.svg")}
            className="h-7 px-2 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-xs font-medium text-[#0F2557] inline-flex items-center gap-1"
          >
            <Download className="w-3.5 h-3.5 text-[#1D4ED8]" /> SVG
          </button>
          <button
            type="button"
            onClick={() => svgRef.current && exportSvgToPng(svgRef.current, "before_after_waveforms.png", 3)}
            className="h-7 px-2 rounded-md bg-[#1D4ED8] hover:bg-[#1E40AF] text-xs font-medium text-white inline-flex items-center gap-1"
          >
            <ImageIcon className="w-3.5 h-3.5" /> PNG 300dpi
          </button>
        </div>
      </div>

      <div className="p-3 bg-white rounded-b-xl">
        <svg
          ref={svgRef}
          viewBox={`0 0 ${W} ${H}`}
          className="w-full h-auto block select-none"
          style={{ background: "#FFFFFF", fontFamily: "'Source Serif 4', Georgia, serif" }}
        >
          {/* Panel 1: Frequency */}
          {[0, 0.5, 1].map((frac, idx) => {
            const val = fBounds.lo + frac * (fBounds.hi - fBounds.lo);
            const y = syF(val);
            return (
              <g key={`fg-${idx}`}>
                <line x1={padL} y1={y} x2={W - padR} y2={y} stroke="#E2E8F0" strokeWidth={0.8} />
                <text x={padL - 7} y={y + 3.5} textAnchor="end" fontSize={10} fill="#334155">
                  {val.toFixed(2)}
                </text>
              </g>
            );
          })}
          <line
            x1={padL}
            y1={syF(fBaseHz)}
            x2={W - padR}
            y2={syF(fBaseHz)}
            stroke="#94A3B8"
            strokeWidth={1}
            strokeDasharray="3,3"
          />
          {bTr && (
            <path
              d={buildPolyline(bTr.t, bTr.f_sys_hz, sx, syF)}
              fill="none"
              stroke="#DC2626"
              strokeWidth={1.8}
              strokeDasharray="6,3"
            />
          )}
          {sTr && !isSameTrial && (
            <path d={buildPolyline(sTr.t, sTr.f_sys_hz, sx, syF)} fill="none" stroke="#1D4ED8" strokeWidth={2.2} />
          )}
          <rect x={padL} y={panels[0].top} width={plotW} height={panels[0].h} fill="none" stroke="#0F172A" strokeWidth={1.1} />
          <text x={padL + 8} y={panels[0].top + 14} fontSize={11} fontWeight="bold" fill="#0F2557">
            (a) System Frequency f_sys (Hz)
          </text>

          {/* Panel 2: Min Voltage */}
          {[0, 0.5, 1].map((frac, idx) => {
            const val = vBounds.lo + frac * (vBounds.hi - vBounds.lo);
            const y = syV(val);
            return (
              <g key={`vg-${idx}`}>
                <line x1={padL} y1={y} x2={W - padR} y2={y} stroke="#E2E8F0" strokeWidth={0.8} />
                <text x={padL - 7} y={y + 3.5} textAnchor="end" fontSize={10} fill="#334155">
                  {val.toFixed(3)}
                </text>
              </g>
            );
          })}
          {vMinLimitPu >= vBounds.lo && vMinLimitPu <= vBounds.hi && (
            <>
              <line
                x1={padL}
                y1={syV(vMinLimitPu)}
                x2={W - padR}
                y2={syV(vMinLimitPu)}
                stroke="#D97706"
                strokeWidth={1.3}
                strokeDasharray="5,3"
              />
              <text x={W - padR - 6} y={syV(vMinLimitPu) - 4} textAnchor="end" fontSize={9.5} fontWeight="bold" fill="#B45309">
                Limit {vMinLimitPu.toFixed(2)} pu
              </text>
            </>
          )}
          {bTr && (
            <path
              d={buildPolyline(bTr.t, bTr.v_min_pu, sx, syV)}
              fill="none"
              stroke="#DC2626"
              strokeWidth={1.8}
              strokeDasharray="6,3"
            />
          )}
          {sTr && !isSameTrial && (
            <path d={buildPolyline(sTr.t, sTr.v_min_pu, sx, syV)} fill="none" stroke="#1D4ED8" strokeWidth={2.2} />
          )}
          <rect x={padL} y={panels[1].top} width={plotW} height={panels[1].h} fill="none" stroke="#0F172A" strokeWidth={1.1} />
          <text x={padL + 8} y={panels[1].top + 14} fontSize={11} fontWeight="bold" fill="#0F2557">
            (b) Minimum Bus Voltage V_min (pu)
          </text>

          {/* Panel 3: Active GFM Capacity MVA */}
          {[0, 0.5, 1].map((frac, idx) => {
            const val = gBounds.lo + frac * (gBounds.hi - gBounds.lo);
            const y = syG(val);
            return (
              <g key={`gg-${idx}`}>
                <line x1={padL} y1={y} x2={W - padR} y2={y} stroke="#E2E8F0" strokeWidth={0.8} />
                <text x={padL - 7} y={y + 3.5} textAnchor="end" fontSize={10} fill="#334155">
                  {val.toFixed(0)}
                </text>
              </g>
            );
          })}
          {bTr && (
            <>
              <path
                d={buildArea(bTr.t, bTr.gfm_mva, sx, syG, panels[2].top + panels[2].h)}
                fill="rgba(220, 38, 38, 0.09)"
              />
              <path
                d={buildPolyline(bTr.t, bTr.gfm_mva, sx, syG)}
                fill="none"
                stroke="#DC2626"
                strokeWidth={1.8}
                strokeDasharray="6,3"
              />
            </>
          )}
          {sTr && !isSameTrial && (
            <>
              <path
                d={buildArea(sTr.t, sTr.gfm_mva, sx, syG, panels[2].top + panels[2].h)}
                fill="rgba(29, 78, 216, 0.14)"
              />
              <path d={buildPolyline(sTr.t, sTr.gfm_mva, sx, syG)} fill="none" stroke="#1D4ED8" strokeWidth={2.2} />
            </>
          )}
          <rect x={padL} y={panels[2].top} width={plotW} height={panels[2].h} fill="none" stroke="#0F172A" strokeWidth={1.1} />
          <text x={padL + 8} y={panels[2].top + 14} fontSize={11} fontWeight="bold" fill="#0F2557">
            (c) Engaged GFM Inverter Capacity (MVA) — Area = GFM Duty (MVA·s)
          </text>

          {/* Shared Time Axis */}
          {xTicks.map((t, i) => (
            <g key={`xt-${i}`}>
              <line
                x1={sx(t)}
                y1={panels[2].top + panels[2].h}
                x2={sx(t)}
                y2={panels[2].top + panels[2].h + 4}
                stroke="#0F172A"
                strokeWidth={1}
              />
              <text x={sx(t)} y={panels[2].top + panels[2].h + 17} textAnchor="middle" fontSize={10.5} fill="#334155">
                {t.toFixed(1)}
              </text>
            </g>
          ))}
          <text x={padL + plotW / 2} y={H - 6} textAnchor="middle" fontSize={12} fontWeight="bold" fill="#0F172A">
            Time t (s)
          </text>
        </svg>
      </div>
    </div>
  );
}
