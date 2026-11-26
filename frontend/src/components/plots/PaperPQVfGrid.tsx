"use client";

import React, { useEffect, useMemo, useRef, useState } from "react";
import { Download, Image as ImageIcon, RotateCcw } from "lucide-react";
import { SvgMathSpans } from "@/lib/paper-math";
import { PAPER_COLORS, computeNiceTicks, formatTickNumber } from "@/lib/paper-theme";
import {
  buildPaperPanelsSvg,
  downloadSvgString,
  exportContainerToPng,
  type VectorExportPanel,
} from "@/lib/svg-export";
import type { ModeInterval } from "@/lib/types";
import type { StackEventLine, StackTrace } from "@/components/plots/PaperTimeSeriesStack";

export interface PQVfPanelData {
  tag: string;
  yLabel: string;
  traces: StackTrace[];
  fixedYRange?: [number, number] | null;
  haltedAtT?: number | null;
}

interface PaperPQVfGridProps {
  deviceLabel: string;
  panels: [PQVfPanelData, PQVfPanelData, PQVfPanelData, PQVfPanelData];
  gfmIntervals: ModeInterval[];
  events?: StackEventLine[];
  xMin: number;
  xMax: number;
  isZoomed?: boolean;
  onZoomXRange?: (newMin: number, newMax: number) => void;
  onResetZoom?: () => void;
  hasBaseline?: boolean;
  exportName?: string;
}

function MiniPQVfPanel({
  data,
  gfmIntervals,
  events,
  xMin,
  xMax,
  onZoomXRange,
  hoverT,
  onHoverT,
}: {
  data: PQVfPanelData;
  gfmIntervals: ModeInterval[];
  events: StackEventLine[];
  xMin: number;
  xMax: number;
  onZoomXRange?: (a: number, b: number) => void;
  hoverT: number | null;
  onHoverT: (t: number | null) => void;
}) {
  const canvasRef = useRef<HTMLCanvasElement | null>(null);
  const [dragStart, setDragStart] = useState<number | null>(null);
  const [dragCur, setDragCur] = useState<number | null>(null);

  const W = 430;
  const H = 236;
  const L = 64;
  const R = 16;
  const ribbonTop = 10;
  const ribbonH = 14;
  const top = 34;
  const ph = 152;
  const pw = W - L - R;

  const [yMin, yMax] = useMemo(() => {
    if (data.fixedYRange) return data.fixedYRange;
    let lo = Infinity;
    let hi = -Infinity;
    for (const tr of data.traces) {
      for (let i = 0; i < tr.y.length; i++) {
        const v = tr.y[i];
        if (Number.isFinite(v)) {
          if (v < lo) lo = v;
          if (v > hi) hi = v;
        }
      }
    }
    if (!Number.isFinite(lo) || !Number.isFinite(hi)) return [0, 1];
    const span = hi - lo;
    const pad = span > 1e-9 ? span * 0.12 : 0.2;
    return [lo - pad, hi + pad];
  }, [data]);

  const xTicks = useMemo(() => computeNiceTicks(xMin, xMax, 5), [xMin, xMax]);
  const yTicks = useMemo(() => computeNiceTicks(yMin, yMax, 5), [yMin, yMax]);
  const mapX = (t: number) => L + ((t - xMin) / Math.max(xMax - xMin, 1e-12)) * pw;
  const mapY = (y: number) => top + ph - ((y - yMin) / Math.max(yMax - yMin, 1e-12)) * ph;

  useEffect(() => {
    const c = canvasRef.current;
    if (!c) return;
    const dpr = typeof window !== "undefined" ? Math.min(window.devicePixelRatio || 1, 2.5) : 1;
    c.width = Math.round(pw * dpr);
    c.height = Math.round(ph * dpr);
    const ctx = c.getContext("2d");
    if (!ctx) return;
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.fillStyle = "#FFFFFF";
    ctx.fillRect(0, 0, pw, ph);

    const toPx = (t: number) => ((t - xMin) / Math.max(xMax - xMin, 1e-12)) * pw;
    const toPy = (y: number) => ph - ((y - yMin) / Math.max(yMax - yMin, 1e-12)) * ph;

    // Grid
    ctx.save();
    ctx.strokeStyle = PAPER_COLORS.gridGray;
    ctx.lineWidth = 0.85;
    ctx.setLineDash([4, 3]);
    for (const xt of xTicks) {
      const x = toPx(xt);
      ctx.beginPath();
      ctx.moveTo(x, 0);
      ctx.lineTo(x, ph);
      ctx.stroke();
    }
    for (const yt of yTicks) {
      const y = toPy(yt);
      ctx.beginPath();
      ctx.moveTo(0, y);
      ctx.lineTo(pw, y);
      ctx.stroke();
    }
    ctx.restore();

    // Events
    for (const ev of events) {
      if (ev.t < xMin || ev.t > xMax) continue;
      ctx.save();
      ctx.strokeStyle = ev.color;
      ctx.lineWidth = 1.4;
      ctx.setLineDash(ev.dash);
      const ex = toPx(ev.t);
      ctx.beginPath();
      ctx.moveTo(ex, 0);
      ctx.lineTo(ex, ph);
      ctx.stroke();
      ctx.restore();
    }

    // Curves
    ctx.save();
    ctx.beginPath();
    ctx.rect(0, 0, pw, ph);
    ctx.clip();
    for (const tr of data.traces) {
      const n = Math.min(tr.t.length, tr.y.length);
      ctx.strokeStyle = tr.color;
      ctx.lineWidth = tr.lineWidth ?? 1.75;
      ctx.setLineDash(tr.dash ?? []);
      ctx.beginPath();
      let drawing = false;
      for (let i = 0; i < n; i++) {
        const tv = tr.t[i];
        const yv = tr.y[i];
        if (!Number.isFinite(tv) || !Number.isFinite(yv)) {
          drawing = false;
          continue;
        }
        const px = toPx(tv);
        const py = toPy(yv);
        if (!drawing) {
          ctx.moveTo(px, py);
          drawing = true;
        } else {
          ctx.lineTo(px, py);
        }
      }
      ctx.stroke();
    }
    if (data.haltedAtT !== undefined && data.haltedAtT !== null && data.haltedAtT >= xMin && data.haltedAtT <= xMax) {
      const hx = toPx(data.haltedAtT);
      ctx.setLineDash([3, 3]);
      ctx.strokeStyle = "#000000";
      ctx.lineWidth = 1.2;
      ctx.beginPath();
      ctx.moveTo(hx, 0);
      ctx.lineTo(hx, ph);
      ctx.stroke();
    }
    ctx.restore();
  }, [data, xMin, xMax, yMin, yMax, events, pw, ph, xTicks, yTicks]);

  const clientToSvgX = (clientX: number, rect: DOMRect) =>
    Math.max(L, Math.min(L + pw, ((clientX - rect.left) / Math.max(rect.width, 1)) * W));

  const svgXToT = (sx: number) => xMin + ((sx - L) / Math.max(pw, 1)) * (xMax - xMin);

  return (
    <div
      className="relative w-full cursor-crosshair"
      style={{ aspectRatio: `${W} / ${H}` }}
      onMouseMove={(e) => {
        const sx = clientToSvgX(e.clientX, e.currentTarget.getBoundingClientRect());
        onHoverT(svgXToT(sx));
        if (dragStart !== null) setDragCur(sx);
      }}
      onMouseLeave={() => {
        onHoverT(null);
        setDragStart(null);
        setDragCur(null);
      }}
      onMouseDown={(e) => {
        if (!onZoomXRange || e.button !== 0) return;
        const sx = clientToSvgX(e.clientX, e.currentTarget.getBoundingClientRect());
        setDragStart(sx);
        setDragCur(sx);
      }}
      onMouseUp={() => {
        if (dragStart !== null && dragCur !== null && onZoomXRange && Math.abs(dragCur - dragStart) > 10) {
          const t1 = svgXToT(Math.min(dragStart, dragCur));
          const t2 = svgXToT(Math.max(dragStart, dragCur));
          if (t2 - t1 > 1e-4) onZoomXRange(t1, t2);
        }
        setDragStart(null);
        setDragCur(null);
      }}
    >
      <canvas
        ref={canvasRef}
        style={{
          position: "absolute",
          left: `${(L / W) * 100}%`,
          top: `${(top / H) * 100}%`,
          width: `${(pw / W) * 100}%`,
          height: `${(ph / H) * 100}%`,
          display: "block",
        }}
      />
      <svg viewBox={`0 0 ${W} ${H}`} className="w-full h-full block relative z-10 pointer-events-none select-none font-paper">
        {/* Top GFM interval bar (exact style from ieee14_IBR2_PQVf.gp) */}
        <text x={L - 7} y={ribbonTop + 11} textAnchor="end" fontSize={10.5} fill="#000000">
          GFM
        </text>
        <rect x={L} y={ribbonTop} width={pw} height={ribbonH} fill="#FFFFFF" stroke="#000000" strokeWidth={1.3} />
        {gfmIntervals.map((iv, k) => {
          const x1 = Math.max(L, Math.min(L + pw, mapX(iv.start_t)));
          const x2 = Math.max(L, Math.min(L + pw, mapX(iv.end_t)));
          return x2 > x1 ? (
            <rect key={k} x={x1} y={ribbonTop} width={x2 - x1} height={ribbonH} fill={PAPER_COLORS.primaryBlue} />
          ) : null;
        })}

        {/* Drag selection */}
        {dragStart !== null && dragCur !== null && (
          <rect
            x={Math.min(dragStart, dragCur)}
            y={top}
            width={Math.abs(dragCur - dragStart)}
            height={ph}
            fill="rgba(29,78,216,0.14)"
            stroke="#1D4ED8"
            strokeWidth={1.1}
          />
        )}

        {/* Hover line */}
        {hoverT !== null && hoverT >= xMin && hoverT <= xMax && (
          <line
            x1={mapX(hoverT)}
            y1={top}
            x2={mapX(hoverT)}
            y2={top + ph}
            stroke="#1D4ED8"
            strokeWidth={1.0}
            strokeDasharray="3,2"
          />
        )}

        {/* L-border + Outward Ticks */}
        <polyline points={`${L},${top} ${L},${top + ph} ${L + pw},${top + ph}`} fill="none" stroke="#000000" strokeWidth={1.45} />
        {yTicks.map((yt) => {
          const y = mapY(yt);
          return (
            <g key={`y-${yt}`}>
              <line x1={L} y1={y} x2={L - 4.5} y2={y} stroke="#000000" strokeWidth={1.15} />
              <text x={L - 7} y={y + 3.5} textAnchor="end" fontSize={10.5} fill="#000000" className="tabular-nums">
                {formatTickNumber(yt)}
              </text>
            </g>
          );
        })}
        {xTicks.map((xt) => {
          const x = mapX(xt);
          return (
            <g key={`x-${xt}`}>
              <line x1={x} y1={top + ph} x2={x} y2={top + ph + 4.5} stroke="#000000" strokeWidth={1.15} />
              <text x={x} y={top + ph + 16} textAnchor="middle" fontSize={10.5} fill="#000000" className="tabular-nums">
                {formatTickNumber(xt)}
              </text>
            </g>
          );
        })}

        {/* Axis labels & subcaption (a)-(d) */}
        <text
          transform={`rotate(-90 16 ${top + ph / 2})`}
          x={16}
          y={top + ph / 2}
          textAnchor="middle"
          fontSize={12}
          fontWeight="bold"
          fill="#000000"
        >
          <SvgMathSpans text={data.yLabel} baseFontSize={12} />
        </text>
        <text x={L + pw / 2} y={top + ph + 31} textAnchor="middle" fontSize={11.5} fill="#000000">
          Time (s)
        </text>
        <text x={L + pw / 2} y={H - 3} textAnchor="middle" fontSize={12.5} fontWeight="bold" fill="#000000">
          <SvgMathSpans text={data.tag} baseFontSize={12.5} />
        </text>
      </svg>
    </div>
  );
}

export function PaperPQVfGrid({
  deviceLabel,
  panels,
  gfmIntervals,
  events = [],
  xMin,
  xMax,
  isZoomed = false,
  onZoomXRange,
  onResetZoom,
  hasBaseline = false,
  exportName = "pqvf_paper",
}: PaperPQVfGridProps) {
  const containerRef = useRef<HTMLDivElement | null>(null);
  const [hoverT, setHoverT] = useState<number | null>(null);

  const legendItems = useMemo(() => {
    const items: Array<{ label: string; color: string; swatch?: "line" | "box" }> = [
      { label: `${deviceLabel} Primary Run`, color: PAPER_COLORS.primaryBlue, swatch: "line" },
    ];
    if (hasBaseline) {
      items.push({ label: "Fixed GFL Baseline", color: PAPER_COLORS.baselineGray, swatch: "line" });
    }
    items.push({ label: "GFM interval", color: PAPER_COLORS.primaryBlue, swatch: "box" });
    return items;
  }, [deviceLabel, hasBaseline]);

  const handleExportSvg = () => {
    const vecPanels: VectorExportPanel[] = panels.map((p) => {
      let lo = Infinity;
      let hi = -Infinity;
      for (const tr of p.traces) {
        for (let i = 0; i < tr.y.length; i++) {
          const v = tr.y[i];
          if (Number.isFinite(v)) {
            if (v < lo) lo = v;
            if (v > hi) hi = v;
          }
        }
      }
      if (!Number.isFinite(lo) || !Number.isFinite(hi)) {
        lo = 0;
        hi = 1;
      }
      const pad = Math.max(0.1, (hi - lo) * 0.12);
      return {
        panelTag: p.tag,
        yLabel: p.yLabel,
        yMin: p.fixedYRange ? p.fixedYRange[0] : lo - pad,
        yMax: p.fixedYRange ? p.fixedYRange[1] : hi + pad,
        traces: p.traces,
        haltedAtT: p.haltedAtT,
        topGfmIntervals: gfmIntervals,
      };
    });
    const svgStr = buildPaperPanelsSvg({
      panels: vecPanels,
      xMin,
      xMax,
      xLabel: "Time (s)",
      events: events.map((ev) => ({ t: ev.t, color: ev.color, dash: ev.dash })),
      legendItems,
    });
    downloadSvgString(svgStr, `${exportName}.svg`);
  };

  return (
    <div className="paper-plot-frame flex flex-col">
      <div className="px-4 py-2.5 border-b border-[#DCE6F4] flex flex-wrap items-center justify-between gap-2">
        <div className="flex items-center gap-2">
          <span className="text-xs font-bold text-[#0F2557] uppercase tracking-wider">
            2×2 Device P, Q, V, f Telemetry
          </span>
          <span className="px-2 py-0.5 rounded bg-[#EFF6FF] text-[#1D4ED8] font-mono text-[11px] font-semibold">
            {deviceLabel}
          </span>
        </div>

        <div className="flex items-center gap-1.5">
          {isZoomed && onResetZoom && (
            <button
              type="button"
              onClick={onResetZoom}
              className="h-7 px-2.5 rounded-md border border-[#BFDBFE] bg-[#EFF6FF] text-xs font-semibold text-[#1D4ED8] flex items-center gap-1"
            >
              <RotateCcw className="w-3 h-3" />
              รีเซ็ต Zoom
            </button>
          )}
          <button
            type="button"
            onClick={handleExportSvg}
            className="h-7 px-2.5 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-xs font-medium text-[#0F2557] flex items-center gap-1"
          >
            <Download className="w-3.5 h-3.5 text-[#1D4ED8]" />
            SVG
          </button>
          <button
            type="button"
            onClick={() => containerRef.current && exportContainerToPng(containerRef.current, `${exportName}.png`, 3)}
            className="h-7 px-2.5 rounded-md border border-[#1D4ED8] bg-[#1D4ED8] hover:bg-[#1E40AF] text-xs font-medium text-white flex items-center gap-1"
          >
            <ImageIcon className="w-3.5 h-3.5" />
            PNG 300dpi
          </button>
        </div>
      </div>

      <div ref={containerRef} className="p-4 bg-white rounded-b-xl space-y-3">
        {/* Top Full-Width Paper Legend Box */}
        <div className="flex justify-center">
          <div className="inline-flex flex-wrap items-center gap-6 px-5 py-1.5 border border-[#000000] bg-white font-paper text-xs text-[#000000]">
            <div className="flex items-center gap-2">
              <span className="inline-block w-6 h-0.5 bg-[#0000CC]" />
              <span>{deviceLabel} Primary Run</span>
            </div>
            {hasBaseline && (
              <div className="flex items-center gap-2">
                <span className="inline-block w-6 h-0.5 bg-[#7A7A7A]" />
                <span>Fixed GFL Baseline</span>
              </div>
            )}
            <div className="flex items-center gap-2">
              <span className="inline-block w-4 h-2.5 bg-[#0000CC] border border-[#000000]" />
              <span>GFM interval</span>
            </div>
          </div>
        </div>

        {/* 2x2 Panel Grid */}
        <div className="grid grid-cols-1 lg:grid-cols-2 gap-4">
          {panels.map((p, idx) => (
            <MiniPQVfPanel
              key={idx}
              data={p}
              gfmIntervals={gfmIntervals}
              events={events}
              xMin={xMin}
              xMax={xMax}
              onZoomXRange={onZoomXRange}
              hoverT={hoverT}
              onHoverT={setHoverT}
            />
          ))}
        </div>
      </div>
    </div>
  );
}
