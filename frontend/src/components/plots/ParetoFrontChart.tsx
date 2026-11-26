"use client";

import React, { useMemo, useRef, useState } from "react";
import { Download, Image as ImageIcon } from "lucide-react";
import { exportSvgElement, exportSvgToPng } from "@/lib/svg-export";
import type { OptimizerTrial } from "@/lib/types";

interface ParetoFrontChartProps {
  trials: OptimizerTrial[];
  paretoFront: OptimizerTrial[];
  baseline: OptimizerTrial | null;
  selectedTrialId: number | null;
  onSelectTrial: (t: OptimizerTrial) => void;
}

export function ParetoFrontChart({
  trials,
  paretoFront,
  baseline,
  selectedTrialId,
  onSelectTrial,
}: ParetoFrontChartProps) {
  const svgRef = useRef<SVGSVGElement | null>(null);
  const [hoverText, setHoverText] = useState<string | null>(null);

  const W = 680;
  const H = 370;
  const pad = { l: 64, r: 24, t: 24, b: 48 };
  const plotW = W - pad.l - pad.r;
  const plotH = H - pad.t - pad.b;

  const paretoIds = useMemo(() => new Set(paretoFront.map((p) => p.trial_id)), [paretoFront]);

  const bounds = useMemo(() => {
    const all = [...trials, ...(baseline ? [baseline] : [])].filter((t) => Number.isFinite(t.gfm_duty_mvas));
    const xs = all.map((t) => t.gfm_duty_mvas);
    const ys = all.map((t) => t.severity_score);
    const xMin = xs.length ? Math.min(...xs) : 0;
    const xMax = xs.length ? Math.max(...xs) : 100;
    const yMin = ys.length ? Math.min(...ys) : 0;
    const yMax = ys.length ? Math.max(...ys) : 1;
    const dx = Math.max(1.0, (xMax - xMin) * 0.12);
    const dy = Math.max(0.05, (yMax - yMin) * 0.14);
    return { xMin: Math.max(0, xMin - dx * 0.4), xMax: xMax + dx, yMin: Math.max(0, yMin - dy * 0.4), yMax: yMax + dy };
  }, [trials, baseline]);

  const sx = (v: number) => pad.l + ((v - bounds.xMin) / Math.max(1e-9, bounds.xMax - bounds.xMin)) * plotW;
  const sy = (v: number) => pad.t + ((bounds.yMax - v) / Math.max(1e-9, bounds.yMax - bounds.yMin)) * plotH;

  const paretoPath = useMemo(() => {
    if (paretoFront.length < 2) return "";
    return paretoFront
      .map((p, idx) => `${idx === 0 ? "M" : "L"}${sx(p.gfm_duty_mvas).toFixed(1)},${sy(p.severity_score).toFixed(1)}`)
      .join(" ");
  }, [paretoFront, bounds]); // eslint-disable-line react-hooks/exhaustive-deps

  const xTicks = Array.from({ length: 6 }, (_, i) => bounds.xMin + (i / 5) * (bounds.xMax - bounds.xMin));
  const yTicks = Array.from({ length: 6 }, (_, i) => bounds.yMin + (i / 5) * (bounds.yMax - bounds.yMin));

  return (
    <div className="paper-plot-frame flex flex-col">
      <div className="px-4 py-2.5 border-b border-[#DCE6F4] flex flex-wrap items-center justify-between gap-2">
        <div>
          <div className="text-xs font-bold text-[#0F2557]">
            Pareto Front: GFM Duty (MVA·s) vs. Frequency/Voltage Severity
          </div>
          <div className="text-[11px] text-[#64748B]">
            คลิกจุดใดก็ได้บนเส้น Pareto Front เพื่อดูค่าพารามิเตอร์และส่งไปจำลองจริงใน /simulation
          </div>
        </div>
        <div className="flex items-center gap-1.5">
          <button
            type="button"
            onClick={() => svgRef.current && exportSvgElement(svgRef.current, "pareto_front.svg")}
            className="h-7 px-2 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-xs font-medium text-[#0F2557] inline-flex items-center gap-1"
          >
            <Download className="w-3.5 h-3.5 text-[#1D4ED8]" /> SVG
          </button>
          <button
            type="button"
            onClick={() => svgRef.current && exportSvgToPng(svgRef.current, "pareto_front.png", 3)}
            className="h-7 px-2 rounded-md bg-[#1D4ED8] hover:bg-[#1E40AF] text-xs font-medium text-white inline-flex items-center gap-1"
          >
            <ImageIcon className="w-3.5 h-3.5" /> PNG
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
          {xTicks.map((t, i) => (
            <g key={`px-${i}`}>
              <line x1={sx(t)} y1={pad.t} x2={sx(t)} y2={H - pad.b} stroke="#E2E8F0" strokeWidth={0.9} />
              <text x={sx(t)} y={H - pad.b + 16} textAnchor="middle" fontSize={10.5} fill="#334155">
                {t.toFixed(1)}
              </text>
            </g>
          ))}
          {yTicks.map((t, i) => (
            <g key={`py-${i}`}>
              <line x1={pad.l} y1={sy(t)} x2={W - pad.r} y2={sy(t)} stroke="#E2E8F0" strokeWidth={0.9} />
              <text x={pad.l - 8} y={sy(t) + 4} textAnchor="end" fontSize={10.5} fill="#334155">
                {t.toFixed(3)}
              </text>
            </g>
          ))}

          {/* Non-Pareto Trials */}
          {trials
            .filter((t) => !paretoIds.has(t.trial_id) && t.trial_id !== baseline?.trial_id)
            .map((t) => (
              <circle
                key={`tr-${t.trial_id}`}
                cx={sx(t.gfm_duty_mvas)}
                cy={sy(t.severity_score)}
                r={3.5}
                fill={t.feasible ? "#93C5FD" : "#FFFFFF"}
                stroke={t.feasible ? "#3B82F6" : "#94A3B8"}
                strokeWidth={1.2}
                opacity={0.75}
                className="cursor-pointer"
                onClick={() => onSelectTrial(t)}
                onMouseEnter={() =>
                  setHoverText(
                    `Trial #${t.trial_id} (${t.feasible ? "Feasible" : `CV=${t.cv.toFixed(3)}`}): Duty=${t.gfm_duty_mvas.toFixed(1)} MVA·s · Sev=${t.severity_score.toFixed(4)} · |Δf|=${t.peak_df_hz.toFixed(3)} Hz · Vmin=${t.v_min_pu.toFixed(4)} pu`
                  )
                }
                onMouseLeave={() => setHoverText(null)}
              />
            ))}

          {/* Pareto Front Curve */}
          {paretoPath && (
            <path d={paretoPath} fill="none" stroke="#1D4ED8" strokeWidth={2.2} strokeLinejoin="round" />
          )}

          {/* Baseline Diamond */}
          {baseline && (
            <g
              onClick={() => onSelectTrial(baseline)}
              className="cursor-pointer"
              onMouseEnter={() =>
                setHoverText(
                  `Baseline: Duty=${baseline.gfm_duty_mvas.toFixed(1)} MVA·s · Sev=${baseline.severity_score.toFixed(4)} · |Δf|=${baseline.peak_df_hz.toFixed(3)} Hz · Vmin=${baseline.v_min_pu.toFixed(4)} pu`
                )
              }
              onMouseLeave={() => setHoverText(null)}
            >
              <polygon
                points={`${sx(baseline.gfm_duty_mvas)},${sy(baseline.severity_score) - 7} ${sx(baseline.gfm_duty_mvas) + 7},${sy(baseline.severity_score)} ${sx(baseline.gfm_duty_mvas)},${sy(baseline.severity_score) + 7} ${sx(baseline.gfm_duty_mvas) - 7},${sy(baseline.severity_score)}`}
                fill="#F59E0B"
                stroke="#92400E"
                strokeWidth={1.6}
              />
            </g>
          )}

          {/* Pareto Front Points */}
          {paretoFront.map((p) => {
            const cx = sx(p.gfm_duty_mvas);
            const cy = sy(p.severity_score);
            const isSel = selectedTrialId === p.trial_id;
            return (
              <g
                key={`pf-${p.trial_id}`}
                onClick={() => onSelectTrial(p)}
                className="cursor-pointer"
                onMouseEnter={() =>
                  setHoverText(
                    `Pareto #${p.trial_id}: Duty=${p.gfm_duty_mvas.toFixed(1)} MVA·s · Sev=${p.severity_score.toFixed(4)} · |Δf|=${p.peak_df_hz.toFixed(3)} Hz · Vmin=${p.v_min_pu.toFixed(4)} pu · Ipeak=${p.i_peak_pu.toFixed(3)} pu`
                  )
                }
                onMouseLeave={() => setHoverText(null)}
              >
                {isSel && <circle cx={cx} cy={cy} r={10} fill="rgba(29,78,216,0.18)" stroke="#0F2557" strokeWidth={1.8} />}
                <circle cx={cx} cy={cy} r={5.4} fill={p.feasible ? "#1D4ED8" : "#DC2626"} stroke="#FFFFFF" strokeWidth={1.6} />
              </g>
            );
          })}

          {/* Legend */}
          <g transform={`translate(${W - pad.r - 220}, ${pad.t + 10})`}>
            <rect x={0} y={0} width={212} height={58} fill="rgba(255,255,255,0.94)" stroke="#CBD5E1" strokeWidth={0.9} />
            <circle cx={14} cy={14} r={4.5} fill="#1D4ED8" />
            <text x={26} y={18} fontSize={10.5} fontWeight="bold" fill="#0F2557">Pareto Front (Optimal Trade-off)</text>
            <polygon points="14,27 19,32 14,37 9,32" fill="#F59E0B" stroke="#92400E" strokeWidth={1.2} />
            <text x={26} y={35} fontSize={10.5} fill="#334155">Baseline (Default Config)</text>
            <circle cx={14} cy={48} r={3.5} fill="#FFFFFF" stroke="#94A3B8" strokeWidth={1.2} />
            <text x={26} y={52} fontSize={10.5} fill="#64748B">Infeasible / Dominated Trials</text>
          </g>

          <rect x={pad.l} y={pad.t} width={plotW} height={plotH} fill="none" stroke="#0F172A" strokeWidth={1.2} />
          <text x={pad.l + plotW / 2} y={H - 10} textAnchor="middle" fontSize={12} fontWeight="bold" fill="#0F172A">
            GFM Duty Integral (MVA·s) — Lower is Better
          </text>
          <text
            x={18}
            y={pad.t + plotH / 2}
            textAnchor="middle"
            fontSize={12}
            fontWeight="bold"
            fill="#0F172A"
            transform={`rotate(-90 18 ${pad.t + plotH / 2})`}
          >
            Composite Severity Score — Lower is Better
          </text>
        </svg>

        <div className="mt-2 min-h-[18px] text-[11px] font-mono text-[#334155]">
          {hoverText ?? "มุมล่างซ้าย = ใช้ GFM น้อยที่สุดและแรงดัน/ความถี่นิ่งที่สุด (Ideal Point)"}
        </div>
      </div>
    </div>
  );
}
