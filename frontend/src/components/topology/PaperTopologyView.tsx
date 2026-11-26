"use client";

import React, { useMemo, useRef, useState } from "react";
import { Download, Flame, Image as ImageIcon, LocateFixed, Wind, ZoomIn, ZoomOut } from "lucide-react";
import { caseDisplayName } from "@/lib/display-names";
import { PAPER_COLORS } from "@/lib/paper-theme";
import { exportSvgElement, exportSvgToPng } from "@/lib/svg-export";
import type { BusNode, LiveSnapshot, PfSolverRow, TopologyGraph } from "@/lib/types";

export type SldHeatmapMode = "off" | "voltage" | "frequency" | "risk";

interface PaperTopologyViewProps {
  topology: TopologyGraph;
  pfResult?: PfSolverRow | null;
  liveSnapshot?: LiveSnapshot | null;
  interactiveLive?: boolean;
  onTripSg?: (sgIndex: number) => void;
  onCloseSg?: (sgIndex: number) => void;
  onSwitchIbr?: (ibrIndex: number, targetMode: number) => void;
  exportName?: string;
  defaultHeatmap?: SldHeatmapMode;
  busRiskMap?: Record<string, number> | null;
  branchRiskMap?: Record<string, number> | null;
  defaultPowerFlowArrows?: boolean;
}

function voltageHeatColor(v: number): string {
  if (v < 0.9) return "#DC2626";
  if (v < 0.95) return "#F59E0B";
  if (v <= 1.05) return "#16A34A";
  if (v <= 1.09) return "#2563EB";
  return "#7C3AED";
}

function riskHeatColor(r: number): string {
  if (r >= 0.72) return "#DC2626";
  if (r >= 0.38) return "#F59E0B";
  return "#16A34A";
}

function freqHeatColor(dfHz: number): string {
  const ad = Math.abs(dfHz);
  if (ad >= 0.5) return "#DC2626";
  if (ad >= 0.15) return "#F59E0B";
  return "#16A34A";
}

type SelectedItem =
  | { kind: "bus"; bus: BusNode; busIndex: number }
  | { kind: "sg"; sgIndex: number }
  | { kind: "ibr"; ibrIndex: number }
  | null;

function computeOutwardOffsets(topology: TopologyGraph): Map<number, { dx: number; dy: number }> {
  const busById = new Map<number, BusNode>();
  topology.buses.forEach((b) => busById.set(b.id, b));
  const offsets = new Map<number, { dx: number; dy: number }>();

  for (const b of topology.buses) {
    // Known clean IEEE paper directions for neat non-overlapping attachment icons
    if (topology.case_id === "ieee14_1sg4ibr") {
      if (b.id === 1 || b.id === 2 || b.id === 3) {
        offsets.set(b.id, { dx: 0, dy: 44 });
        continue;
      }
      if (b.id === 6) {
        offsets.set(b.id, { dx: -52, dy: 0 });
        continue;
      }
      if (b.id === 8) {
        offsets.set(b.id, { dx: 52, dy: 0 });
        continue;
      }
    }
    if (topology.case_id.startsWith("ne39")) {
      if (b.id === 30 || b.id === 37) {
        offsets.set(b.id, { dx: 0, dy: -42 });
        continue;
      }
      if ([31, 32, 33, 34, 35, 36, 38, 39].includes(b.id)) {
        offsets.set(b.id, { dx: 0, dy: 42 });
        continue;
      }
    }
    if (topology.case_id === "ieee9_hybrid") {
      if (b.id === 2) {
        offsets.set(b.id, { dx: 0, dy: -44 });
        continue;
      }
      if (b.id === 1 || b.id === 3) {
        offsets.set(b.id, { dx: 0, dy: 44 });
        continue;
      }
    }

    // Fallback: push outward opposite to centroid of neighbor buses
    let sx = 0;
    let sy = 0;
    let cnt = 0;
    for (const br of topology.branches) {
      if (br.from === b.id && busById.has(br.to)) {
        const nb = busById.get(br.to)!;
        sx += nb.x - b.x;
        sy += nb.y - b.y;
        cnt += 1;
      } else if (br.to === b.id && busById.has(br.from)) {
        const nb = busById.get(br.from)!;
        sx += nb.x - b.x;
        sy += nb.y - b.y;
        cnt += 1;
      }
    }
    if (cnt === 0 || (Math.abs(sx) < 1e-3 && Math.abs(sy) < 1e-3)) {
      offsets.set(b.id, { dx: 0, dy: 44 });
    } else {
      const len = Math.hypot(sx, sy);
      offsets.set(b.id, { dx: (-sx / len) * 46, dy: (-sy / len) * 46 });
    }
  }
  return offsets;
}

export function PaperTopologyView({
  topology,
  pfResult,
  liveSnapshot,
  interactiveLive = false,
  onTripSg,
  onCloseSg,
  onSwitchIbr,
  exportName = "topology_sld",
  defaultHeatmap = "off",
  busRiskMap = null,
  branchRiskMap = null,
  defaultPowerFlowArrows = true,
}: PaperTopologyViewProps) {
  const svgRef = useRef<SVGSVGElement | null>(null);
  const [zoom, setZoom] = useState(1);
  const [selected, setSelected] = useState<SelectedItem>(null);
  const [showVoltages, setShowVoltages] = useState(topology.buses.length <= 45);
  const [heatmapMode, setHeatmapMode] = useState<SldHeatmapMode>(defaultHeatmap);
  const [showFlowArrows, setShowFlowArrows] = useState(defaultPowerFlowArrows);
  const isDense = topology.buses.length > 50;

  const busIndexById = useMemo(() => {
    const m = new Map<number, number>();
    topology.buses.forEach((b, i) => m.set(b.id, i));
    return m;
  }, [topology.buses]);

  const busById = useMemo(() => {
    const m = new Map<number, BusNode>();
    topology.buses.forEach((b) => m.set(b.id, b));
    return m;
  }, [topology.buses]);

  const outwardOffsets = useMemo(() => computeOutwardOffsets(topology), [topology]);

  const W = topology.view_box?.width ?? 1000;
  const H = topology.view_box?.height ?? 640;
  const legendTop = 14;
  const contentOffsetY = 38;
  const totalH = H + contentOffsetY;

  const busVoltageMag = (busIdx: number): number | null => {
    if (liveSnapshot && liveSnapshot.bus_v_mag && busIdx < liveSnapshot.bus_v_mag.length) {
      return liveSnapshot.bus_v_mag[busIdx];
    }
    if (pfResult && pfResult.converged && busIdx < pfResult.v_mag.length) {
      return pfResult.v_mag[busIdx];
    }
    return null;
  };

  const busAngleDeg = (busIdx: number): number | null => {
    if (liveSnapshot && liveSnapshot.bus_v_ang_rad && busIdx < liveSnapshot.bus_v_ang_rad.length) {
      return (liveSnapshot.bus_v_ang_rad[busIdx] * 180) / Math.PI;
    }
    if (pfResult && pfResult.converged && busIdx < pfResult.v_ang_deg.length) {
      return pfResult.v_ang_deg[busIdx];
    }
    return null;
  };

  return (
    <div className="paper-plot-frame flex flex-col">
      {/* Toolbar */}
      <div className="px-4 py-2.5 border-b border-[#DCE6F4] flex flex-wrap items-center justify-between gap-2">
        <div className="flex items-center gap-2">
          <span className="text-xs font-bold text-[#0F2557] uppercase tracking-wider">Single-Line Diagram</span>
          <span className="px-2 py-0.5 rounded bg-[#EFF6FF] text-[#1D4ED8] text-[11px] font-semibold">
            {caseDisplayName(topology.case_id, topology.name)}
          </span>
        </div>

        <div className="flex flex-wrap items-center gap-1.5">
          {/* Live Heatmap Selector */}
          <div className="inline-flex items-center rounded-md border border-[#CBD5E1] bg-white overflow-hidden text-[11px] font-medium">
            <span className="px-2 py-1 bg-[#F8FAFC] text-[#64748B] border-r border-[#E2E8F0] inline-flex items-center gap-1">
              <Flame className="w-3 h-3 text-[#EA580C]" /> Heatmap
            </span>
            {(
              [
                ["off", "Off"],
                ["voltage", "|V|"],
                ["frequency", "f"],
                ["risk", "Risk"],
              ] as Array<[SldHeatmapMode, string]>
            ).map(([m, lbl]) => (
              <button
                key={m}
                type="button"
                onClick={() => setHeatmapMode(m)}
                className={`h-7 px-2 transition-colors ${
                  heatmapMode === m ? "bg-[#1D4ED8] text-white font-semibold" : "text-[#475569] hover:bg-[#F1F5F9]"
                }`}
              >
                {lbl}
              </button>
            ))}
          </div>
          <button
            type="button"
            onClick={() => setShowFlowArrows((v) => !v)}
            title="แสดงลูกศรทิศทางกำลังไฟฟ้าไหล P_ij"
            className={`h-7 px-2.5 rounded-md text-xs font-medium border transition-colors inline-flex items-center gap-1 ${
              showFlowArrows
                ? "bg-[#EFF6FF] border-[#BFDBFE] text-[#1D4ED8]"
                : "bg-white border-[#CBD5E1] text-[#475569] hover:bg-[#F8FAFC]"
            }`}
          >
            <Wind className="w-3 h-3" /> Flow P
          </button>
          <button
            type="button"
            onClick={() => setShowVoltages((v) => !v)}
            className={`h-7 px-2.5 rounded-md text-xs font-medium border transition-colors ${
              showVoltages
                ? "bg-[#EFF6FF] border-[#BFDBFE] text-[#1D4ED8]"
                : "bg-white border-[#CBD5E1] text-[#475569] hover:bg-[#F8FAFC]"
            }`}
          >
            {showVoltages ? "ซ่อน |V|" : "แสดง |V|"}
          </button>
          <button
            type="button"
            onClick={() => setZoom((z) => Math.max(0.7, Number((z - 0.15).toFixed(2))))}
            title="ย่อ"
            className="h-7 w-7 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#F8FAFC] flex items-center justify-center text-[#334155]"
          >
            <ZoomOut className="w-3.5 h-3.5" />
          </button>
          <button
            type="button"
            onClick={() => setZoom(1)}
            title="รีเซ็ตขนาด"
            className="h-7 px-2 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#F8FAFC] text-xs font-mono text-[#334155] flex items-center gap-1"
          >
            <LocateFixed className="w-3 h-3" />
            {Math.round(zoom * 100)}%
          </button>
          <button
            type="button"
            onClick={() => setZoom((z) => Math.min(2.4, Number((z + 0.15).toFixed(2))))}
            title="ขยาย"
            className="h-7 w-7 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#F8FAFC] flex items-center justify-center text-[#334155]"
          >
            <ZoomIn className="w-3.5 h-3.5" />
          </button>
          <button
            type="button"
            onClick={() => svgRef.current && exportSvgElement(svgRef.current, `${exportName}.svg`)}
            className="h-7 px-2.5 rounded-md border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] hover:border-[#BFDBFE] text-xs font-medium text-[#0F2557] flex items-center gap-1"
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

      {/* Pure White SVG Schematic Canvas + Optional Inspector Strip */}
      <div className="p-3 bg-white rounded-b-xl overflow-auto relative">
        <div
          style={{ width: `${zoom * 100}%`, minWidth: "100%" }}
          className="transition-[width] duration-150 mx-auto"
        >
          <svg
            ref={svgRef}
            viewBox={`0 0 ${W} ${totalH}`}
            className="w-full h-auto block select-none"
            style={{ background: "#FFFFFF", fontFamily: "'Source Serif 4', Georgia, serif" }}
          >
            {/* Paper Top Legend Box (matching Fig. 4 / Fig. 5 in topology_ieee14_r02) */}
            <g transform={`translate(36, ${legendTop})`}>
              <rect x={0} y={0} width={W - 72} height={32} fill="#FFFFFF" stroke="#000000" strokeWidth={1.0} />
              {/* SG symbol */}
              <circle cx={26} cy={16} r={9} fill="#FFFFFF" stroke={PAPER_COLORS.tripRed} strokeWidth={1.8} />
              <path
                d="M20.5,16 Q23.25,11.5 26,16 T31.5,16"
                fill="none"
                stroke={PAPER_COLORS.tripRed}
                strokeWidth={1.6}
              />
              <text x={42} y={20} fontSize={13} fontWeight="bold" fill={PAPER_COLORS.tripRed}>
                SG (Slack / PV)
              </text>

              {/* IBR GFM symbol */}
              <rect x={185} y={8} width={22} height={16} fill={PAPER_COLORS.primaryBlue} stroke={PAPER_COLORS.primaryBlue} strokeWidth={1.6} />
              <line x1={189} y1={11} x2={203} y2={21} stroke="#FFFFFF" strokeWidth={1.4} />
              <text x={214} y={20} fontSize={13} fontWeight="bold" fill={PAPER_COLORS.primaryBlue}>
                IBR (GFM Mode)
              </text>

              {/* IBR GFL symbol */}
              <rect x={360} y={8} width={22} height={16} fill={PAPER_COLORS.gfmTint} stroke={PAPER_COLORS.analyticBlue} strokeWidth={1.6} />
              <line x1={364} y1={11} x2={378} y2={21} stroke={PAPER_COLORS.analyticBlue} strokeWidth={1.4} />
              <text x={389} y={20} fontSize={13} fontWeight="bold" fill="#334155">
                IBR (GFL Mode)
              </text>

              {/* Transformer */}
              <circle cx={532} cy={16} r={5.5} fill="#FFFFFF" stroke="#000000" strokeWidth={1.5} />
              <circle cx={540} cy={16} r={5.5} fill="none" stroke="#000000" strokeWidth={1.5} />
              <text x={553} y={20} fontSize={13} fill="#000000">
                Transformer
              </text>

              {/* Load */}
              <line x1={666} y1={7} x2={666} y2={22} stroke={PAPER_COLORS.loadGreen} strokeWidth={1.7} />
              <polygon points="666,26 662.5,19 669.5,19" fill={PAPER_COLORS.loadGreen} />
              <text x={677} y={20} fontSize={13} fill={PAPER_COLORS.loadGreen}>
                Load (PQ)
              </text>

              {/* Bus */}
              <line x1={778} y1={16} x2={804} y2={16} stroke="#000000" strokeWidth={3.4} />
              <text x={812} y={20} fontSize={13} fill="#000000">
                Busbar
              </text>
            </g>

            {/* Diagram Layer */}
            <g transform={`translate(0, ${contentOffsetY})`}>
              {/* 1. Transmission Lines, Transformers & Live Power Flow Arrows */}
              {topology.branches.map((br) => {
                const u = busById.get(br.from);
                const v = busById.get(br.to);
                if (!u || !v) return null;
                const mx = (u.x + v.x) / 2;
                const my = (u.y + v.y) / 2;
                const len = Math.max(1, Math.hypot(v.x - u.x, v.y - u.y));
                const ux = (v.x - u.x) / len;
                const uy = (v.y - u.y) / len;

                // Estimate active power flow P_ij (pu) from live snapshot or PF angles
                const ui = busIndexById.get(br.from);
                const vi = busIndexById.get(br.to);
                let pFlow = 0;
                if (showFlowArrows && br.status !== 0 && ui !== undefined && vi !== undefined) {
                  const vu = busVoltageMag(ui);
                  const vv = busVoltageMag(vi);
                  const au = busAngleDeg(ui);
                  const av = busAngleDeg(vi);
                  if (vu !== null && vv !== null && au !== null && av !== null) {
                    const dRad = ((au - av) * Math.PI) / 180;
                    const z2 = br.r_pu * br.r_pu + br.x_pu * br.x_pu;
                    if (z2 > 1e-10) {
                      const g = br.r_pu / z2;
                      const bSeries = -br.x_pu / z2;
                      pFlow = vu * vu * g - vu * vv * (g * Math.cos(dRad) + bSeries * Math.sin(dRad));
                    }
                  }
                }
                const dir = pFlow >= 0 ? 1 : -1;
                const magFlow = Math.abs(pFlow);
                const showArrow = showFlowArrows && br.status !== 0 && magFlow > 0.04 && len > 26;
                const arrowSz = Math.min(7.5, 4.2 + Math.min(3.3, magFlow * 0.6));
                const ax = mx + (br.is_transformer ? ux * 13 * dir : 0);
                const ay = my + (br.is_transformer ? uy * 13 * dir : 0);
                const px = -uy;
                const py = ux;

                const brRisk = branchRiskMap?.[String(br.index)];
                const lineStroke =
                  br.status === 0
                    ? "#94A3B8"
                    : heatmapMode === "risk" && brRisk !== undefined
                      ? riskHeatColor(brRisk)
                      : "#262626";
                const lineW =
                  br.status === 0
                    ? 1.1
                    : heatmapMode === "risk" && brRisk !== undefined && brRisk >= 0.45
                      ? 2.8
                      : isDense
                        ? 1.1
                        : 1.45;

                return (
                  <g key={`br-${br.index}`}>
                    <line
                      x1={u.x}
                      y1={u.y}
                      x2={v.x}
                      y2={v.y}
                      stroke={lineStroke}
                      strokeWidth={lineW}
                      strokeDasharray={br.status === 0 ? "5,4" : undefined}
                    />
                    {showArrow && (
                      <polygon
                        points={`${ax + ux * arrowSz * dir},${ay + uy * arrowSz * dir} ${ax - ux * arrowSz * 0.6 * dir + px * arrowSz * 0.65},${ay - uy * arrowSz * 0.6 * dir + py * arrowSz * 0.65} ${ax - ux * arrowSz * 0.6 * dir - px * arrowSz * 0.65},${ay - uy * arrowSz * 0.6 * dir - py * arrowSz * 0.65}`}
                        fill="#2563EB"
                        opacity={Math.min(0.95, 0.45 + magFlow * 0.12)}
                      />
                    )}
                    {br.is_transformer && (
                      <g>
                        <circle
                          cx={mx - ux * 4}
                          cy={my - uy * 4}
                          r={isDense ? 3.8 : 5.2}
                          fill="#FFFFFF"
                          stroke="#000000"
                          strokeWidth={1.25}
                        />
                        <circle
                          cx={mx + ux * 4}
                          cy={my + uy * 4}
                          r={isDense ? 3.8 : 5.2}
                          fill="#FFFFFF"
                          stroke="#000000"
                          strokeWidth={1.25}
                        />
                      </g>
                    )}
                  </g>
                );
              })}

              {/* 2. PQ Load Arrows */}
              {topology.buses.map((b) => {
                if (Math.abs(b.p_load_pu) < 1e-6 && Math.abs(b.q_load_pu) < 1e-6) return null;
                return (
                  <g key={`load-${b.id}`}>
                    <line
                      x1={b.x - 8}
                      y1={b.y + 2}
                      x2={b.x - 8}
                      y2={b.y + 20}
                      stroke={PAPER_COLORS.loadGreen}
                      strokeWidth={1.6}
                    />
                    <polygon
                      points={`${b.x - 8},${b.y + 24} ${b.x - 11.5},${b.y + 17} ${b.x - 4.5},${b.y + 17}`}
                      fill={PAPER_COLORS.loadGreen}
                    />
                  </g>
                );
              })}

              {/* 3. Buses, Live Heatmap Halo & Optional |V| labels */}
              {topology.buses.map((b, bi) => {
                const isSel = selected?.kind === "bus" && selected.bus.id === b.id;
                const vmag = busVoltageMag(bi);
                const lowV = vmag !== null && (vmag < 0.9 || vmag > 1.1);
                let heatCol: string | null = null;
                if (heatmapMode === "voltage" && vmag !== null) {
                  heatCol = voltageHeatColor(vmag);
                } else if (heatmapMode === "frequency" && liveSnapshot) {
                  const localIbr = liveSnapshot.ibrs.find((r) => r.bus_ext === b.id);
                  const fVal = localIbr ? localIbr.f_local_hz : liveSnapshot.f_sys_hz;
                  heatCol = freqHeatColor(fVal - topology.f_base_hz);
                } else if (heatmapMode === "risk" && busRiskMap) {
                  const rk = busRiskMap[String(b.id)];
                  if (rk !== undefined) heatCol = riskHeatColor(rk);
                }
                const barHalf = isDense ? 8 : 14;
                return (
                  <g
                    key={`bus-${b.id}`}
                    onClick={() => setSelected({ kind: "bus", bus: b, busIndex: bi })}
                    className="cursor-pointer"
                  >
                    {heatCol && (
                      <circle
                        cx={b.x}
                        cy={b.y}
                        r={isDense ? 11 : 18}
                        fill={heatCol}
                        opacity={0.22}
                        stroke={heatCol}
                        strokeWidth={1.3}
                      />
                    )}
                    {isSel && (
                      <circle
                        cx={b.x}
                        cy={b.y}
                        r={isDense ? 12 : 16}
                        fill="rgba(29,78,216,0.12)"
                        stroke="#1D4ED8"
                        strokeWidth={1.8}
                      />
                    )}
                    <line
                      x1={b.x - barHalf}
                      y1={b.y}
                      x2={b.x + barHalf}
                      y2={b.y}
                      stroke={heatCol ?? "#000000"}
                      strokeWidth={isDense ? 2.8 : 3.6}
                      strokeLinecap="round"
                    />
                    <rect x={b.x - 16} y={b.y - 10} width={32} height={20} fill="transparent" />
                    <text
                      x={b.x + barHalf + 3}
                      y={b.y - 4}
                      fontSize={isDense ? 8.8 : 12.5}
                      fontWeight="bold"
                      fill="#000000"
                    >
                      {b.id}
                    </text>
                    {showVoltages && vmag !== null && (
                      <text
                        x={b.x + barHalf + 3}
                        y={b.y + 8}
                        fontSize={isDense ? 7.8 : 10}
                        fontFamily="'JetBrains Mono', monospace"
                        fontWeight="600"
                        fill={lowV ? PAPER_COLORS.tripRed : "#1D4ED8"}
                      >
                        {vmag.toFixed(3)}pu
                      </text>
                    )}
                  </g>
                );
              })}

              {/* 4. Synchronous Generators */}
              {topology.sgs.map((sg) => {
                const b = busById.get(sg.bus);
                if (!b) return null;
                const off = outwardOffsets.get(sg.bus) ?? { dx: 0, dy: 44 };
                const gx = b.x + off.dx;
                const gy = b.y + off.dy;
                const liveSg = liveSnapshot?.sgs.find((s) => s.id === sg.id || s.index === sg.index);
                const isOnline = liveSg ? liveSg.online === 1 : sg.online === 1;
                const strokeCol = isOnline ? PAPER_COLORS.tripRed : "#94A3B8";
                const isSel = selected?.kind === "sg" && selected.sgIndex === sg.index;
                const labelDy = off.dy < 0 ? -19 : 23;

                return (
                  <g
                    key={`sg-${sg.id}`}
                    onClick={() => setSelected({ kind: "sg", sgIndex: sg.index })}
                    className="cursor-pointer"
                  >
                    <line
                      x1={b.x}
                      y1={b.y}
                      x2={gx}
                      y2={gy}
                      stroke={strokeCol}
                      strokeWidth={1.7}
                      strokeDasharray={isOnline ? undefined : "4,3"}
                    />
                    {isSel && (
                      <circle cx={gx} cy={gy} r={17} fill="rgba(29,78,216,0.12)" stroke="#1D4ED8" strokeWidth={1.8} />
                    )}
                    <circle
                      cx={gx}
                      cy={gy}
                      r={11.5}
                      fill="#FFFFFF"
                      stroke={strokeCol}
                      strokeWidth={2.0}
                      strokeDasharray={isOnline ? undefined : "3,2"}
                    />
                    <path
                      d={`M${gx - 6.5},${gy} Q${gx - 3.25},${gy - 5} ${gx},${gy} T${gx + 6.5},${gy}`}
                      fill="none"
                      stroke={strokeCol}
                      strokeWidth={1.7}
                    />
                    <text
                      x={gx}
                      y={gy + labelDy}
                      textAnchor="middle"
                      fontSize={12}
                      fontWeight="bold"
                      fill={strokeCol}
                    >
                      {sg.id}
                      {!isOnline ? " (TRIP)" : ""}
                    </text>
                  </g>
                );
              })}

              {/* 5. Dual-Mode IBRs (Blue Solid = GFM, Soft White = GFL) */}
              {topology.ibrs.map((ibr) => {
                const b = busById.get(ibr.bus);
                if (!b) return null;
                const off = outwardOffsets.get(ibr.bus) ?? { dx: 0, dy: 44 };
                const ix = b.x + off.dx;
                const iy = b.y + off.dy;
                const liveIbr = liveSnapshot?.ibrs.find((r) => r.id === ibr.id || r.index === ibr.index);
                const isOnline = liveIbr ? liveIbr.online === 1 : ibr.online === 1;
                const mode = liveIbr ? liveIbr.mode : ibr.initial_mode === "GFM" ? 1 : 0;
                const isGfm = isOnline && mode === 1;
                const isSel = selected?.kind === "ibr" && selected.ibrIndex === ibr.index;

                let labelX = ix;
                let labelY = iy + (off.dy < 0 ? -17 : 22);
                let anchor: "middle" | "start" | "end" = "middle";
                if (Math.abs(off.dx) > Math.abs(off.dy)) {
                  labelX = ix + (off.dx > 0 ? 18 : -18);
                  labelY = iy + 4;
                  anchor = off.dx > 0 ? "start" : "end";
                }

                return (
                  <g
                    key={`ibr-${ibr.id}`}
                    onClick={() => setSelected({ kind: "ibr", ibrIndex: ibr.index })}
                    className="cursor-pointer"
                  >
                    <line
                      x1={b.x}
                      y1={b.y}
                      x2={ix}
                      y2={iy}
                      stroke={isGfm ? PAPER_COLORS.primaryBlue : PAPER_COLORS.analyticBlue}
                      strokeWidth={isGfm ? 2.1 : 1.6}
                      strokeDasharray={isOnline ? undefined : "4,3"}
                    />
                    {isSel && (
                      <rect
                        x={ix - 18}
                        y={iy - 14}
                        width={36}
                        height={28}
                        rx={4}
                        fill="rgba(29,78,216,0.12)"
                        stroke="#1D4ED8"
                        strokeWidth={1.8}
                      />
                    )}
                    <rect
                      x={ix - 13}
                      y={iy - 9.5}
                      width={26}
                      height={19}
                      fill={!isOnline ? "#E2E8F0" : isGfm ? PAPER_COLORS.primaryBlue : PAPER_COLORS.gfmTint}
                      stroke={!isOnline ? "#94A3B8" : PAPER_COLORS.primaryBlue}
                      strokeWidth={2.0}
                    />
                    <line
                      x1={ix - 8}
                      y1={iy - 6}
                      x2={ix + 8}
                      y2={iy + 6}
                      stroke={isGfm ? "#FFFFFF" : PAPER_COLORS.primaryBlue}
                      strokeWidth={1.5}
                    />
                    <text
                      x={labelX}
                      y={labelY}
                      textAnchor={anchor}
                      fontSize={12}
                      fontWeight="bold"
                      fill={isGfm ? PAPER_COLORS.primaryBlue : "#1E3A8A"}
                    >
                      {ibr.id} ({!isOnline ? "OFF" : isGfm ? "GFM" : "GFL"})
                    </text>
                  </g>
                );
              })}
            </g>
          </svg>
        </div>

        {/* Selected Node Details Bar */}
        {selected && (
          <div className="mt-3 p-3 rounded-lg bg-[#EFF6FF] border border-[#BFDBFE] flex flex-wrap items-center justify-between gap-3 text-xs">
            {selected.kind === "bus" && (
              <div className="flex flex-wrap items-center gap-4">
                <span className="font-bold text-[#0F2557]">
                  Bus {selected.bus.id} ({selected.bus.type})
                </span>
                <span className="font-mono text-[#1E3A8A]">
                  |V| = {busVoltageMag(selected.busIndex)?.toFixed(5) ?? selected.bus.v_spec_pu.toFixed(4)} pu
                </span>
                <span className="font-mono text-[#1E3A8A]">
                  θ = {busAngleDeg(selected.busIndex)?.toFixed(3) ?? selected.bus.angle_deg.toFixed(2)}°
                </span>
                <span className="font-mono text-[#475569]">
                  Load = {selected.bus.p_load_pu.toFixed(3)} + j{selected.bus.q_load_pu.toFixed(3)} pu
                </span>
              </div>
            )}

            {selected.kind === "sg" && (() => {
              const sg = topology.sgs[selected.sgIndex];
              const live = liveSnapshot?.sgs.find((s) => s.index === sg.index);
              const online = live ? live.online === 1 : sg.online === 1;
              return (
                <>
                  <div className="flex flex-wrap items-center gap-4">
                    <span className="font-bold text-[#B91C1C]">
                      {sg.id} @ Bus {sg.bus} ({sg.kind})
                    </span>
                    <span className="font-mono text-[#334155]">Mbase = {sg.mbase_mva.toFixed(1)} MVA · H = {sg.h_s.toFixed(2)} s</span>
                    {live && (
                      <span className="font-mono text-[#0F2557]">
                        f = {(live.omega_pu * topology.f_base_hz).toFixed(4)} Hz · P = {live.p_sys_pu.toFixed(3)} pu · Q = {live.q_sys_pu.toFixed(3)} pu
                      </span>
                    )}
                  </div>
                  {interactiveLive && (
                    <div className="flex items-center gap-2">
                      {online ? (
                        <button
                          type="button"
                          onClick={() => onTripSg?.(sg.index)}
                          className="h-7 px-3 rounded-md bg-[#DC2626] hover:bg-[#B91C1C] text-white font-semibold"
                        >
                          Trip {sg.id}
                        </button>
                      ) : (
                        <button
                          type="button"
                          onClick={() => onCloseSg?.(sg.index)}
                          className="h-7 px-3 rounded-md bg-[#1D4ED8] hover:bg-[#1E40AF] text-white font-semibold"
                        >
                          Reclose {sg.id}
                        </button>
                      )}
                    </div>
                  )}
                </>
              );
            })()}

            {selected.kind === "ibr" && (() => {
              const ibr = topology.ibrs[selected.ibrIndex];
              const live = liveSnapshot?.ibrs.find((r) => r.index === ibr.index);
              const mode = live ? live.mode : ibr.initial_mode === "GFM" ? 1 : 0;
              return (
                <>
                  <div className="flex flex-wrap items-center gap-4">
                    <span className="font-bold text-[#0000CC]">
                      {ibr.id} @ Bus {ibr.bus} ({mode === 1 ? "GFM" : "GFL"})
                    </span>
                    <span className="font-mono text-[#334155]">Rating = {ibr.rating_mva.toFixed(1)} MVA</span>
                    {live && (
                      <span className="font-mono text-[#0F2557]">
                        V = {live.v_mag_pu.toFixed(4)} pu · P = {live.p_sys_pu.toFixed(3)} pu · Q = {live.q_sys_pu.toFixed(3)} pu · Φ = {live.severity_index.toFixed(3)}
                      </span>
                    )}
                  </div>
                  {interactiveLive && (
                    <button
                      type="button"
                      onClick={() => onSwitchIbr?.(ibr.index, mode === 1 ? 0 : 1)}
                      className="h-7 px-3 rounded-md bg-[#1D4ED8] hover:bg-[#1E40AF] text-white font-semibold"
                    >
                      สลับโหมดเป็น {mode === 1 ? "GFL (0)" : "GFM (1)"}
                    </button>
                  )}
                </>
              );
            })()}

            <button
              type="button"
              onClick={() => setSelected(null)}
              className="text-xs font-medium text-[#475569] hover:text-[#0F2557] ml-auto"
            >
              ปิดแถบข้อมูล
            </button>
          </div>
        )}
      </div>
    </div>
  );
}
