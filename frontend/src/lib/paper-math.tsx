import React from "react";

type MathPart =
  | { kind: "text"; value: string }
  | { kind: "sub"; value: string }
  | { kind: "sup"; value: string };

const MATH_TOKEN_RE = /_(S|min|max|sys|off|i|z|∞|gfl|gfm|c|b|a)(?![A-Za-z0-9_])|\^(ext)(?![A-Za-z0-9_])/g;

export function tokenizeMathLabel(text: string): MathPart[] {
  if (!text) return [];
  const parts: MathPart[] = [];
  let lastIdx = 0;
  MATH_TOKEN_RE.lastIndex = 0;
  let m: RegExpExecArray | null;
  while ((m = MATH_TOKEN_RE.exec(text)) !== null) {
    if (m.index > lastIdx) {
      parts.push({ kind: "text", value: text.slice(lastIdx, m.index) });
    }
    if (m[1] !== undefined) {
      parts.push({ kind: "sub", value: m[1] });
    } else if (m[2] !== undefined) {
      parts.push({ kind: "sup", value: m[2] });
    }
    lastIdx = m.index + m[0].length;
  }
  if (lastIdx < text.length) {
    parts.push({ kind: "text", value: text.slice(lastIdx) });
  }
  return parts;
}

/**
 * Renders typographic subscripts/superscripts inside SVG <text> using tracked <tspan dy>
 * offsets and explicit pixel font sizes for deterministic SVG/PNG export.
 */
export function SvgMathSpans({
  text,
  baseFontSize = 12,
}: {
  text: string;
  baseFontSize?: number;
}) {
  const parts = tokenizeMathLabel(text);
  if (parts.length === 0) return null;
  const subSize = Number((baseFontSize * 0.76).toFixed(1));
  const supSize = Number((baseFontSize * 0.72).toFixed(1));

  let curDy = 0;
  return (
    <>
      {parts.map((part, idx) => {
        if (part.kind === "text") {
          const delta = curDy !== 0 ? -curDy : undefined;
          curDy = 0;
          return (
            <tspan key={idx} dy={delta}>
              {part.value}
            </tspan>
          );
        }
        if (part.kind === "sub") {
          const targetDy = 3;
          const delta = targetDy - curDy;
          curDy = targetDy;
          return (
            <tspan key={idx} dy={delta} fontSize={subSize}>
              {part.value}
            </tspan>
          );
        }
        const targetDy = -5;
        const delta = targetDy - curDy;
        curDy = targetDy;
        return (
          <tspan key={idx} dy={delta} fontSize={supSize}>
            {part.value}
          </tspan>
        );
      })}
    </>
  );
}

/** Renders typographic HTML <sub>/<sup> inside DOM labels, table headers, and pills. */
export function HtmlMathText({ text }: { text: string }) {
  const parts = tokenizeMathLabel(text);
  return (
    <>
      {parts.map((part, idx) => {
        if (part.kind === "sub") {
          return (
            <sub key={idx} className="text-[0.76em] leading-none">
              {part.value}
            </sub>
          );
        }
        if (part.kind === "sup") {
          return (
            <sup key={idx} className="text-[0.72em] leading-none">
              {part.value}
            </sup>
          );
        }
        return <React.Fragment key={idx}>{part.value}</React.Fragment>;
      })}
    </>
  );
}
