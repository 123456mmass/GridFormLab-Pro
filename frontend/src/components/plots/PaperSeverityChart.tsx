"use client";

import React, { useMemo, useRef, useState } from "react";
import { Download, Image as ImageIcon } from "lucide-react";
import { SvgMathSpans } from "@/lib/paper-math";
import { MULTI_TRACE_PALETTE, PAPER_COLORS, PAPER_DASH } from "@/lib/paper-theme";
import { exportSvgElement, exportSvgToPng } from "@/lib/svg-export";
import { PaperTimeSeriesStack, type StackEventLine } from "@/components/plots/PaperTimeSeriesStack";

export interface SeveritySeriesItem {
  ibrId: string;
  t: ArrayLike<number>;
  s: ArrayLike<number>;
}

interface PaperSeverityChartProps {
  seriesList: SeveritySeriesItem[];
  thresholdOff: number;
  severitySource: "exact" | "reconstructed" | "none";
  xMin: number;
  xMax: number;
  events?: StackEventLine[];
  exportName?: string;
}

export function PaperSeverityChart({
  seriesList,
  thresholdOff,
  severitySource,
  xMin,
  xMax,
  events = [],
  exportName = "severity_phi_paper",
}: PaperSeverityChartProps) {
  const [view3D, setView3D] = useState(true);
  const svg3dRef = useRef<SVGSVGElement | null>(null);

  const W = 760;
  const H = 400;

  // Isometric projection matching Fig. 7(a) / Fig. 8(a) in visual_r136
  const isoProject = useMemo(() => {
    const nIbr = Math.max(1, seriesList.length);
    const originX = 135;
    const originY = 325;
    const xLen = 470;
    const depthX = 95;
    const depthY = -105;
    const zHeight = 195;

    return (tVal: number, devIdx: number, phiVal: number) => {
      const fx = (tVal - xMin) / Math.max(xMax - xMin, 1e-12);
      const fy = nIbr > 1 ? devIdx / (nIbr - 1) : 0.0;
      const fz = Math.max(0, Math.min(1.05, phiVal));
      const sx = originX + fx * xLen + fy * depthX;
      const sy = originY + fy * depthY - fz * zHeight;
      return { sx, sy };
    };
  }, [seriesList.length, xMin, xMax]);

  if (!view3D) {
    return (
      <div className="space-y-3">
        <div className="flex items-center justify-between bg-white border border-[#DCE6F4] rounded-xl px-4 py-2.5">
          <div className="text-xs text-[#475569]">
            <span className="font-bold text-[#0F2557]">
              Severity Index Φ<sub>i</sub>(t)
            </span>{" "}
            ·{" "}
            <span className="font-mono text-[#1D4ED8]">
              {severitySource === "exact" ? (
                "Exact severity_trace.csv"
              ) : (
                <>
                  Reconstructed composite Φ<sub>i</sub>
                </>
              )}
            </span>
          </div>
          <button
            type="button"
            onClick={() => setView3D(true)}
            className="h-7 px-3 rounded-md border border-[#BFDBFE] bg-[#EFF6FF] text-xs font-semibold text-[#1D4ED8]"
          >
            สลับเป็นมุมมอง 3D Waterfall
          </button>
        </div>

        <PaperTimeSeriesStack
          title="(a) Disturbance Severity Index Φ_i(t) — 2D View"
          xMin={xMin}
          xMax={xMax}
          events={events}
          exportName={`${exportName}_2d`}
          legendItems={seriesList.map((sr, i) => ({
            label: sr.ibrId,
            color: MULTI_TRACE_PALETTE[i % MULTI_TRACE_PALETTE.length].color,
            dash: MULTI_TRACE_PALETTE[i % MULTI_TRACE_PALETTE.length].dash,
          }))}
          panels={[
            {
              id: "phi",
              tag: `(a) Severity Φ_i(t) (Φ_off = ${thresholdOff.toFixed(2)})`,
              yLabel: "Φ_i",
              fixedYRange: [0, 1.08],
              height: 210,
              referenceLines: [
                {
                  y: thresholdOff,
                  color: PAPER_COLORS.primaryBlue,
                  dash: PAPER_DASH.limitDash,
                },
              ],
              traces: seriesList.map((sr, i) => ({
                id: sr.ibrId,
                label: sr.ibrId,
                t: sr.t,
                y: sr.s,
                color: MULTI_TRACE_PALETTE[i % MULTI_TRACE_PALETTE.length].color,
                dash: MULTI_TRACE_PALETTE[i % MULTI_TRACE_PALETTE.length].dash,
              })),
            },
          ]}
        />
      </div>
    );
  }

  const nIbr = Math.max(1, seriesList.length);
  const p000 = isoProject(xMin, 0, 0);
  const p100 = isoProject(xMax, 0, 0);
  const p110 = isoProject(xMax, nIbr - 1, 0);
  const p010 = isoProject(xMin, nIbr - 1, 0);
  const p001 = isoProject(xMin, 0, 1);

  const th00 = isoProject(xMin, 0, thresholdOff);
  const th10 = isoProject(xMax, 0, thresholdOff);
  const th11 = isoProject(xMax, nIbr - 1, thresholdOff);
  const th01 = isoProject(xMin, nIbr - 1, thresholdOff);

  return (
    <div className="paper-plot-frame flex flex-col">
      <div className="px-4 py-2.5 border-b border-[#DCE6F4] flex flex-wrap items-center justify-between gap-2">
        <div className="flex items-center gap-2">
          <span className="text-xs font-bold text-[#0F2557] uppercase tracking-wider">
            (a) Severity Index Φ<sub>i</sub>(t) — 3D Isometric View
          </span>
          <span className="px-2 py-0.5 rounded bg-[#EFF6FF] text-[#1D4ED8] font-mono text-[11px] font-semibold">
            {severitySource === "exact" ? "Exact Trace" : "Reconstructed"}
          </span>
        </div>

        <div className="flex items-center gap-1.5">
          <button
            type="button"
            onClick={() => setView3D(false)}
            className="h-7 px-2.5 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-xs font-semibold text-[#1D4ED8]"
          >
            สลับเป็น 2D Overlay
          </button>
          <button
            type="button"
            onClick={() => svg3dRef.current && exportSvgElement(svg3dRef.current, `${exportName}_3d.svg`)}
            className="h-7 px-2.5 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-xs font-medium text-[#0F2557] flex items-center gap-1"
          >
            <Download className="w-3.5 h-3.5 text-[#1D4ED8]" />
            SVG
          </button>
          <button
            type="button"
            onClick={() => svg3dRef.current && exportSvgToPng(svg3dRef.current, `${exportName}_3d.png`, 3)}
            className="h-7 px-2.5 rounded-md border border-[#1D4ED8] bg-[#1D4ED8] hover:bg-[#1E40AF] text-xs font-medium text-white flex items-center gap-1"
          >
            <ImageIcon className="w-3.5 h-3.5" />
            PNG 300dpi
          </button>
        </div>
      </div>

      <div className="p-4 bg-white rounded-b-xl">
        <svg
          ref={svg3dRef}
          viewBox={`0 0 ${W} ${H}`}
          className="w-full max-w-[780px] mx-auto h-auto block font-paper"
          style={{ background: "#FFFFFF" }}
        >
          {/* Header Legend matching Fig. 7(a) */}
          <text x={W / 2 - 40} y={24} textAnchor="middle" fontSize={14} fontWeight="bold" fill="#000000">
            (a) Index (3D)
          </text>
          <text x={W - 45} y={24} textAnchor="end" fontSize={12.5} fill="#000000">
            <SvgMathSpans text={`Φ_off = ${thresholdOff.toFixed(2)}`} baseFontSize={12.5} />
          </text>
          <g transform={`translate(${W / 2 - (seriesList.length * 64) / 2}, 36)`}>
            {seriesList.map((sr, i) => {
              const sty = MULTI_TRACE_PALETTE[i % MULTI_TRACE_PALETTE.length];
              return (
                <g key={sr.ibrId} transform={`translate(${i * 66}, 0)`}>
                  <line
                    x1={0}
                    y1={6}
                    x2={18}
                    y2={6}
                    stroke={sty.color}
                    strokeWidth={1.8}
                    strokeDasharray={sty.dash.join(",")}
                  />
                  <text x={22} y={10} fontSize={11.5} fill="#000000">
                    {sr.ibrId}
                  </text>
                </g>
              );
            })}
          </g>

          {/* Base plane & Z grid ticks */}
          <polygon
            points={`${p000.sx},${p000.sy} ${p100.sx},${p100.sy} ${p110.sx},${p110.sy} ${p010.sx},${p010.sy}`}
            fill="#FAFBFD"
            stroke="#000000"
            strokeWidth={1.2}
          />
          {[0, 0.5, 1].map((z) => {
            const pL = isoProject(xMin, 0, z);
            const pB = isoProject(xMin, nIbr - 1, z);
            const pR = isoProject(xMax, nIbr - 1, z);
            return (
              <g key={z}>
                <line x1={pL.sx} y1={pL.sy} x2={pB.sx} y2={pB.sy} stroke="#D0D0D0" strokeWidth={0.8} strokeDasharray="3,3" />
                <line x1={pB.sx} y1={pB.sy} x2={pR.sx} y2={pR.sy} stroke="#D0D0D0" strokeWidth={0.8} strokeDasharray="3,3" />
                <line x1={pL.sx} y1={pL.sy} x2={pL.sx - 5} y2={pL.sy} stroke="#000000" strokeWidth={1.1} />
                <text x={pL.sx - 8} y={pL.sy + 4} textAnchor="end" fontSize={11.5} fill="#000000">
                  {z}
                </text>
              </g>
            );
          })}
          <line x1={p000.sx} y1={p000.sy} x2={p001.sx} y2={p001.sy} stroke="#000000" strokeWidth={1.3} />
          <text x={p001.sx - 28} y={(p000.sy + p001.sy) / 2} textAnchor="middle" fontSize={13} fontWeight="bold" fill="#000000">
            <SvgMathSpans text="Φ_i" baseFontSize={13} />
          </text>

          {/* Threshold plane outline Φ_off */}
          <polygon
            points={`${th00.sx},${th00.sy} ${th10.sx},${th10.sy} ${th11.sx},${th11.sy} ${th01.sx},${th01.sy}`}
            fill="rgba(0,0,204,0.03)"
            stroke={PAPER_COLORS.primaryBlue}
            strokeWidth={1.1}
            strokeDasharray="5,4"
          />

          {/* Traces from back (nIbr-1) to front (0) */}
          {seriesList
            .map((sr, i) => ({ sr, i }))
            .reverse()
            .map(({ sr, i }) => {
              const sty = MULTI_TRACE_PALETTE[i % MULTI_TRACE_PALETTE.length];
              const lblPos = isoProject(xMin, i, 0);
              const n = Math.min(sr.t.length, sr.s.length);
              const pts: string[] = [];
              const stride = Math.max(1, Math.floor(n / 700));
              for (let k = 0; k < n; k += stride) {
                const tv = sr.t[k];
                const sv = sr.s[k];
                if (!Number.isFinite(tv) || !Number.isFinite(sv)) continue;
                const { sx, sy } = isoProject(tv, i, sv);
                pts.push(`${pts.length === 0 ? "M" : "L"}${sx.toFixed(1)},${sy.toFixed(1)}`);
              }
              return (
                <g key={sr.ibrId}>
                  <text x={lblPos.sx - 8} y={lblPos.sy + 14} textAnchor="end" fontSize={11.5} fill="#000000">
                    {sr.ibrId}
                  </text>
                  {pts.length > 1 && (
                    <path
                      d={pts.join(" ")}
                      fill="none"
                      stroke={sty.color}
                      strokeWidth={1.5}
                      strokeDasharray={sty.dash.join(",")}
                    />
                  )}
                </g>
              );
            })}

          {/* Front Time Label */}
          <text x={(p000.sx + p100.sx) / 2} y={p000.sy + 26} textAnchor="middle" fontSize={12.5} fontWeight="bold" fill="#000000">
            Time t (s) [{xMin.toFixed(0)} – {xMax.toFixed(0)} s]
          </text>
        </svg>
      </div>
    </div>
  );
}
