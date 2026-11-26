"use client";

import React, { useMemo, useRef, useState } from "react";
import { Download, Image as ImageIcon } from "lucide-react";
import { exportSvgElement, exportSvgToPng } from "@/lib/svg-export";
import type { RootLocusStep, SssaModalMode } from "@/lib/types";

interface EigenvalueMapChartProps {
  modes: SssaModalMode[];
  selectedModeId: number | null;
  onSelectMode: (mode: SssaModalMode) => void;
  zetaTargetPct?: number;
  rootLocusSteps?: RootLocusStep[];
  activeStepIdx?: number | null;
  title?: string;
}

export function EigenvalueMapChart({
  modes,
  selectedModeId,
  onSelectMode,
  zetaTargetPct = 5.0,
  rootLocusSteps,
  activeStepIdx = null,
  title = "Small-Signal Eigenvalue Map (s-Plane) & Damping Cones",
}: EigenvalueMapChartProps) {
  const svgRef = useRef<SVGSVGElement | null>(null);
  const [focusMode, setFocusMode] = useState<"electromech" | "wide">("electromech");
  const [hoverInfo, setHoverInfo] = useState<string | null>(null);

  const W = 720;
  const H = 420;
  const pad = { l: 64, r: 26, t: 28, b: 48 };
  const plotW = W - pad.l - pad.r;
  const plotH = H - pad.t - pad.b;

  const bounds = useMemo(() => {
    if (focusMode === "electromech") {
      return { xMin: -10.0, xMax: 1.5, yMin: -4.0, yMax: 4.0 };
    }
    const sigmas = modes.map((m) => m.sigma).filter((s) => Number.isFinite(s) && s > -120);
    const freqs = modes.map((m) => m.omega / (2 * Math.PI)).filter((f) => Number.isFinite(f));
    const minS = Math.min(-15, ...(sigmas.length ? sigmas : [-15]));
    const maxS = Math.max(1.5, ...(sigmas.length ? sigmas : [1.5]));
    const maxF = Math.max(4.0, ...freqs.map((f) => Math.abs(f)));
    return {
      xMin: Math.max(-80, Math.floor(minS - 1)),
      xMax: Math.min(10, Math.ceil(maxS + 0.5)),
      yMin: -Math.min(45, Math.ceil(maxF * 1.1)),
      yMax: Math.min(45, Math.ceil(maxF * 1.1)),
    };
  }, [modes, focusMode]);

  const sx = (v: number) => pad.l + ((v - bounds.xMin) / Math.max(1e-9, bounds.xMax - bounds.xMin)) * plotW;
  const sy = (v: number) => pad.t + ((bounds.yMax - v) / Math.max(1e-9, bounds.yMax - bounds.yMin)) * plotH;

  // Damping cone lines for ζ = zetaTargetPct% and 10%
  const coneLine = (zetaPct: number, sign: 1 | -1) => {
    const z = Math.max(0.005, Math.min(0.99, zetaPct / 100));
    const slope = Math.sqrt(1 - z * z) / (2 * Math.PI * z); // |f_hz| per |sigma|
    const x1 = 0;
    const y1 = 0;
    const xAtBottom = bounds.xMin;
    const yAtXmin = sign * Math.abs(xAtBottom) * slope;
    const yLim = sign > 0 ? bounds.yMax : bounds.yMin;
    let x2 = xAtBottom;
    let y2 = yAtXmin;
    if (Math.abs(yAtXmin) > Math.abs(yLim)) {
      y2 = yLim;
      x2 = -Math.abs(yLim) / slope;
    }
    return { x1: sx(x1), y1: sy(y1), x2: sx(x2), y2: sy(y2) };
  };

  const c5p = coneLine(zetaTargetPct, 1);
  const c5n = coneLine(zetaTargetPct, -1);
  const c10p = coneLine(10.0, 1);
  const c10n = coneLine(10.0, -1);

  const xTicks = useMemo(() => {
    const n = 6;
    return Array.from({ length: n + 1 }, (_, i) => bounds.xMin + (i / n) * (bounds.xMax - bounds.xMin));
  }, [bounds]);

  const yTicks = useMemo(() => {
    const n = 6;
    return Array.from({ length: n + 1 }, (_, i) => bounds.yMin + (i / n) * (bounds.yMax - bounds.yMin));
  }, [bounds]);

  const visibleModes = useMemo(
    () =>
      modes.filter(
        (m) =>
          m.sigma >= bounds.xMin &&
          m.sigma <= bounds.xMax &&
          m.omega / (2 * Math.PI) >= bounds.yMin &&
          m.omega / (2 * Math.PI) <= bounds.yMax
      ),
    [modes, bounds]
  );

  return (
    <div className="paper-plot-frame flex flex-col">
      <div className="px-4 py-2.5 border-b border-[#DCE6F4] flex flex-wrap items-center justify-between gap-2">
        <div>
          <div className="text-xs font-bold text-[#0F2557]">{title}</div>
          <div className="text-[11px] text-[#64748B]">
            คลิกจุดโหมดใดก็ได้เพื่อดู Participation Factors และ Mode Shape Compass
          </div>
        </div>
        <div className="flex items-center gap-1.5">
          <button
            type="button"
            onClick={() => setFocusMode((m) => (m === "electromech" ? "wide" : "electromech"))}
            className="h-7 px-2.5 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-xs font-medium text-[#0F2557]"
          >
            {focusMode === "electromech" ? "Zoom: Electromechanical (±4 Hz)" : "Zoom: Full Plane"}
          </button>
          <button
            type="button"
            onClick={() => svgRef.current && exportSvgElement(svgRef.current, "sssa_eigenvalues.svg")}
            className="h-7 px-2 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-xs font-medium text-[#0F2557] inline-flex items-center gap-1"
          >
            <Download className="w-3.5 h-3.5 text-[#1D4ED8]" /> SVG
          </button>
          <button
            type="button"
            onClick={() => svgRef.current && exportSvgToPng(svgRef.current, "sssa_eigenvalues.png", 3)}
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
          {/* Unstable Right-Half Plane Shading */}
          {bounds.xMax > 0 && (
            <rect
              x={sx(0)}
              y={pad.t}
              width={Math.max(0, sx(bounds.xMax) - sx(0))}
              height={plotH}
              fill="rgba(220, 38, 38, 0.08)"
            />
          )}

          {/* Grid Lines */}
          {xTicks.map((t, i) => (
            <g key={`xg-${i}`}>
              <line x1={sx(t)} y1={pad.t} x2={sx(t)} y2={H - pad.b} stroke="#E2E8F0" strokeWidth={0.9} />
              <text x={sx(t)} y={H - pad.b + 16} textAnchor="middle" fontSize={11} fill="#334155">
                {t.toFixed(1)}
              </text>
            </g>
          ))}
          {yTicks.map((t, i) => (
            <g key={`yg-${i}`}>
              <line x1={pad.l} y1={sy(t)} x2={W - pad.r} y2={sy(t)} stroke="#E2E8F0" strokeWidth={0.9} />
              <text x={pad.l - 8} y={sy(t) + 4} textAnchor="end" fontSize={11} fill="#334155">
                {t.toFixed(1)}
              </text>
            </g>
          ))}

          {/* Imaginary Axis (sigma = 0) & Real Axis (f = 0) */}
          <line x1={sx(0)} y1={pad.t} x2={sx(0)} y2={H - pad.b} stroke="#DC2626" strokeWidth={1.6} strokeDasharray="5,3" />
          <line x1={pad.l} y1={sy(0)} x2={W - pad.r} y2={sy(0)} stroke="#94A3B8" strokeWidth={1.1} />

          {/* Damping Cones */}
          <line x1={c5p.x1} y1={c5p.y1} x2={c5p.x2} y2={c5p.y2} stroke="#D97706" strokeWidth={1.4} strokeDasharray="6,4" />
          <line x1={c5n.x1} y1={c5n.y1} x2={c5n.x2} y2={c5n.y2} stroke="#D97706" strokeWidth={1.4} strokeDasharray="6,4" />
          <line x1={c10p.x1} y1={c10p.y1} x2={c10p.x2} y2={c10p.y2} stroke="#16A34A" strokeWidth={1.1} strokeDasharray="3,4" />
          <line x1={c10n.x1} y1={c10n.y1} x2={c10n.x2} y2={c10n.y2} stroke="#16A34A" strokeWidth={1.1} strokeDasharray="3,4" />

          <text x={c5p.x2 + 6} y={Math.max(pad.t + 14, c5p.y2 + 12)} fontSize={10.5} fontWeight="bold" fill="#B45309">
            ζ = {zetaTargetPct}%
          </text>
          <text x={c10p.x2 + 6} y={Math.max(pad.t + 26, c10p.y2 + 14)} fontSize={10} fill="#15803D">
            ζ = 10%
          </text>
          {bounds.xMax > 0.3 && (
            <text x={sx(0) + 6} y={pad.t + 16} fontSize={10.5} fontWeight="bold" fill="#B91C1C">
              Unstable (σ &gt; 0)
            </text>
          )}

          {/* Root-Locus Sweep Points Overlay (when sweep has run) */}
          {rootLocusSteps &&
            rootLocusSteps.map((step, sIdx) => {
              const frac = rootLocusSteps.length > 1 ? sIdx / (rootLocusSteps.length - 1) : 0;
              const isAct = activeStepIdx === sIdx;
              const col = `hsl(${Math.round(220 - frac * 200)}, 82%, 48%)`;
              return (
                <g key={`rl-${sIdx}`} opacity={activeStepIdx === null || isAct ? 0.92 : 0.25}>
                  {step.modes.map((m, mi) => {
                    const fy = m.omega / (2 * Math.PI);
                    if (m.sigma < bounds.xMin || m.sigma > bounds.xMax || fy < bounds.yMin || fy > bounds.yMax) {
                      return null;
                    }
                    return (
                      <circle
                        key={`rl-${sIdx}-${mi}`}
                        cx={sx(m.sigma)}
                        cy={sy(fy)}
                        r={isAct ? 4.4 : 2.6}
                        fill={col}
                        stroke={isAct ? "#0F172A" : "none"}
                        strokeWidth={isAct ? 1.2 : 0}
                      />
                    );
                  })}
                </g>
              );
            })}

          {/* Primary Operating Point Eigenvalues */}
          {visibleModes.map((m) => {
            const fy = m.omega / (2 * Math.PI);
            const cx = sx(m.sigma);
            const cy = sy(fy);
            const isSel = selectedModeId === m.id;
            const unstable = m.sigma > 1e-6;
            const lowDamp = m.zeta_pct < zetaTargetPct;
            const col = unstable ? "#DC2626" : lowDamp ? "#D97706" : "#1D4ED8";
            return (
              <g
                key={`eig-${m.id}`}
                onClick={() => onSelectMode(m)}
                onMouseEnter={() =>
                  setHoverInfo(
                    `λ = ${m.sigma.toFixed(4)} ${m.omega >= 0 ? "+" : "-"} j${Math.abs(m.omega).toFixed(3)} · f = ${m.f_hz.toFixed(3)} Hz · ζ = ${m.zeta_pct.toFixed(2)}% · ${m.dominant_device}`
                  )
                }
                onMouseLeave={() => setHoverInfo(null)}
                className="cursor-pointer"
              >
                {isSel && (
                  <circle cx={cx} cy={cy} r={10} fill="rgba(29,78,216,0.16)" stroke="#0F2557" strokeWidth={1.8} />
                )}
                {/* Classic control-theory X marker for eigenvalues */}
                <line x1={cx - 4.5} y1={cy - 4.5} x2={cx + 4.5} y2={cy + 4.5} stroke={col} strokeWidth={2.2} />
                <line x1={cx - 4.5} y1={cy + 4.5} x2={cx + 4.5} y2={cy - 4.5} stroke={col} strokeWidth={2.2} />
                <circle cx={cx} cy={cy} r={7} fill="transparent" />
              </g>
            );
          })}

          {/* Frame Border & Axis Titles */}
          <rect x={pad.l} y={pad.t} width={plotW} height={plotH} fill="none" stroke="#0F172A" strokeWidth={1.2} />
          <text x={pad.l + plotW / 2} y={H - 10} textAnchor="middle" fontSize={12.5} fontWeight="bold" fill="#0F172A">
            Real Part σ (1/s)
          </text>
          <text
            x={18}
            y={pad.t + plotH / 2}
            textAnchor="middle"
            fontSize={12.5}
            fontWeight="bold"
            fill="#0F172A"
            transform={`rotate(-90 18 ${pad.t + plotH / 2})`}
          >
            Oscillation Frequency ω / 2π (Hz)
          </text>
        </svg>

        <div className="mt-2 min-h-[20px] flex items-center justify-between text-[11px] font-mono text-[#334155]">
          <span>{hoverInfo ?? "ชี้หรือคลิกที่เครื่องหมาย × เพื่อดูรายละเอียดโหมดและ Participation Factors"}</span>
          <span className="text-[#64748B]">แสดง {visibleModes.length}/{modes.length} โหมดในกรอบ</span>
        </div>
      </div>
    </div>
  );
}
