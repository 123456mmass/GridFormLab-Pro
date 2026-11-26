import { PAPER_COLORS, computeNiceTicks, formatTickNumber } from "@/lib/paper-theme";
import type { ModeInterval } from "@/lib/types";

function downloadBlob(blob: Blob, filename: string): void {
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  document.body.removeChild(a);
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

export function exportSvgElement(svgEl: SVGSVGElement, filename: string): void {
  const clone = svgEl.cloneNode(true) as SVGSVGElement;
  if (!clone.getAttribute("xmlns")) {
    clone.setAttribute("xmlns", "http://www.w3.org/2000/svg");
  }
  const vb = clone.viewBox.baseVal;
  const w = vb && vb.width ? vb.width : svgEl.clientWidth || 800;
  const h = vb && vb.height ? vb.height : svgEl.clientHeight || 500;
  if (!clone.getAttribute("width")) clone.setAttribute("width", String(w));
  if (!clone.getAttribute("height")) clone.setAttribute("height", String(h));

  const bg = document.createElementNS("http://www.w3.org/2000/svg", "rect");
  bg.setAttribute("x", "0");
  bg.setAttribute("y", "0");
  bg.setAttribute("width", String(w));
  bg.setAttribute("height", String(h));
  bg.setAttribute("fill", "#FFFFFF");
  clone.insertBefore(bg, clone.firstChild);

  const serializer = new XMLSerializer();
  const str = '<?xml version="1.0" encoding="UTF-8"?>\n' + serializer.serializeToString(clone);
  downloadBlob(new Blob([str], { type: "image/svg+xml;charset=utf-8" }), filename);
}

export function exportSvgToPng(svgEl: SVGSVGElement, filename: string, scale = 3): void {
  const vb = svgEl.viewBox.baseVal;
  const w = vb && vb.width ? vb.width : svgEl.clientWidth || 800;
  const h = vb && vb.height ? vb.height : svgEl.clientHeight || 500;
  const clone = svgEl.cloneNode(true) as SVGSVGElement;
  clone.setAttribute("xmlns", "http://www.w3.org/2000/svg");
  clone.setAttribute("width", String(w));
  clone.setAttribute("height", String(h));

  const serializer = new XMLSerializer();
  const svgStr = serializer.serializeToString(clone);
  const svgBlob = new Blob([svgStr], { type: "image/svg+xml;charset=utf-8" });
  const url = URL.createObjectURL(svgBlob);

  const img = new Image();
  img.onload = () => {
    const canvas = document.createElement("canvas");
    canvas.width = Math.round(w * scale);
    canvas.height = Math.round(h * scale);
    const ctx = canvas.getContext("2d");
    if (ctx) {
      ctx.fillStyle = "#FFFFFF";
      ctx.fillRect(0, 0, canvas.width, canvas.height);
      ctx.scale(scale, scale);
      ctx.drawImage(img, 0, 0, w, h);
      canvas.toBlob((blob) => {
        if (blob) downloadBlob(blob, filename);
      }, "image/png");
    }
    URL.revokeObjectURL(url);
  };
  img.src = url;
}

export function exportContainerToPng(containerEl: HTMLElement, filename: string, scale = 3): void {
  const rect = containerEl.getBoundingClientRect();
  const w = Math.max(100, Math.round(rect.width));
  const h = Math.max(100, Math.round(rect.height));
  const out = document.createElement("canvas");
  out.width = w * scale;
  out.height = h * scale;
  const ctx = out.getContext("2d");
  if (!ctx) return;

  ctx.fillStyle = "#FFFFFF";
  ctx.fillRect(0, 0, out.width, out.height);

  // Render all positioned canvas elements first, then SVG overlays
  const canvases = Array.from(containerEl.querySelectorAll("canvas"));
  for (const c of canvases) {
    const cr = c.getBoundingClientRect();
    const dx = (cr.left - rect.left) * scale;
    const dy = (cr.top - rect.top) * scale;
    const dw = cr.width * scale;
    const dh = cr.height * scale;
    if (dw > 0 && dh > 0) {
      ctx.drawImage(c, dx, dy, dw, dh);
    }
  }

  const svgs = Array.from(containerEl.querySelectorAll("svg"));
  let pending = svgs.length;
  if (pending === 0) {
    out.toBlob((b) => b && downloadBlob(b, filename), "image/png");
    return;
  }

  for (const s of svgs) {
    const sr = s.getBoundingClientRect();
    const dx = (sr.left - rect.left) * scale;
    const dy = (sr.top - rect.top) * scale;
    const dw = sr.width * scale;
    const dh = sr.height * scale;
    const clone = s.cloneNode(true) as SVGSVGElement;
    clone.setAttribute("xmlns", "http://www.w3.org/2000/svg");
    clone.setAttribute("width", String(sr.width));
    clone.setAttribute("height", String(sr.height));
    const str = new XMLSerializer().serializeToString(clone);
    const url = URL.createObjectURL(new Blob([str], { type: "image/svg+xml;charset=utf-8" }));
    const img = new Image();
    img.onload = () => {
      ctx.drawImage(img, dx, dy, dw, dh);
      URL.revokeObjectURL(url);
      pending -= 1;
      if (pending === 0) {
        out.toBlob((b) => b && downloadBlob(b, filename), "image/png");
      }
    };
    img.onerror = () => {
      URL.revokeObjectURL(url);
      pending -= 1;
      if (pending === 0) {
        out.toBlob((b) => b && downloadBlob(b, filename), "image/png");
      }
    };
    img.src = url;
  }
}

export interface VectorExportTrace {
  label: string;
  t: ArrayLike<number>;
  y: ArrayLike<number>;
  color: string;
  dash?: number[];
  lineWidth?: number;
}

export interface VectorExportPanel {
  panelTag?: string;
  yLabel: string;
  yMin: number;
  yMax: number;
  traces: VectorExportTrace[];
  haltedAtT?: number | null;
  topGfmIntervals?: ModeInterval[];
}

export interface VectorExportEvent {
  t: number;
  label?: string;
  color: string;
  dash: number[];
}

function escXml(s: string): string {
  return s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/"/g, "&quot;");
}

/** Generate clean standalone vector SVG replicating PaperPlot canvas+SVG output for IEEE publication export. */
export function buildPaperPanelsSvg(opts: {
  panels: VectorExportPanel[];
  xMin: number;
  xMax: number;
  xLabel: string;
  events?: VectorExportEvent[];
  legendItems?: Array<{ label: string; color: string; swatch?: "line" | "box"; dash?: number[] }>;
  width?: number;
}): string {
  const W = opts.width ?? 820;
  const L = 86;
  const R = 26;
  const pw = W - L - R;
  const legH = opts.legendItems && opts.legendItems.length > 0 ? 34 : 12;
  const panelH = 148;
  const ribbonH = 16;
  const ribbonGap = 8;
  const gap = 34;

  let curY = legH + 10;
  const panelBoxes: Array<{ p: VectorExportPanel; top: number; ribbonTop?: number }> = [];
  for (const p of opts.panels) {
    let rTop: number | undefined;
    if (p.topGfmIntervals) {
      rTop = curY;
      curY += ribbonH + ribbonGap;
    }
    panelBoxes.push({ p, top: curY, ribbonTop: rTop });
    curY += panelH + gap;
  }
  const H = curY + 18;

  const mapX = (tVal: number) => L + ((tVal - opts.xMin) / Math.max(opts.xMax - opts.xMin, 1e-12)) * pw;
  const xTicks = computeNiceTicks(opts.xMin, opts.xMax, 6);

  const lines: string[] = [];
  lines.push(`<svg xmlns="http://www.w3.org/2000/svg" width="${W}" height="${H}" viewBox="0 0 ${W} ${H}" style="font-family: 'Source Serif 4', Georgia, serif; background:#FFFFFF;">`);
  lines.push(`<rect x="0" y="0" width="${W}" height="${H}" fill="#FFFFFF"/>`);

  if (opts.legendItems && opts.legendItems.length > 0) {
    lines.push(`<rect x="${L}" y="8" width="${pw}" height="24" fill="#FFFFFF" stroke="#000000" stroke-width="0.9"/>`);
    const step = pw / opts.legendItems.length;
    opts.legendItems.forEach((it, idx) => {
      const lx = L + 16 + idx * step;
      if (it.swatch === "box") {
        lines.push(`<rect x="${lx}" y="15" width="20" height="10" fill="${it.color}" stroke="#000000" stroke-width="0.8"/>`);
      } else {
        const da = it.dash && it.dash.length ? ` stroke-dasharray="${it.dash.join(",")}"` : "";
        lines.push(`<line x1="${lx}" y1="20" x2="${lx + 24}" y2="20" stroke="${it.color}" stroke-width="2"${da}/>`);
      }
      lines.push(`<text x="${lx + 30}" y="24" font-size="12" fill="#000000">${escXml(it.label)}</text>`);
    });
  }

  panelBoxes.forEach(({ p, top, ribbonTop }, idx) => {
    const clipId = `clip_p_${idx}`;
    lines.push(`<defs><clipPath id="${clipId}"><rect x="${L}" y="${top}" width="${pw}" height="${panelH}"/></clipPath></defs>`);

    if (ribbonTop !== undefined && p.topGfmIntervals) {
      lines.push(`<text x="${L - 8}" y="${ribbonTop + 12}" text-anchor="end" font-size="11" fill="#000000">GFM</text>`);
      lines.push(`<rect x="${L}" y="${ribbonTop}" width="${pw}" height="${ribbonH}" fill="#FFFFFF" stroke="#000000" stroke-width="1.2"/>`);
      for (const iv of p.topGfmIntervals) {
        const x1 = Math.max(L, Math.min(L + pw, mapX(iv.start_t)));
        const x2 = Math.max(L, Math.min(L + pw, mapX(iv.end_t)));
        if (x2 > x1) {
          lines.push(`<rect x="${x1.toFixed(2)}" y="${ribbonTop}" width="${(x2 - x1).toFixed(2)}" height="${ribbonH}" fill="${PAPER_COLORS.primaryBlue}"/>`);
        }
      }
    }

    const yTicks = computeNiceTicks(p.yMin, p.yMax, 5);
    const mapY = (yVal: number) => top + panelH - ((yVal - p.yMin) / Math.max(p.yMax - p.yMin, 1e-12)) * panelH;

    // Grid
    for (const xt of xTicks) {
      const gx = mapX(xt);
      lines.push(`<line x1="${gx.toFixed(2)}" y1="${top}" x2="${gx.toFixed(2)}" y2="${top + panelH}" stroke="${PAPER_COLORS.gridGray}" stroke-width="0.8" stroke-dasharray="4,3"/>`);
    }
    for (const yt of yTicks) {
      const gy = mapY(yt);
      lines.push(`<line x1="${L}" y1="${gy.toFixed(2)}" x2="${L + pw}" y2="${gy.toFixed(2)}" stroke="${PAPER_COLORS.gridGray}" stroke-width="0.8" stroke-dasharray="4,3"/>`);
    }

    // Event lines
    for (const ev of opts.events ?? []) {
      if (ev.t >= opts.xMin && ev.t <= opts.xMax) {
        const ex = mapX(ev.t);
        lines.push(`<line x1="${ex.toFixed(2)}" y1="${top}" x2="${ex.toFixed(2)}" y2="${top + panelH}" stroke="${ev.color}" stroke-width="1.4" stroke-dasharray="${ev.dash.join(",")}"/>`);
      }
    }

    // Traces (clipped, respecting NaN gaps)
    lines.push(`<g clip-path="url(#${clipId})">`);
    for (const tr of p.traces) {
      const n = Math.min(tr.t.length, tr.y.length);
      const segs: string[] = [];
      let curCmd: string[] = [];
      for (let i = 0; i < n; i++) {
        const tv = tr.t[i];
        const yv = tr.y[i];
        if (!Number.isFinite(tv) || !Number.isFinite(yv)) {
          if (curCmd.length > 1) segs.push(curCmd.join(" "));
          curCmd = [];
          continue;
        }
        const px = mapX(tv).toFixed(2);
        const py = mapY(yv).toFixed(2);
        curCmd.push(`${curCmd.length === 0 ? "M" : "L"}${px},${py}`);
      }
      if (curCmd.length > 1) segs.push(curCmd.join(" "));
      if (segs.length > 0) {
        const da = tr.dash && tr.dash.length ? ` stroke-dasharray="${tr.dash.join(",")}"` : "";
        lines.push(`<path d="${segs.join(" ")}" fill="none" stroke="${tr.color}" stroke-width="${tr.lineWidth ?? 1.6}"${da}/>`);
      }
    }
    if (p.haltedAtT !== undefined && p.haltedAtT !== null && p.haltedAtT >= opts.xMin && p.haltedAtT <= opts.xMax) {
      const hx = mapX(p.haltedAtT);
      lines.push(`<line x1="${hx.toFixed(2)}" y1="${top}" x2="${hx.toFixed(2)}" y2="${top + panelH}" stroke="#000000" stroke-width="1.2" stroke-dasharray="3,3"/>`);
    }
    lines.push(`</g>`);

    // L-border axes (#000000) + outward ticks
    lines.push(`<polyline points="${L},${top} ${L},${top + panelH} ${L + pw},${top + panelH}" fill="none" stroke="#000000" stroke-width="1.4"/>`);
    for (const xt of xTicks) {
      const tx = mapX(xt);
      lines.push(`<line x1="${tx.toFixed(2)}" y1="${top + panelH}" x2="${tx.toFixed(2)}" y2="${top + panelH + 5}" stroke="#000000" stroke-width="1.2"/>`);
      lines.push(`<text x="${tx.toFixed(2)}" y="${top + panelH + 17}" text-anchor="middle" font-size="11.5" fill="#000000">${escXml(formatTickNumber(xt))}</text>`);
    }
    for (const yt of yTicks) {
      const ty = mapY(yt);
      lines.push(`<line x1="${L}" y1="${ty.toFixed(2)}" x2="${L - 5}" y2="${ty.toFixed(2)}" stroke="#000000" stroke-width="1.2"/>`);
      lines.push(`<text x="${L - 8}" y="${(ty + 4).toFixed(2)}" text-anchor="end" font-size="11.5" fill="#000000">${escXml(formatTickNumber(yt))}</text>`);
    }

    // Labels
    lines.push(`<text transform="rotate(-90 22 ${top + panelH / 2})" x="22" y="${top + panelH / 2}" text-anchor="middle" font-size="13" font-weight="bold" fill="#000000">${escXml(p.yLabel)}</text>`);
    if (p.panelTag) {
      lines.push(`<text x="${L + 10}" y="${top + 16}" font-size="12.5" font-weight="bold" fill="#000000">${escXml(p.panelTag)}</text>`);
    }
    if (idx === panelBoxes.length - 1) {
      lines.push(`<text x="${L + pw / 2}" y="${top + panelH + 34}" text-anchor="middle" font-size="13" font-weight="bold" fill="#000000">${escXml(opts.xLabel)}</text>`);
    }
  });

  lines.push(`</svg>`);
  return lines.join("\n");
}

export function downloadSvgString(svgContent: string, filename: string): void {
  downloadBlob(new Blob([svgContent], { type: "image/svg+xml;charset=utf-8" }), filename);
}
