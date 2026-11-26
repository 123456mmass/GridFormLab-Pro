"use client";

import React from "react";
import type { SssaModalMode } from "@/lib/types";

interface ModeShapeCompassProps {
  mode: SssaModalMode | null;
}

export function ModeShapeCompass({ mode }: ModeShapeCompassProps) {
  const S = 260;
  const cx = S / 2;
  const cy = S / 2;
  const R = 92;

  return (
    <div className="card-surface p-4 flex flex-col">
      <div className="mb-2">
        <h3 className="text-xs font-bold text-[#0F2557]">Mode Shape Phasor Compass</h3>
        <div className="text-[11px] text-[#64748B]">
          ทิศทางเฟสของมุมโรเตอร์ SG (แดง) และมุม PLL/VSG ของ IBR (น้ำเงิน)
        </div>
      </div>

      {!mode || mode.mode_shape.length === 0 ? (
        <div className="flex-1 flex items-center justify-center text-xs text-[#64748B] py-10">
          ไม่มีข้อมูล Angle Mode Shape สำหรับโหมดนี้
        </div>
      ) : (
        <div className="flex flex-col items-center">
          <svg viewBox={`0 0 ${S} ${S}`} className="w-full max-w-[260px] h-auto select-none">
            {/* Polar Grid */}
            <circle cx={cx} cy={cy} r={R} fill="#F8FAFC" stroke="#CBD5E1" strokeWidth={1.1} />
            <circle cx={cx} cy={cy} r={R * 0.66} fill="none" stroke="#E2E8F0" strokeWidth={0.9} strokeDasharray="3,3" />
            <circle cx={cx} cy={cy} r={R * 0.33} fill="none" stroke="#E2E8F0" strokeWidth={0.9} strokeDasharray="3,3" />
            <line x1={cx - R - 8} y1={cy} x2={cx + R + 8} y2={cy} stroke="#CBD5E1" strokeWidth={1} />
            <line x1={cx} y1={cy - R - 8} x2={cx} y2={cy + R + 8} stroke="#CBD5E1" strokeWidth={1} />

            <text x={cx + R + 10} y={cy + 3} fontSize={9.5} fill="#64748B">0°</text>
            <text x={cx - R - 24} y={cy + 3} fontSize={9.5} fill="#64748B">180°</text>
            <text x={cx - 8} y={cy - R - 10} fontSize={9.5} fill="#64748B">+90°</text>
            <text x={cx - 10} y={cy + R + 18} fontSize={9.5} fill="#64748B">-90°</text>

            {/* Phasor Vectors */}
            {mode.mode_shape.slice(0, 10).map((ph, idx) => {
              const rad = (ph.angle_deg * Math.PI) / 180;
              const len = Math.max(0.08, ph.magnitude) * R;
              const x2 = cx + len * Math.cos(rad);
              const y2 = cy - len * Math.sin(rad);
              const isIbr = ph.device.toUpperCase().includes("IBR");
              const col = isIbr ? "#1D4ED8" : "#DC2626";
              const lx = cx + (len + 12) * Math.cos(rad);
              const ly = cy - (len + 12) * Math.sin(rad);
              return (
                <g key={`${ph.device}-${idx}`}>
                  <line x1={cx} y1={cy} x2={x2} y2={y2} stroke={col} strokeWidth={2.0} />
                  <circle cx={x2} cy={y2} r={3.2} fill={col} />
                  {ph.magnitude >= 0.2 && (
                    <text
                      x={Math.max(18, Math.min(S - 18, lx))}
                      y={Math.max(12, Math.min(S - 8, ly + 3))}
                      textAnchor="middle"
                      fontSize={9.5}
                      fontWeight="bold"
                      fill={col}
                    >
                      {ph.device}
                    </text>
                  )}
                </g>
              );
            })}
            <circle cx={cx} cy={cy} r={3} fill="#0F2557" />
          </svg>
        </div>
      )}
    </div>
  );
}
