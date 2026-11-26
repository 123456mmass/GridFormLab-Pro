"use client";

import React, { useMemo, useRef } from "react";
import { Download, Image as ImageIcon } from "lucide-react";
import { exportSvgElement, exportSvgToPng } from "@/lib/svg-export";
import type { OptimizerConvergencePoint } from "@/lib/types";

interface ConvergenceChartProps {
  points: OptimizerConvergencePoint[];
  algorithm: string;
}

export function ConvergenceChart({ points, algorithm }: ConvergenceChartProps) {
  const svgRef = useRef<SVGSVGElement | null>(null);
  const W = 640;
  const H = 260;
  const pad = { l: 58, r: 24, t: 22, b: 42 };
  const plotW = W - pad.l - pad.r;
  const plotH = H - pad.t - pad.b;

  const bounds = useMemo(() => {
    const xs = points.map((p) => p.evals);
    const ys = points.map((p) => p.best_obj);
    const xMax = Math.max(2, ...(xs.length ? xs : [2]));
    const yMin = ys.length ? Math.min(...ys) : 0;
    const yMax = ys.length ? Math.max(...ys) : 1;
    const dy = Math.max(0.05, (yMax - yMin) * 0.18);
    return { xMin: 1, xMax, yMin: Math.max(0, yMin - dy), yMax: yMax + dy };
  }, [points]);

  const sx = (v: number) => pad.l + ((v - bounds.xMin) / Math.max(1e-9, bounds.xMax - bounds.xMin)) * plotW;
  const sy = (v: number) => pad.t + ((bounds.yMax - v) / Math.max(1e-9, bounds.yMax - bounds.yMin)) * plotH;

  const pathD = points
    .map((p, i) => `${i === 0 ? "M" : "L"}${sx(p.evals).toFixed(1)},${sy(p.best_obj).toFixed(1)}`)
    .join(" ");

  const yTicks = Array.from({ length: 5 }, (_, i) => bounds.yMin + (i / 4) * (bounds.yMax - bounds.yMin));

  return (
    <div className="paper-plot-frame flex flex-col">
      <div className="px-4 py-2 border-b border-[#DCE6F4] flex items-center justify-between gap-2">
        <div className="text-xs font-bold text-[#0F2557]">
          Convergence History ({algorithm.toUpperCase()}) · Best Objective vs. Real-DAE Evaluations
        </div>
        <div className="flex items-center gap-1.5">
          <button
            type="button"
            onClick={() => svgRef.current && exportSvgElement(svgRef.current, "optimizer_convergence.svg")}
            className="h-7 px-2 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-xs font-medium text-[#0F2557] inline-flex items-center gap-1"
          >
            <Download className="w-3.5 h-3.5 text-[#1D4ED8]" /> SVG
          </button>
          <button
            type="button"
            onClick={() => svgRef.current && exportSvgToPng(svgRef.current, "optimizer_convergence.png", 3)}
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
          {yTicks.map((t, i) => (
            <g key={`cy-${i}`}>
              <line x1={pad.l} y1={sy(t)} x2={W - pad.r} y2={sy(t)} stroke="#E2E8F0" strokeWidth={0.9} />
              <text x={pad.l - 8} y={sy(t) + 4} textAnchor="end" fontSize={10.5} fill="#334155">
                {t.toFixed(3)}
              </text>
            </g>
          ))}

          {pathD && <path d={pathD} fill="none" stroke="#1D4ED8" strokeWidth={2.3} />}
          {points.map((p, i) => (
            <g key={`cp-${i}`}>
              <circle
                cx={sx(p.evals)}
                cy={sy(p.best_obj)}
                r={4.0}
                fill={p.feasible ? "#16A34A" : "#DC2626"}
                stroke="#FFFFFF"
                strokeWidth={1.3}
              />
              <text x={sx(p.evals)} y={H - pad.b + 15} textAnchor="middle" fontSize={10} fill="#475569">
                {p.evals}
              </text>
            </g>
          ))}

          <rect x={pad.l} y={pad.t} width={plotW} height={plotH} fill="none" stroke="#0F172A" strokeWidth={1.1} />
          <text x={pad.l + plotW / 2} y={H - 8} textAnchor="middle" fontSize={11.5} fontWeight="bold" fill="#0F172A">
            Real C++17 DAE Evaluations (Green = Feasible, Red = Constraint Violated)
          </text>
          <text
            x={16}
            y={pad.t + plotH / 2}
            textAnchor="middle"
            fontSize={11.5}
            fontWeight="bold"
            fill="#0F172A"
            transform={`rotate(-90 16 ${pad.t + plotH / 2})`}
          >
            Best Objective J
          </text>
        </svg>
      </div>
    </div>
  );
}
