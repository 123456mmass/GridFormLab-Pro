"use client";

import React, { useMemo, useRef, useState } from "react";
import { Download, Image as ImageIcon, MessageSquareQuote } from "lucide-react";
import { SvgMathSpans } from "@/lib/paper-math";
import { PAPER_COLORS, computeNiceTicks, formatTickNumber } from "@/lib/paper-theme";
import { exportSvgElement, exportSvgToPng } from "@/lib/svg-export";
import type { RatioPoint, RatioReport } from "@/lib/types";

interface PaperRatioChartProps {
  report: RatioReport;
  zetaTargetPct?: number;
  angleLimitDeg?: number;
  selectedRhoPct?: number | null;
  onSelectRhoPct?: (rhoPct: number) => void;
  exportName?: string;
}

export function PaperRatioChart({
  report,
  zetaTargetPct = 5.0,
  angleLimitDeg = 180.0,
  selectedRhoPct = null,
  onSelectRhoPct,
  exportName = "gfm_gfl_ratio_fig10",
}: PaperRatioChartProps) {
  const svgRef = useRef<SVGSVGElement | null>(null);
  const [showCallouts, setShowCallouts] = useState(true);
  const [hoverRho, setHoverRho] = useState<number | null>(null);

  const pointsSorted = useMemo(() => {
    return [...(report.points ?? [])]
      .filter((p) => Number.isFinite(p.rho_gfm_pct))
      .sort((a, b) => a.rho_gfm_pct - b.rho_gfm_pct);
  }, [report.points]);

  // Extract nominal k_z=1.0 operating curve points (or closest k_z to 1.0)
  const operatingPts = useMemo(() => {
    const byRho = new Map<number, RatioPoint[]>();
    for (const p of pointsSorted) {
      const list = byRho.get(p.rho_gfm_pct) ?? [];
      list.push(p);
      byRho.set(p.rho_gfm_pct, list);
    }
    const out: RatioPoint[] = [];
    for (const [, arr] of byRho.entries()) {
      arr.sort((a, b) => Math.abs(a.k_z - 1.0) - Math.abs(b.k_z - 1.0));
      out.push(arr[0]);
    }
    return out.sort((a, b) => a.rho_gfm_pct - b.rho_gfm_pct);
  }, [pointsSorted]);

  const critSorted = useMemo(() => {
    return [...(report.critical_scr ?? [])].sort((a, b) => a.rho_gfm_pct - b.rho_gfm_pct);
  }, [report.critical_scr]);

  const hasCritBoundaries = critSorted.length > 0;
  const activeRho = useMemo(() => {
    if (selectedRhoPct !== null) return selectedRhoPct;
    const p50 = operatingPts.find((p) => Math.abs(p.rho_gfm_pct - 50) < 1e-6);
    if (p50) return p50.rho_gfm_pct;
    const firstPass = operatingPts.find((p) => p.m1_passed && p.m2_passed);
    return firstPass ? firstPass.rho_gfm_pct : operatingPts[0]?.rho_gfm_pct ?? 50;
  }, [selectedRhoPct, operatingPts]);

  // Wide SVG geometry with padded X domain [-3, 103] so 0%/100% markers stay off axis lines
  const W = 840;
  const H = 620;
  const L = 112;
  const R = 36;
  const pw = W - L - R;
  const pH = 146;
  const panelsY = [
    { top: 44, bot: 44 + pH },
    { top: 224, bot: 224 + pH },
    { top: 404, bot: 404 + pH },
  ];

  const xMin = -3;
  const xMax = 103;
  const xTicks = [0, 20, 40, 60, 80, 100];
  const mapX = (rho: number) => L + ((rho - xMin) / (xMax - xMin)) * pw;

  // Panel (a) bounds
  const aRange = useMemo(() => {
    const vals: number[] = [];
    if (hasCritBoundaries) {
      for (const c of critSorted) {
        if (c.found_m1_boundary && Number.isFinite(c.m1_crit_scr_min) && c.m1_crit_scr_min > 0) vals.push(c.m1_crit_scr_min);
        if (c.found_m2_boundary && Number.isFinite(c.m2_crit_scr_min) && c.m2_crit_scr_min > 0) vals.push(c.m2_crit_scr_min);
      }
    } else {
      for (const p of operatingPts) {
        if (Number.isFinite(p.scr_min_gfl) && p.scr_min_gfl > 0) vals.push(p.scr_min_gfl);
      }
    }
    if (vals.length === 0) return [0.8, 2.4] as const;
    const lo = Math.min(...vals);
    const hi = Math.max(...vals);
    const pad = Math.max(0.25, (hi - lo) * 0.16);
    return [Math.max(0, lo - pad), hi + pad] as const;
  }, [hasCritBoundaries, critSorted, operatingPts]);
  const aTicks = useMemo(() => computeNiceTicks(aRange[0], aRange[1], 5), [aRange]);

  // Panel (b) bounds
  const bRange = useMemo(() => {
    const vals = operatingPts.filter((p) => p.m1_valid && Number.isFinite(p.zeta_min_pct)).map((p) => p.zeta_min_pct);
    vals.push(zetaTargetPct);
    const lo = Math.min(-2, ...vals);
    const hi = Math.max(12, ...vals);
    return [Math.floor(lo - 1), Math.ceil(hi + 1.5)] as const;
  }, [operatingPts, zetaTargetPct]);
  const bTicks = useMemo(() => computeNiceTicks(bRange[0], bRange[1], 6), [bRange]);

  // Panel (c) bounds
  const cMaxVal = useMemo(() => {
    const vals = operatingPts
      .filter((p) => Number.isFinite(p.dtheta_observe_deg))
      .map((p) => p.dtheta_observe_deg);
    return Math.max(angleLimitDeg * 1.4, ...vals, 200);
  }, [operatingPts, angleLimitDeg]);
  const cTicks = useMemo(() => {
    if (cMaxVal > 380) return [0, 180, 360, 540, 720];
    return computeNiceTicks(0, Math.ceil(cMaxVal / 45) * 45, 5);
  }, [cMaxVal]);
  const cRange: readonly [number, number] = [-Math.max(15, cMaxVal * 0.05), Math.max(cMaxVal * 1.1, cTicks[cTicks.length - 1] + 20)];

  const mapYa = (v: number) => panelsY[0].bot - ((v - aRange[0]) / Math.max(aRange[1] - aRange[0], 1e-9)) * pH;
  const mapYb = (v: number) => panelsY[1].bot - ((v - bRange[0]) / Math.max(bRange[1] - bRange[0], 1e-9)) * pH;
  const mapYc = (v: number) => panelsY[2].bot - ((v - cRange[0]) / Math.max(cRange[1] - cRange[0], 1e-9)) * pH;

  const nominalScr = useMemo(() => {
    const p50 = operatingPts.find((p) => p.scr_min_gfl > 0);
    return p50 ? p50.scr_min_gfl : null;
  }, [operatingPts]);

  const hoveredPoint = operatingPts.find((p) => hoverRho !== null && Math.abs(p.rho_gfm_pct - hoverRho) < 1e-6);

  return (
    <div className="paper-plot-frame flex flex-col">
      <div className="px-4 py-2.5 border-b border-[#DCE6F4] flex flex-wrap items-center justify-between gap-2">
        <div className="flex items-center gap-2">
          <span className="text-xs font-bold text-[#0F2557] uppercase tracking-wider">
            GFM:GFL 3-Panel Stability &amp; Boundary Analysis
          </span>
          <span className="px-2 py-0.5 rounded bg-[#EFF6FF] text-[#1D4ED8] font-mono text-[11px] font-semibold">
            {hasCritBoundaries ? (
              "M1 + M2 Dual Boundary"
            ) : (
              <>
                Nominal Sweep (k<sub>z</sub> = 1.0)
              </>
            )}
          </span>
        </div>

        <div className="flex items-center gap-1.5">
          <button
            type="button"
            onClick={() => setShowCallouts((v) => !v)}
            className={`h-7 px-2.5 rounded-md border text-xs font-semibold flex items-center gap-1 transition-colors ${
              showCallouts
                ? "bg-[#EFF6FF] border-[#BFDBFE] text-[#1D4ED8]"
                : "bg-white border-[#CBD5E1] text-[#475569] hover:bg-[#F8FAFC]"
            }`}
          >
            <MessageSquareQuote className="w-3.5 h-3.5" />
            Callouts (Dash-Dot)
          </button>
          <button
            type="button"
            onClick={() => svgRef.current && exportSvgElement(svgRef.current, `${exportName}.svg`)}
            className="h-7 px-2.5 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-xs font-medium text-[#0F2557] flex items-center gap-1"
          >
            <Download className="w-3.5 h-3.5 text-[#1D4ED8]" />
            SVG
          </button>
          <button
            type="button"
            onClick={() => svgRef.current && exportSvgToPng(svgRef.current, `${exportName}.png`, 3)}
            className="h-7 px-2.5 rounded-md border border-[#1D4ED8] bg-[#1D4ED8] hover:bg-[#1E40AF] text-xs font-medium text-white flex items-center gap-1"
          >
            <ImageIcon className="w-3.5 h-3.5" />
            PNG 300dpi
          </button>
        </div>
      </div>

      <div className="p-4 bg-white rounded-b-xl">
        <svg
          ref={svgRef}
          viewBox={`0 0 ${W} ${H}`}
          className="w-full max-w-[840px] mx-auto h-auto block font-paper select-none"
          style={{ background: "#FFFFFF" }}
        >
          {/* Top Paper Legend (fits comfortably inside pw = 692) */}
          <g transform={`translate(${L}, 8)`}>
            <rect x={0} y={0} width={pw} height={26} fill="#FFFFFF" stroke="#000000" strokeWidth={0.9} />
            <line x1={14} y1={13} x2={36} y2={13} stroke={PAPER_COLORS.analyticBlue} strokeWidth={2} />
            <circle cx={25} cy={13} r={3.5} fill="#FFFFFF" stroke={PAPER_COLORS.analyticBlue} strokeWidth={1.6} />
            <text x={42} y={17} fontSize={11.5} fill="#000000">
              {hasCritBoundaries ? "Damping boundary (M1)" : "M1 / Operating curve"}
            </text>

            <line x1={192} y1={13} x2={216} y2={13} stroke={PAPER_COLORS.alertRed} strokeWidth={2} strokeDasharray="5,3" />
            <rect x={201} y={10} width={6} height={6} fill="#FFFFFF" stroke={PAPER_COLORS.alertRed} strokeWidth={1.5} />
            <text x={222} y={17} fontSize={11.5} fill="#000000">
              {hasCritBoundaries
                ? "Transient boundary (M2)"
                : `Stability limit (${zetaTargetPct}% / ${angleLimitDeg}°)`}
            </text>

            <g transform="translate(414, 13)">
              <line x1={-4} y1={-4} x2={4} y2={4} stroke="#000000" strokeWidth={1.7} />
              <line x1={4} y1={-4} x2={-4} y2={4} stroke="#000000" strokeWidth={1.7} />
            </g>
            <text x={426} y={17} fontSize={11.5} fill="#000000">
              Unstable / Fail
            </text>

            <circle cx={542} cy={13} r={5.5} fill="none" stroke={PAPER_COLORS.primaryBlue} strokeWidth={2} />
            <text x={553} y={17} fontSize={11.5} fontWeight="bold" fill={PAPER_COLORS.primaryBlue}>
              Selected ({formatTickNumber(activeRho)}%)
            </text>
          </g>

          {/* Shared Grids, L-Borders, and Outward Ticks for all 3 Panels */}
          {[
            { top: panelsY[0].top, bot: panelsY[0].bot, yTicks: aTicks, mapY: mapYa, showXNum: false, tag: "(a)", tagRight: true, yTitle: hasCritBoundaries ? "Critical SCR" : "Pre-trip SCR", ySub: "(SCR_min^ext)" },
            { top: panelsY[1].top, bot: panelsY[1].bot, yTicks: bTicks, mapY: mapYb, showXNum: false, tag: "(b)", tagRight: false, yTitle: "Damping ratio", ySub: "ζ_min (%)" },
            { top: panelsY[2].top, bot: panelsY[2].bot, yTicks: cTicks, mapY: mapYc, showXNum: true, tag: "(c)", tagRight: true, yTitle: "Peak angle", ySub: "Δθ_max (°)" },
          ].map((cfg, pid) => (
            <g key={pid}>
              {xTicks.map((xt) => (
                <line
                  key={`gx-${xt}`}
                  x1={mapX(xt)}
                  y1={cfg.top}
                  x2={mapX(xt)}
                  y2={cfg.bot}
                  stroke={PAPER_COLORS.gridGray}
                  strokeWidth={0.9}
                  strokeDasharray="4,3"
                />
              ))}
              {cfg.yTicks.map((yt) => (
                <line
                  key={`gy-${yt}`}
                  x1={L}
                  y1={cfg.mapY(yt)}
                  x2={L + pw}
                  y2={cfg.mapY(yt)}
                  stroke={PAPER_COLORS.gridGray}
                  strokeWidth={0.9}
                  strokeDasharray="4,3"
                />
              ))}

              {/* L-border */}
              <polyline points={`${L},${cfg.top} ${L},${cfg.bot} ${L + pw},${cfg.bot}`} fill="none" stroke="#000000" strokeWidth={1.5} />

              {cfg.yTicks.map((yt) => {
                const y = cfg.mapY(yt);
                return (
                  <g key={`ty-${yt}`}>
                    <line x1={L} y1={y} x2={L - 5} y2={y} stroke="#000000" strokeWidth={1.25} />
                    <text x={L - 8} y={y + 4} textAnchor="end" fontSize={11.5} fill="#000000" className="tabular-nums">
                      {formatTickNumber(yt)}
                    </text>
                  </g>
                );
              })}

              {xTicks.map((xt) => {
                const x = mapX(xt);
                return (
                  <g key={`tx-${xt}`}>
                    <line x1={x} y1={cfg.bot} x2={x} y2={cfg.bot + 5} stroke="#000000" strokeWidth={1.25} />
                    {cfg.showXNum && (
                      <text x={x} y={cfg.bot + 18} textAnchor="middle" fontSize={11.5} fill="#000000" className="tabular-nums">
                        {xt}
                      </text>
                    )}
                  </g>
                );
              })}

              {/* Y-Axis Multi-line Label with true SVG subscripts/superscripts */}
              <text
                transform={`rotate(-90 26 ${(cfg.top + cfg.bot) / 2})`}
                x={26}
                y={(cfg.top + cfg.bot) / 2}
                textAnchor="middle"
                fontSize={12.5}
                fontWeight="bold"
                fill="#000000"
              >
                {cfg.yTitle}
              </text>
              <text
                transform={`rotate(-90 45 ${(cfg.top + cfg.bot) / 2})`}
                x={45}
                y={(cfg.top + cfg.bot) / 2}
                textAnchor="middle"
                fontSize={12}
                fontWeight="bold"
                fill="#000000"
              >
                <SvgMathSpans text={cfg.ySub} baseFontSize={12} />
              </text>

              {/* Panel sub-label with clean white backing pill */}
              <rect
                x={cfg.tagRight ? L + pw - 34 : L + 8}
                y={cfg.top + 3}
                width={26}
                height={18}
                rx={3}
                fill="rgba(255,255,255,0.9)"
              />
              <text
                x={cfg.tagRight ? L + pw - 10 : L + 12}
                y={cfg.top + 16}
                textAnchor={cfg.tagRight ? "end" : "start"}
                fontSize={13}
                fontWeight="bold"
                fill="#000000"
              >
                {cfg.tag}
              </text>
            </g>
          ))}

          {/* X-axis title */}
          <text x={L + pw / 2} y={H - 18} textAnchor="middle" fontSize={13.5} fontWeight="bold" fill="#000000">
            <SvgMathSpans text="GFM ratio χ_S (%)" baseFontSize={13.5} />
          </text>

          {/* ================= PANEL (a) DATA ================= */}
          {nominalScr && !hasCritBoundaries && (
            <line
              x1={L}
              y1={mapYa(nominalScr)}
              x2={L + pw}
              y2={mapYa(nominalScr)}
              stroke={PAPER_COLORS.refGray}
              strokeWidth={1.3}
              strokeDasharray="2,3"
            />
          )}

          {hasCritBoundaries ? (
            <>
              {(() => {
                const m1Pts = critSorted.filter((c) => c.found_m1_boundary && c.m1_crit_scr_min > 0);
                if (m1Pts.length > 1) {
                  const d = m1Pts
                    .map((c, i) => `${i === 0 ? "M" : "L"}${mapX(c.rho_gfm_pct).toFixed(1)},${mapYa(c.m1_crit_scr_min).toFixed(1)}`)
                    .join(" ");
                  return <path d={d} fill="none" stroke={PAPER_COLORS.analyticBlue} strokeWidth={2.0} />;
                }
                return null;
              })()}
              {(() => {
                const m2Pts = critSorted.filter((c) => c.found_m2_boundary && c.m2_crit_scr_min > 0);
                if (m2Pts.length > 1) {
                  const d = m2Pts
                    .map((c, i) => `${i === 0 ? "M" : "L"}${mapX(c.rho_gfm_pct).toFixed(1)},${mapYa(c.m2_crit_scr_min).toFixed(1)}`)
                    .join(" ");
                  return <path d={d} fill="none" stroke={PAPER_COLORS.alertRed} strokeWidth={2.0} strokeDasharray="6,4" />;
                }
                return null;
              })()}
              {critSorted.map((c) => (
                <g key={`c-${c.rho_gfm_pct}`}>
                  {c.found_m1_boundary && c.m1_crit_scr_min > 0 && (
                    <circle
                      cx={mapX(c.rho_gfm_pct)}
                      cy={mapYa(c.m1_crit_scr_min)}
                      r={3.8}
                      fill="#FFFFFF"
                      stroke={PAPER_COLORS.analyticBlue}
                      strokeWidth={1.7}
                    />
                  )}
                  {c.found_m2_boundary && c.m2_crit_scr_min > 0 && (
                    <rect
                      x={mapX(c.rho_gfm_pct) - 3.3}
                      y={mapYa(c.m2_crit_scr_min) - 3.3}
                      width={6.6}
                      height={6.6}
                      fill="#FFFFFF"
                      stroke={PAPER_COLORS.alertRed}
                      strokeWidth={1.7}
                    />
                  )}
                </g>
              ))}
            </>
          ) : (
            <>
              {(() => {
                const scrPts = operatingPts.filter((p) => p.scr_min_gfl > 0);
                const d = scrPts
                  .map((p, i) => `${i === 0 ? "M" : "L"}${mapX(p.rho_gfm_pct).toFixed(1)},${mapYa(p.scr_min_gfl).toFixed(1)}`)
                  .join(" ");
                return d ? <path d={d} fill="none" stroke={PAPER_COLORS.analyticBlue} strokeWidth={1.9} /> : null;
              })()}
              {operatingPts
                .filter((p) => p.scr_min_gfl > 0)
                .map((p) => {
                  const px = mapX(p.rho_gfm_pct);
                  const py = mapYa(p.scr_min_gfl);
                  const passBoth = p.m1_passed && p.m2_passed;
                  const isSel = Math.abs(p.rho_gfm_pct - activeRho) < 1e-6;
                  return (
                    <g
                      key={`scr-${p.rho_gfm_pct}`}
                      onClick={() => onSelectRhoPct?.(p.rho_gfm_pct)}
                      onMouseEnter={() => setHoverRho(p.rho_gfm_pct)}
                      onMouseLeave={() => setHoverRho(null)}
                      className="cursor-pointer"
                    >
                      <circle
                        cx={px}
                        cy={py}
                        r={4.2}
                        fill="#FFFFFF"
                        stroke={passBoth ? PAPER_COLORS.analyticBlue : PAPER_COLORS.alertRed}
                        strokeWidth={1.8}
                      />
                      {!passBoth && (
                        <g>
                          <line x1={px - 5} y1={py - 5} x2={px + 5} y2={py + 5} stroke="#000000" strokeWidth={1.7} />
                          <line x1={px + 5} y1={py - 5} x2={px - 5} y2={py + 5} stroke="#000000" strokeWidth={1.7} />
                        </g>
                      )}
                      {isSel && <circle cx={px} cy={py} r={8} fill="none" stroke={PAPER_COLORS.primaryBlue} strokeWidth={2.0} />}
                    </g>
                  );
                })}
            </>
          )}

          {/* ================= PANEL (b) DAMPING ζ_min ================= */}
          <line
            x1={L}
            y1={mapYb(zetaTargetPct)}
            x2={L + pw}
            y2={mapYb(zetaTargetPct)}
            stroke={PAPER_COLORS.alertRed}
            strokeWidth={1.7}
            strokeDasharray="6,4"
          />
          {(() => {
            const valid = operatingPts.filter((p) => p.m1_valid && Number.isFinite(p.zeta_min_pct));
            if (valid.length > 1) {
              const d = valid
                .map((p, i) => `${i === 0 ? "M" : "L"}${mapX(p.rho_gfm_pct).toFixed(1)},${mapYb(p.zeta_min_pct).toFixed(1)}`)
                .join(" ");
              return <path d={d} fill="none" stroke={PAPER_COLORS.analyticBlue} strokeWidth={2.0} />;
            }
            return null;
          })()}
          {operatingPts
            .filter((p) => p.m1_valid && Number.isFinite(p.zeta_min_pct))
            .map((p) => {
              const px = mapX(p.rho_gfm_pct);
              const py = mapYb(p.zeta_min_pct);
              const isSel = Math.abs(p.rho_gfm_pct - activeRho) < 1e-6;
              return (
                <g
                  key={`b-${p.rho_gfm_pct}`}
                  onClick={() => onSelectRhoPct?.(p.rho_gfm_pct)}
                  onMouseEnter={() => setHoverRho(p.rho_gfm_pct)}
                  onMouseLeave={() => setHoverRho(null)}
                  className="cursor-pointer"
                >
                  <polygon
                    points={`${px},${py - 4.8} ${px + 4.8},${py} ${px},${py + 4.8} ${px - 4.8},${py}`}
                    fill="#FFFFFF"
                    stroke={PAPER_COLORS.analyticBlue}
                    strokeWidth={1.8}
                  />
                  {(!p.m1_passed || !p.m2_passed) && (
                    <g>
                      <line x1={px - 5} y1={py - 5} x2={px + 5} y2={py + 5} stroke="#000000" strokeWidth={1.8} />
                      <line x1={px + 5} y1={py - 5} x2={px - 5} y2={py + 5} stroke="#000000" strokeWidth={1.8} />
                    </g>
                  )}
                  {isSel && <circle cx={px} cy={py} r={8.5} fill="none" stroke={PAPER_COLORS.primaryBlue} strokeWidth={2.1} />}
                </g>
              );
            })}

          {/* ================= PANEL (c) PEAK ANGLE Δθ_max ================= */}
          <line
            x1={L}
            y1={mapYc(angleLimitDeg)}
            x2={L + pw}
            y2={mapYc(angleLimitDeg)}
            stroke={PAPER_COLORS.alertRed}
            strokeWidth={1.7}
            strokeDasharray="6,4"
          />
          {(() => {
            const valid = operatingPts.filter((p) => Number.isFinite(p.dtheta_observe_deg));
            if (valid.length > 1) {
              const d = valid
                .map((p, i) => `${i === 0 ? "M" : "L"}${mapX(p.rho_gfm_pct).toFixed(1)},${mapYc(p.dtheta_observe_deg).toFixed(1)}`)
                .join(" ");
              return <path d={d} fill="none" stroke={PAPER_COLORS.analyticBlue} strokeWidth={2.0} />;
            }
            return null;
          })()}
          {operatingPts
            .filter((p) => Number.isFinite(p.dtheta_observe_deg))
            .map((p) => {
              const px = mapX(p.rho_gfm_pct);
              const py = mapYc(p.dtheta_observe_deg);
              const isSel = Math.abs(p.rho_gfm_pct - activeRho) < 1e-6;
              return (
                <g
                  key={`c-${p.rho_gfm_pct}`}
                  onClick={() => onSelectRhoPct?.(p.rho_gfm_pct)}
                  onMouseEnter={() => setHoverRho(p.rho_gfm_pct)}
                  onMouseLeave={() => setHoverRho(null)}
                  className="cursor-pointer"
                >
                  <polygon
                    points={`${px},${py - 4.8} ${px + 4.8},${py} ${px},${py + 4.8} ${px - 4.8},${py}`}
                    fill="#FFFFFF"
                    stroke={PAPER_COLORS.analyticBlue}
                    strokeWidth={1.8}
                  />
                  {!p.m2_passed && (
                    <g>
                      <line x1={px - 5} y1={py - 5} x2={px + 5} y2={py + 5} stroke="#000000" strokeWidth={1.8} />
                      <line x1={px + 5} y1={py - 5} x2={px - 5} y2={py + 5} stroke="#000000" strokeWidth={1.8} />
                    </g>
                  )}
                  {isSel && <circle cx={px} cy={py} r={8.5} fill="none" stroke={PAPER_COLORS.primaryBlue} strokeWidth={2.1} />}
                </g>
              );
            })}

          {/* ================= PAPER DASH-DOT CALLOUT OVERLAYS (Fig. 10 Style) ================= */}
          {showCallouts && operatingPts.length > 0 && (() => {
            const pSel = operatingPts.find((p) => Math.abs(p.rho_gfm_pct - activeRho) < 1e-6);
            const p0 = operatingPts.find((p) => Math.abs(p.rho_gfm_pct - 0) < 1e-6 && !p.m1_passed);
            const pFailAngle = operatingPts.find((p) => p.m1_passed && !p.m2_passed);

            const drawCallout = (
              key: string,
              tx: number,
              ty: number,
              boxX: number,
              boxY: number,
              boxW: number,
              text: string,
              panelTop: number,
              panelBot: number,
              textColor = "#000000"
            ) => {
              const clampedY = Math.max(panelTop + 6, Math.min(panelBot - 26, boxY));
              const clampedX = Math.max(L + 8, Math.min(L + pw - boxW - 8, boxX));
              return (
                <g key={key} className="pointer-events-none">
                  <line
                    x1={clampedX + boxW / 2}
                    y1={clampedY > ty ? clampedY : clampedY + 21}
                    x2={tx}
                    y2={ty}
                    stroke="#000000"
                    strokeWidth={0.9}
                  />
                  <rect
                    x={clampedX}
                    y={clampedY}
                    width={boxW}
                    height={21}
                    fill="rgba(255,255,255,0.96)"
                    stroke="#000000"
                    strokeWidth={0.95}
                    strokeDasharray="6,2.5,1.5,2.5"
                  />
                  <text x={clampedX + boxW / 2} y={clampedY + 14} textAnchor="middle" fontSize={11} fontStyle="italic" fill={textColor}>
                    <SvgMathSpans text={text} baseFontSize={11} />
                  </text>
                </g>
              );
            };

            const nodes: React.ReactNode[] = [];

            // Limit Callouts positioned cleanly on right inside panel bounds
            nodes.push(
              drawCallout(
                "lim-b",
                L + pw - 90,
                mapYb(zetaTargetPct),
                L + pw - 166,
                mapYb(zetaTargetPct) + 14,
                150,
                `Damping limit: ${zetaTargetPct}%`,
                panelsY[1].top,
                panelsY[1].bot,
                PAPER_COLORS.alertRed
              )
            );
            nodes.push(
              drawCallout(
                "lim-c",
                L + pw - 88,
                mapYc(angleLimitDeg),
                L + pw - 156,
                mapYc(angleLimitDeg) - 34,
                140,
                `Angle limit: ${angleLimitDeg}°`,
                panelsY[2].top,
                panelsY[2].bot,
                PAPER_COLORS.alertRed
              )
            );

            if (p0 && p0.m1_valid) {
              nodes.push(
                drawCallout(
                  "p0-b",
                  mapX(p0.rho_gfm_pct),
                  mapYb(p0.zeta_min_pct),
                  mapX(p0.rho_gfm_pct) + 36,
                  panelsY[1].bot - 34,
                  182,
                  `GFM 0%: ζ_min = ${p0.zeta_min_pct.toFixed(3)}%`,
                  panelsY[1].top,
                  panelsY[1].bot
                )
              );
            }
            if (pSel && pSel.m1_valid) {
              const selX = mapX(pSel.rho_gfm_pct);
              const boxW = 194;
              const bx = Math.min(L + pw - boxW - 14, Math.max(L + 16, selX - boxW / 2));
              nodes.push(
                drawCallout(
                  "sel-b",
                  selX,
                  mapYb(pSel.zeta_min_pct),
                  bx,
                  mapYb(pSel.zeta_min_pct) + 18,
                  boxW,
                  `GFM ${formatTickNumber(pSel.rho_gfm_pct)}%: ζ_min = ${pSel.zeta_min_pct.toFixed(3)}%`,
                  panelsY[1].top,
                  panelsY[1].bot,
                  PAPER_COLORS.primaryBlue
                )
              );
              // Keep Panel (c) selected box clear of lim-c or fail-c
              const cYDefault = mapYc(pSel.dtheta_observe_deg) - 42;
              nodes.push(
                drawCallout(
                  "sel-c",
                  selX,
                  mapYc(pSel.dtheta_observe_deg),
                  bx,
                  Math.max(panelsY[2].top + 28, cYDefault),
                  boxW,
                  `GFM ${formatTickNumber(pSel.rho_gfm_pct)}%: Δθ_max = ${pSel.dtheta_observe_deg.toFixed(2)}°`,
                  panelsY[2].top,
                  panelsY[2].bot,
                  PAPER_COLORS.primaryBlue
                )
              );
            }
            if (pFailAngle && (!pSel || Math.abs(pFailAngle.rho_gfm_pct - pSel.rho_gfm_pct) > 1e-6)) {
              nodes.push(
                drawCallout(
                  "fail-c",
                  mapX(pFailAngle.rho_gfm_pct),
                  mapYc(pFailAngle.dtheta_observe_deg),
                  mapX(pFailAngle.rho_gfm_pct) + 30,
                  panelsY[2].top + 10,
                  204,
                  `Angle fail: GFM ${formatTickNumber(pFailAngle.rho_gfm_pct)}% (${pFailAngle.dtheta_observe_deg.toFixed(1)}°)`,
                  panelsY[2].top,
                  panelsY[2].bot
                )
              );
            }
            return nodes;
          })()}
        </svg>

        {hoveredPoint && (
          <div className="mt-2 px-3 py-1.5 rounded-lg bg-[#EFF6FF] border border-[#BFDBFE] flex flex-wrap items-center gap-5 text-xs font-mono text-[#0F2557]">
            <span className="font-bold">
              χ<sub>S</sub> = {hoveredPoint.rho_gfm_pct}%
            </span>
            <span>
              k<sub>z</sub> = {hoveredPoint.k_z}
            </span>
            <span>
              ζ<sub>min</sub> = {hoveredPoint.zeta_min_pct.toFixed(3)}% ({hoveredPoint.m1_passed ? "M1 Pass" : "M1 Fail"})
            </span>
            <span>
              Δθ<sub>max</sub> = {hoveredPoint.dtheta_observe_deg.toFixed(2)}° ({hoveredPoint.m2_passed ? "M2 Pass" : "M2 Fail"})
            </span>
            <span>
              V<sub>min</sub> = {hoveredPoint.v_min_pu.toFixed(4)} pu
            </span>
          </div>
        )}
      </div>
    </div>
  );
}
