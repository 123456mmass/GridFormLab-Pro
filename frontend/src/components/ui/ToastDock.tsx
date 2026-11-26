"use client";

import React from "react";
import Link from "next/link";
import { AlertTriangle, CheckCircle2, Info, X, XCircle } from "lucide-react";
import { HtmlMathText } from "@/lib/paper-math";
import { useHybridWs } from "@/lib/ws-client";

export function ToastDock() {
  const { toasts, dismissToast } = useHybridWs();
  if (toasts.length === 0) return null;

  return (
    <div className="fixed bottom-5 right-5 z-50 flex flex-col gap-2.5 w-[360px] max-w-[calc(100vw-2rem)] pointer-events-none">
      {toasts.map((t) => {
        const style =
          t.kind === "success"
            ? {
                border: "border-[#86EFAC]",
                accent: "bg-[#16A34A]",
                iconBg: "bg-[#DCFCE7] text-[#15803D]",
                Icon: CheckCircle2,
              }
            : t.kind === "warning"
              ? {
                  border: "border-[#FCD34D]",
                  accent: "bg-[#D97706]",
                  iconBg: "bg-[#FEF3C7] text-[#B45309]",
                  Icon: AlertTriangle,
                }
              : t.kind === "error"
                ? {
                    border: "border-[#FCA5A5]",
                    accent: "bg-[#DC2626]",
                    iconBg: "bg-[#FEE2E2] text-[#B91C1C]",
                    Icon: XCircle,
                  }
                : {
                    border: "border-[#BFDBFE]",
                    accent: "bg-[#1D4ED8]",
                    iconBg: "bg-[#EFF6FF] text-[#1D4ED8]",
                    Icon: Info,
                  };
        const Icon = style.Icon;

        return (
          <div
            key={t.id}
            className={`pointer-events-auto relative overflow-hidden rounded-xl bg-white border ${style.border} shadow-lg p-3.5 pl-4 flex items-start gap-3`}
          >
            <div className={`absolute left-0 top-0 bottom-0 w-1 ${style.accent}`} />
            <div className={`w-8 h-8 rounded-lg ${style.iconBg} flex items-center justify-center shrink-0 mt-0.5`}>
              <Icon className="w-4 h-4" />
            </div>
            <div className="min-w-0 flex-1 space-y-1">
              <div className="text-xs font-bold text-[#0F2557] leading-snug">{t.title}</div>
              <div className="text-[11px] text-[#475569] leading-relaxed break-words">
                <HtmlMathText text={t.message} />
              </div>
              {t.href && (
                <div className="pt-1">
                  <Link
                    href={t.href}
                    onClick={() => dismissToast(t.id)}
                    className="inline-flex items-center h-6 px-2.5 rounded-md bg-[#1D4ED8] hover:bg-[#1E40AF] text-white text-[11px] font-semibold transition-colors"
                  >
                    {t.actionLabel || "เปิดดูผล"}
                  </Link>
                </div>
              )}
            </div>
            <button
              type="button"
              onClick={() => dismissToast(t.id)}
              className="p-1 rounded text-[#94A3B8] hover:text-[#0F2557] hover:bg-[#F1F5F9]"
              aria-label="ปิดการแจ้งเตือน"
            >
              <X className="w-3.5 h-3.5" />
            </button>
          </div>
        );
      })}
    </div>
  );
}
