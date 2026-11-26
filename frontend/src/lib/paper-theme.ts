/** Visual constants calibrated directly from PAPER_TEMPLATE_SPEC.md (R133/R136) and visual_r136. */

export const PAPER_COLORS = {
  ink: "#000000",
  primaryBlue: "#0000CC",
  analyticBlue: "#214DB4",
  baselineGray: "#7A7A7A",
  alertRed: "#C3232B",
  tripRed: "#CC0000",
  refGray: "#727272",
  gridGray: "#D0D0D0",
  subtleBorder: "#C8C8C8",
  loadGreen: "#008000",
  recoveryTeal: "#1BAF7C",
  disturbanceOrange: "#EB6834",
  surfaceWhite: "#FFFFFF",
  gfmTint: "#EEF2FF",
  gflBorder: "#64748B",
} as const;

export const UI_COLORS = {
  canvas: "#F5F8FC",
  surface: "#FFFFFF",
  border: "#DCE6F4",
  navy: "#0F2557",
  cobalt: "#1D4ED8",
  softBlue: "#EFF6FF",
  slate: "#475569",
} as const;

export const PAPER_DASH = {
  solid: [] as number[],
  limitDash: [6, 4] as number[],
  gridDash: [4, 3] as number[],
  guideDot: [2, 3.5] as number[],
  calloutDashDot: [6, 2.5, 1.5, 2.5] as number[],
  longDash: [8, 4] as number[],
};

export const MULTI_TRACE_PALETTE: ReadonlyArray<{
  color: string;
  dash: number[];
}> = [
  { color: PAPER_COLORS.primaryBlue, dash: [] },
  { color: PAPER_COLORS.alertRed, dash: [] },
  { color: PAPER_COLORS.ink, dash: [] },
  { color: PAPER_COLORS.primaryBlue, dash: [6, 4] },
  { color: PAPER_COLORS.alertRed, dash: [6, 4] },
  { color: PAPER_COLORS.recoveryTeal, dash: [8, 3] },
  { color: PAPER_COLORS.disturbanceOrange, dash: [4, 3] },
  { color: PAPER_COLORS.baselineGray, dash: [] },
];

export function computeNiceTicks(minVal: number, maxVal: number, targetCount = 5): number[] {
  if (!Number.isFinite(minVal) || !Number.isFinite(maxVal)) return [0, 1];
  if (Math.abs(maxVal - minVal) < 1e-12) {
    const center = minVal;
    return [center - 1, center, center + 1];
  }
  const span = maxVal - minVal;
  const rawStep = span / Math.max(2, targetCount);
  const mag = Math.pow(10, Math.floor(Math.log10(rawStep)));
  const norm = rawStep / mag;
  let niceNorm = 1;
  if (norm >= 7.5) niceNorm = 10;
  else if (norm >= 3.5) niceNorm = 5;
  else if (norm >= 1.5) niceNorm = 2;
  const step = niceNorm * mag;
  const start = Math.ceil(minVal / step - 1e-9) * step;
  const end = Math.floor(maxVal / step + 1e-9) * step;
  const ticks: number[] = [];
  for (let v = start; v <= end + step * 0.001 && ticks.length < 15; v += step) {
    ticks.push(Math.abs(v) < step * 1e-9 ? 0 : Number(v.toPrecision(10)));
  }
  return ticks.length >= 2 ? ticks : [minVal, maxVal];
}

export function formatTickNumber(val: number): string {
  if (!Number.isFinite(val)) return "";
  if (Math.abs(val) < 1e-11) return "0";
  if (Math.abs(val) >= 1000 || (Math.abs(val) < 0.01 && Math.abs(val) > 0)) {
    return val.toPrecision(3);
  }
  const s = val.toFixed(4).replace(/\.?0+$/, "");
  return s === "-0" ? "0" : s;
}
