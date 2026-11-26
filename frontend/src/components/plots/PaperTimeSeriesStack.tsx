"use client";

import React, { useEffect, useMemo, useRef, useState } from "react";
import { Download, Image as ImageIcon, RotateCcw } from "lucide-react";
import { HtmlMathText, SvgMathSpans } from "@/lib/paper-math";
import { PAPER_COLORS, PAPER_DASH, computeNiceTicks, formatTickNumber } from "@/lib/paper-theme";
import {
  buildPaperPanelsSvg,
  downloadSvgString,
  exportContainerToPng,
  type VectorExportEvent,
  type VectorExportPanel,
} from "@/lib/svg-export";
import type { ModeInterval } from "@/lib/types";

export interface StackTrace {
  id: string;
  label: string;
  t: ArrayLike<number>;
  y: ArrayLike<number>;
  color: string;
  dash?: number[];
  lineWidth?: number;
}

export interface StackReferenceLine {
  y: number;
  label?: string;
  color: string;
  dash?: number[];
}

export interface StackPanelSpec {
  id: string;
  tag: string;
  yLabel: string;
  traces: StackTrace[];
  referenceLines?: StackReferenceLine[];
  fixedYRange?: [number, number] | null;
  haltedAtT?: number | null;
  height?: number;
}

export interface StackEventLine {
  t: number;
  label?: string;
  color: string;
  dash: number[];
}

interface PaperTimeSeriesStackProps {
  title?: string;
  panels: StackPanelSpec[];
  modeGantt?: {
    tag: string;
    ibrIds: string[];
    intervals: ModeInterval[];
  } | null;
  events?: StackEventLine[];
  legendItems?: Array<{ label: string; color: string; swatch?: "line" | "box"; dash?: number[] }>;
  xMin: number;
  xMax: number;
  xLabel?: string;
  isZoomed?: boolean;
  onZoomXRange?: (newMin: number, newMax: number) => void;
  onResetZoom?: () => void;
  exportName?: string;
}

function findNearestIndex(tArr: ArrayLike<number>, target: number): number {
  const n = tArr.length;
  if (n === 0) return -1;
  let lo = 0;
  let hi = n - 1;
  while (lo < hi) {
    const mid = (lo + hi) >> 1;
    if (tArr[mid] < target) lo = mid + 1;
    else hi = mid;
  }
  if (lo > 0 && Math.abs(tArr[lo - 1] - target) < Math.abs(tArr[lo] - target)) {
    return lo - 1;
  }
  return lo;
}

function computePanelBounds(panel: StackPanelSpec): [number, number] {
  if (panel.fixedYRange) return panel.fixedYRange;
  let lo = Infinity;
  let hi = -Infinity;
  for (const tr of panel.traces) {
    for (let i = 0; i < tr.y.length; i++) {
      const v = tr.y[i];
      if (Number.isFinite(v)) {
        if (v < lo) lo = v;
        if (v > hi) hi = v;
      }
    }
  }
  for (const rl of panel.referenceLines ?? []) {
    if (Number.isFinite(rl.y)) {
      if (rl.y < lo) lo = rl.y;
      if (rl.y > hi) hi = rl.y;
    }
  }
  if (!Number.isFinite(lo) || !Number.isFinite(hi)) return [0, 1];
  const span = hi - lo;
  const pad = span > 1e-9 ? span * 0.1 : Math.max(0.2, Math.abs(lo) * 0.1 + 0.1);
  return [lo - pad, hi + pad];
}

function WaveformPanelCanvas({
  panel,
  xMin,
  xMax,
  yMin,
  yMax,
  events,
  showXAxis,
  xLabel,
  hoverT,
  dragBox,
  plotW,
  leftMargin,
  rightMargin,
}: {
  panel: StackPanelSpec;
  xMin: number;
  xMax: number;
  yMin: number;
  yMax: number;
  events: StackEventLine[];
  showXAxis: boolean;
  xLabel: string;
  hoverT: number | null;
  dragBox: { x0: number; x1: number } | null;
  plotW: number;
  leftMargin: number;
  rightMargin: number;
}) {
  const canvasRef = useRef<HTMLCanvasElement | null>(null);
  const topM = 12;
  const botM = showXAxis ? 36 : 16;
  const ph = panel.height ?? 140;
  const totalH = topM + ph + botM;
  const totalW = leftMargin + plotW + rightMargin;

  const xTicks = useMemo(() => computeNiceTicks(xMin, xMax, 6), [xMin, xMax]);
  const yTicks = useMemo(() => computeNiceTicks(yMin, yMax, 5), [yMin, yMax]);

  const mapX = (t: number) => leftMargin + ((t - xMin) / Math.max(xMax - xMin, 1e-12)) * plotW;
  const mapY = (y: number) => topM + ph - ((y - yMin) / Math.max(yMax - yMin, 1e-12)) * ph;

  useEffect(() => {
    const canvas = canvasRef.current;
    if (!canvas) return;
    const dpr = typeof window !== "undefined" ? Math.min(window.devicePixelRatio || 1, 2.5) : 1;
    canvas.width = Math.round(plotW * dpr);
    canvas.height = Math.round(ph * dpr);
    const ctx = canvas.getContext("2d");
    if (!ctx) return;

    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, plotW, ph);
    ctx.fillStyle = "#FFFFFF";
    ctx.fillRect(0, 0, plotW, ph);

    const toPx = (t: number) => ((t - xMin) / Math.max(xMax - xMin, 1e-12)) * plotW;
    const toPy = (y: number) => ph - ((y - yMin) / Math.max(yMax - yMin, 1e-12)) * ph;

    // 1. Subtle Dashed Grid (#D0D0D0)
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
      ctx.lineTo(plotW, y);
      ctx.stroke();
    }
    ctx.restore();

    // 2. Vertical Events
    for (const ev of events) {
      if (ev.t < xMin || ev.t > xMax) continue;
      const x = toPx(ev.t);
      ctx.save();
      ctx.strokeStyle = ev.color;
      ctx.lineWidth = 1.45;
      ctx.setLineDash(ev.dash);
      ctx.beginPath();
      ctx.moveTo(x, 0);
      ctx.lineTo(x, ph);
      ctx.stroke();
      ctx.restore();
    }

    // 3. Reference Threshold Lines
    for (const rl of panel.referenceLines ?? []) {
      const y = toPy(rl.y);
      if (y < -4 || y > ph + 4) continue;
      ctx.save();
      ctx.strokeStyle = rl.color;
      ctx.lineWidth = 1.4;
      ctx.setLineDash(rl.dash ?? PAPER_DASH.limitDash);
      ctx.beginPath();
      ctx.moveTo(0, y);
      ctx.lineTo(plotW, y);
      ctx.stroke();
      ctx.restore();
    }

    // 4. Data Traces (clip strictly to plot box, break cleanly on NaN)
    ctx.save();
    ctx.beginPath();
    ctx.rect(0, 0, plotW, ph);
    ctx.clip();

    for (const tr of panel.traces) {
      const n = Math.min(tr.t.length, tr.y.length);
      if (n === 0) continue;
      ctx.strokeStyle = tr.color;
      ctx.lineWidth = tr.lineWidth ?? 1.7;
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

    // 5. Solver halt marker if LoS occurred (never padded!)
    if (panel.haltedAtT !== undefined && panel.haltedAtT !== null && panel.haltedAtT >= xMin && panel.haltedAtT <= xMax) {
      const hx = toPx(panel.haltedAtT);
      ctx.setLineDash([3, 3]);
      ctx.strokeStyle = "#000000";
      ctx.lineWidth = 1.25;
      ctx.beginPath();
      ctx.moveTo(hx, 0);
      ctx.lineTo(hx, ph);
      ctx.stroke();
      // Black cross mark 'x' at midpoint
      ctx.setLineDash([]);
      ctx.lineWidth = 2.0;
      const cy = ph * 0.5;
      ctx.beginPath();
      ctx.moveTo(hx - 5, cy - 5);
      ctx.lineTo(hx + 5, cy + 5);
      ctx.moveTo(hx + 5, cy - 5);
      ctx.lineTo(hx - 5, cy + 5);
      ctx.stroke();
    }
    ctx.restore();
  }, [panel, xMin, xMax, yMin, yMax, events, plotW, ph, xTicks, yTicks]);

  return (
    <div className="relative w-full" style={{ aspectRatio: `${totalW} / ${totalH}` }}>
      {/* Inner Canvas aligned cleanly inside margins using percentage */}
      <canvas
        ref={canvasRef}
        style={{
          position: "absolute",
          left: `${(leftMargin / totalW) * 100}%`,
          top: `${(topM / totalH) * 100}%`,
          width: `${(plotW / totalW) * 100}%`,
          height: `${(ph / totalH) * 100}%`,
          display: "block",
        }}
      />

      {/* Crisp SVG Axes, Ticks, Tag, Crosshair & Drag Zoom Selection */}
      <svg
        viewBox={`0 0 ${totalW} ${totalH}`}
        className="w-full h-full block relative z-10 pointer-events-none select-none font-paper"
      >
        {/* Drag zoom highlight */}
        {dragBox && (
          <rect
            x={Math.min(dragBox.x0, dragBox.x1)}
            y={topM}
            width={Math.abs(dragBox.x1 - dragBox.x0)}
            height={ph}
            fill="rgba(29, 78, 216, 0.14)"
            stroke="#1D4ED8"
            strokeWidth={1.2}
          />
        )}

        {/* Synchronized Hover Crosshair */}
        {hoverT !== null && hoverT >= xMin && hoverT <= xMax && (
          <line
            x1={mapX(hoverT)}
            y1={topM}
            x2={mapX(hoverT)}
            y2={topM + ph}
            stroke="#1D4ED8"
            strokeWidth={1.0}
            strokeDasharray="3,2"
          />
        )}

        {/* Halt badge text */}
        {panel.haltedAtT !== undefined && panel.haltedAtT !== null && panel.haltedAtT >= xMin && panel.haltedAtT <= xMax && (
          <text
            x={Math.min(leftMargin + plotW - 6, mapX(panel.haltedAtT) - 4)}
            y={topM + 14}
            textAnchor="end"
            fontSize={10.5}
            fontWeight="bold"
            fill="#000000"
          >
            {`× Halted ${panel.haltedAtT.toFixed(4)}s`}
          </text>
        )}

        {/* L-shaped border (left + bottom only, black 1.45px) */}
        <polyline
          points={`${leftMargin},${topM} ${leftMargin},${topM + ph} ${leftMargin + plotW},${topM + ph}`}
          fill="none"
          stroke="#000000"
          strokeWidth={1.45}
        />

        {/* Outward Y Ticks */}
        {yTicks.map((yt) => {
          const gy = mapY(yt);
          return (
            <g key={`yt-${yt}`}>
              <line x1={leftMargin} y1={gy} x2={leftMargin - 5} y2={gy} stroke="#000000" strokeWidth={1.2} />
              <text
                x={leftMargin - 8}
                y={gy + 4}
                textAnchor="end"
                fontSize={11.5}
                fill="#000000"
                className="tabular-nums"
              >
                {formatTickNumber(yt)}
              </text>
            </g>
          );
        })}

        {/* Outward X Ticks (show numbers on bottom panel, ticks on all) */}
        {xTicks.map((xt) => {
          const gx = mapX(xt);
          return (
            <g key={`xt-${xt}`}>
              <line x1={gx} y1={topM + ph} x2={gx} y2={topM + ph + 5} stroke="#000000" strokeWidth={1.2} />
              {showXAxis && (
                <text
                  x={gx}
                  y={topM + ph + 17}
                  textAnchor="middle"
                  fontSize={11.5}
                  fill="#000000"
                  className="tabular-nums"
                >
                  {formatTickNumber(xt)}
                </text>
              )}
            </g>
          );
        })}

        {/* Panel Tag (a), (b)... */}
        <rect
          x={leftMargin + 5}
          y={topM + 2}
          width={Math.min(plotW - 16, Math.max(46, panel.tag.length * 7.2 + 10))}
          height={17}
          rx={3}
          fill="rgba(255,255,255,0.88)"
        />
        <text x={leftMargin + 10} y={topM + 14} fontSize={12.5} fontWeight="bold" fill="#000000">
          <SvgMathSpans text={panel.tag} baseFontSize={12.5} />
        </text>

        {/* Rotated Y Label */}
        <text
          transform={`rotate(-90 22 ${topM + ph / 2})`}
          x={22}
          y={topM + ph / 2}
          textAnchor="middle"
          fontSize={13}
          fontWeight="bold"
          fill="#000000"
        >
          <SvgMathSpans text={panel.yLabel} baseFontSize={13} />
        </text>

        {/* Bottom X Label */}
        {showXAxis && (
          <text
            x={leftMargin + plotW / 2}
            y={totalH - 3}
            textAnchor="middle"
            fontSize={13}
            fontWeight="bold"
            fill="#000000"
          >
            {xLabel}
          </text>
        )}
      </svg>
    </div>
  );
}

export function PaperTimeSeriesStack({
  title,
  panels,
  modeGantt,
  events = [],
  legendItems,
  xMin,
  xMax,
  xLabel = "Time t (s)",
  isZoomed = false,
  onZoomXRange,
  onResetZoom,
  exportName = "time_series_paper",
}: PaperTimeSeriesStackProps) {
  const containerRef = useRef<HTMLDivElement | null>(null);
  const [hoverT, setHoverT] = useState<number | null>(null);
  const [dragStartX, setDragStartX] = useState<number | null>(null);
  const [dragCurX, setDragCurX] = useState<number | null>(null);

  const totalW = 860;
  const leftMargin = 82;
  const rightMargin = 24;
  const plotW = totalW - leftMargin - rightMargin;

  const boundsList = useMemo(() => panels.map(computePanelBounds), [panels]);

  const toPlotX = (clientX: number, rect: DOMRect): number => {
    const svgX = ((clientX - rect.left) / Math.max(rect.width, 1)) * totalW;
    return Math.max(leftMargin, Math.min(leftMargin + plotW, svgX));
  };

  const xToTime = (svgX: number): number => {
    const frac = (svgX - leftMargin) / Math.max(plotW, 1);
    return xMin + frac * (xMax - xMin);
  };

  const handleMouseMove = (e: React.MouseEvent<HTMLDivElement>) => {
    const rect = e.currentTarget.getBoundingClientRect();
    const sx = toPlotX(e.clientX, rect);
    setHoverT(xToTime(sx));
    if (dragStartX !== null) {
      setDragCurX(sx);
    }
  };

  const handleMouseDown = (e: React.MouseEvent<HTMLDivElement>) => {
    if (!onZoomXRange || e.button !== 0) return;
    const rect = e.currentTarget.getBoundingClientRect();
    const sx = toPlotX(e.clientX, rect);
    setDragStartX(sx);
    setDragCurX(sx);
  };

  const handleMouseUp = () => {
    if (dragStartX !== null && dragCurX !== null && onZoomXRange) {
      const dx = Math.abs(dragCurX - dragStartX);
      if (dx > 12) {
        const t1 = xToTime(Math.min(dragStartX, dragCurX));
        const t2 = xToTime(Math.max(dragStartX, dragCurX));
        if (t2 - t1 > 1e-4) {
          onZoomXRange(t1, t2);
        }
      }
    }
    setDragStartX(null);
    setDragCurX(null);
  };

  const handleExportSvg = () => {
    const vecPanels: VectorExportPanel[] = panels.map((p, idx) => ({
      panelTag: p.tag,
      yLabel: p.yLabel,
      yMin: boundsList[idx][0],
      yMax: boundsList[idx][1],
      traces: p.traces,
      haltedAtT: p.haltedAtT,
    }));
    const vecEvents: VectorExportEvent[] = events.map((ev) => ({
      t: ev.t,
      color: ev.color,
      dash: ev.dash,
    }));
    const svgStr = buildPaperPanelsSvg({
      panels: vecPanels,
      xMin,
      xMax,
      xLabel,
      events: vecEvents,
      legendItems,
    });
    downloadSvgString(svgStr, `${exportName}.svg`);
  };

  const handleExportPng = () => {
    if (containerRef.current) {
      exportContainerToPng(containerRef.current, `${exportName}.png`, 3);
    }
  };

  // Hover readout values
  const hoverReadouts = useMemo(() => {
    if (hoverT === null) return [];
    return panels.map((p) => {
      const vals = p.traces.map((tr) => {
        const idx = findNearestIndex(tr.t, hoverT);
        const yv = idx >= 0 ? tr.y[idx] : NaN;
        return { label: tr.label, color: tr.color, val: yv };
      });
      return { id: p.id, tag: p.tag, vals };
    });
  }, [hoverT, panels]);

  const ganttRows = modeGantt?.ibrIds.length ?? 0;
  const ganttH = ganttRows > 0 ? Math.max(46, 22 + ganttRows * 16) : 0;
  const dragBox = dragStartX !== null && dragCurX !== null ? { x0: dragStartX, x1: dragCurX } : null;

  return (
    <div className="paper-plot-frame flex flex-col">
      {/* Control Header */}
      <div className="px-4 py-2.5 border-b border-[#DCE6F4] flex flex-wrap items-center justify-between gap-2">
        <div className="flex items-center gap-2">
          <span className="text-xs font-bold text-[#0F2557] uppercase tracking-wider">
            {title ?? "Paper Time-Domain Overview"}
          </span>
          <span className="text-[11px] text-[#64748B] font-mono hidden sm:inline">
            [{xMin.toFixed(2)} – {xMax.toFixed(2)} s] · ลากบนกราฟเพื่อ Zoom
          </span>
        </div>

        <div className="flex items-center gap-1.5">
          {isZoomed && onResetZoom && (
            <button
              type="button"
              onClick={onResetZoom}
              className="h-7 px-2.5 rounded-md border border-[#BFDBFE] bg-[#EFF6FF] hover:bg-[#DBEAFE] text-xs font-semibold text-[#1D4ED8] flex items-center gap-1"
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
            onClick={handleExportPng}
            className="h-7 px-2.5 rounded-md border border-[#1D4ED8] bg-[#1D4ED8] hover:bg-[#1E40AF] text-xs font-medium text-white flex items-center gap-1"
          >
            <ImageIcon className="w-3.5 h-3.5" />
            PNG 300dpi
          </button>
        </div>
      </div>

      {/* Pure White Exportable Figure Stack */}
      <div ref={containerRef} className="p-3 bg-white rounded-b-xl">
        {/* Top Paper Legend Box */}
        {legendItems && legendItems.length > 0 && (
          <div className="mb-1.5 flex justify-center">
            <div className="inline-flex flex-wrap items-center gap-5 px-4 py-1 border border-[#000000] bg-white font-paper text-xs text-[#000000]">
              {legendItems.map((it, idx) => (
                <div key={idx} className="flex items-center gap-2">
                  {it.swatch === "box" ? (
                    <span
                      className="inline-block w-4 h-2.5 border border-[#000000]"
                      style={{ backgroundColor: it.color }}
                    />
                  ) : (
                    <svg width="24" height="10" className="overflow-visible">
                      <line
                        x1="0"
                        y1="5"
                        x2="24"
                        y2="5"
                        stroke={it.color}
                        strokeWidth={2}
                        strokeDasharray={it.dash?.join(",")}
                      />
                    </svg>
                  )}
                  <span className="font-medium">
                    <HtmlMathText text={it.label} />
                  </span>
                </div>
              ))}
            </div>
          </div>
        )}

        {/* Interactive Stacked Plot Region */}
        <div
          onMouseMove={handleMouseMove}
          onMouseLeave={() => {
            setHoverT(null);
            setDragStartX(null);
            setDragCurX(null);
          }}
          onMouseDown={handleMouseDown}
          onMouseUp={handleMouseUp}
          className={onZoomXRange ? "cursor-crosshair" : ""}
        >
          {/* Optional Mode Gantt Panel (b) Mode m_i(t) */}
          {modeGantt && modeGantt.ibrIds.length > 0 && (
            <div className="w-full" style={{ aspectRatio: `${totalW} / ${ganttH + 14}` }}>
              <svg viewBox={`0 0 ${totalW} ${ganttH + 14}`} className="w-full h-full block font-paper select-none">
                <text x={leftMargin + 4} y={14} fontSize={12.5} fontWeight="bold" fill="#000000">
                  <SvgMathSpans text={modeGantt.tag} baseFontSize={12.5} />
                </text>
                {modeGantt.ibrIds.map((id, rIdx) => {
                  const rowY = 20 + rIdx * 16;
                  const rowH = 11;
                  const mapX = (t: number) =>
                    leftMargin + ((Math.max(xMin, Math.min(xMax, t)) - xMin) / Math.max(xMax - xMin, 1e-12)) * plotW;
                  const ivs = modeGantt.intervals.filter((iv) => iv.ibr_id === id && iv.mode === 1);
                  return (
                    <g key={id}>
                      <text x={leftMargin - 8} y={rowY + 9} textAnchor="end" fontSize={11} fill="#000000">
                        {id}
                      </text>
                      <rect
                        x={leftMargin}
                        y={rowY}
                        width={plotW}
                        height={rowH}
                        fill="#FFFFFF"
                        stroke="#94A3B8"
                        strokeWidth={0.85}
                      />
                      {ivs.map((iv, k) => {
                        const x1 = mapX(iv.start_t);
                        const x2 = mapX(iv.end_t);
                        return x2 > x1 ? (
                          <rect
                            key={k}
                            x={x1}
                            y={rowY}
                            width={x2 - x1}
                            height={rowH}
                            fill={PAPER_COLORS.primaryBlue}
                          />
                        ) : null;
                      })}
                    </g>
                  );
                })}
                {events.map((ev, i) =>
                  ev.t >= xMin && ev.t <= xMax ? (
                    <line
                      key={i}
                      x1={leftMargin + ((ev.t - xMin) / Math.max(xMax - xMin, 1e-12)) * plotW}
                      y1={18}
                      x2={leftMargin + ((ev.t - xMin) / Math.max(xMax - xMin, 1e-12)) * plotW}
                      y2={ganttH + 4}
                      stroke={ev.color}
                      strokeWidth={1.3}
                      strokeDasharray={ev.dash.join(",")}
                    />
                  ) : null
                )}
                {hoverT !== null && hoverT >= xMin && hoverT <= xMax && (
                  <line
                    x1={leftMargin + ((hoverT - xMin) / Math.max(xMax - xMin, 1e-12)) * plotW}
                    y1={18}
                    x2={leftMargin + ((hoverT - xMin) / Math.max(xMax - xMin, 1e-12)) * plotW}
                    y2={ganttH + 4}
                    stroke="#1D4ED8"
                    strokeWidth={1.0}
                    strokeDasharray="3,2"
                  />
                )}
              </svg>
            </div>
          )}

          {/* Waveform Panels */}
          {panels.map((p, idx) => (
            <WaveformPanelCanvas
              key={p.id}
              panel={p}
              xMin={xMin}
              xMax={xMax}
              yMin={boundsList[idx][0]}
              yMax={boundsList[idx][1]}
              events={events}
              showXAxis={idx === panels.length - 1}
              xLabel={xLabel}
              hoverT={hoverT}
              dragBox={dragBox}
              plotW={plotW}
              leftMargin={leftMargin}
              rightMargin={rightMargin}
            />
          ))}
        </div>

        {/* Synchronized Hover Readout Bar */}
        {hoverT !== null && hoverReadouts.length > 0 && (
          <div className="mt-2 px-3 py-1.5 rounded-lg bg-[#EFF6FF] border border-[#BFDBFE] flex flex-wrap items-center gap-x-5 gap-y-1 text-[11px] font-mono text-[#0F2557]">
            <span className="font-bold">t = {hoverT.toFixed(4)} s</span>
            {hoverReadouts.map((r) => (
              <span key={r.id} className="inline-flex items-center gap-1.5">
                <span className="font-semibold text-[#475569]">
                  <HtmlMathText text={r.tag} />
                </span>
                {r.vals.map((v, k) => (
                  <span key={k} style={{ color: v.color }}>
                    {Number.isFinite(v.val) ? v.val.toFixed(4) : "NaN"}
                    {k + 1 < r.vals.length ? " /" : ""}
                  </span>
                ))}
              </span>
            ))}
          </div>
        )}
      </div>
    </div>
  );
}
