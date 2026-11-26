"use client";

import React, { useEffect, useState } from "react";
import { Check, Copy, Download, FileCode2, X } from "lucide-react";
import { useHybridWs } from "@/lib/ws-client";

interface LatexExportModalProps {
  open: boolean;
  onClose: () => void;
  kind: "simulation" | "sssa" | "optimizer" | "contingency";
  payload: Record<string, unknown>;
  filename?: string;
  title?: string;
}

export function LatexExportModal({
  open,
  onClose,
  kind,
  payload,
  filename = "ieee_table.tex",
  title = "IEEE Transactions LaTeX Table Export (booktabs)",
}: LatexExportModalProps) {
  const { request } = useHybridWs();
  const [tex, setTex] = useState("");
  const [loading, setLoading] = useState(false);
  const [err, setErr] = useState<string | null>(null);
  const [copied, setCopied] = useState(false);

  useEffect(() => {
    if (!open) return;
    let alive = true;
    setLoading(true);
    setErr(null);
    setCopied(false);
    request<{ tex: string }>("export_latex_table", { kind, payload })
      .then((res) => {
        if (alive) setTex(res.tex || "");
      })
      .catch((e) => {
        if (alive) setErr(e instanceof Error ? e.message : String(e));
      })
      .finally(() => {
        if (alive) setLoading(false);
      });
    return () => {
      alive = false;
    };
  }, [open, kind, payload, request]);

  if (!open) return null;

  const handleCopy = async () => {
    try {
      await navigator.clipboard.writeText(tex);
      setCopied(true);
      setTimeout(() => setCopied(false), 2000);
    } catch {
      setErr("ไม่สามารถคัดลอกลงคลิปบอร์ดได้ กรุณาเลือกข้อความแล้วคัดลอกด้วยตนเอง");
    }
  };

  const handleDownload = () => {
    const blob = new Blob([tex], { type: "application/x-tex;charset=utf-8" });
    const url = URL.createObjectURL(blob);
    const a = document.createElement("a");
    a.href = url;
    a.download = filename;
    a.click();
    URL.revokeObjectURL(url);
  };

  return (
    <div className="fixed inset-0 z-50 bg-slate-900/45 backdrop-blur-[1px] flex items-center justify-center p-4">
      <div className="bg-white rounded-xl border border-[#DCE6F4] shadow-2xl w-full max-w-3xl overflow-hidden">
        <div className="px-5 py-3.5 border-b border-[#DCE6F4] flex items-center justify-between bg-[#F8FAFC]">
          <div className="flex items-center gap-2">
            <FileCode2 className="w-4 h-4 text-[#1D4ED8]" />
            <h3 className="text-sm font-bold text-[#0F2557]">{title}</h3>
          </div>
          <button
            type="button"
            onClick={onClose}
            className="p-1 rounded-md text-[#64748B] hover:text-[#0F2557] hover:bg-white"
          >
            <X className="w-4 h-4" />
          </button>
        </div>

        <div className="p-5 space-y-3">
          <div className="text-xs text-[#475569]">
            รูปแบบพร้อมใช้งานทันทีใน IEEEtran (`\usepackage&#123;booktabs&#125;`) สามารถคัดลอกวางในไฟล์ `.tex` หรือดาวน์โหลดได้ทันที
          </div>

          {loading ? (
            <div className="h-48 rounded-lg border border-[#E2E8F0] bg-[#F8FAFC] flex items-center justify-center text-xs text-[#64748B]">
              กำลังสร้างโค้ด LaTeX...
            </div>
          ) : err ? (
            <div className="p-3 rounded-lg bg-[#FEF2F2] border border-[#FECACA] text-xs text-[#991B1B]">{err}</div>
          ) : (
            <textarea
              readOnly
              value={tex}
              rows={14}
              className="w-full p-3 rounded-lg border border-[#CBD5E1] bg-[#0F172A] text-[#E2E8F0] font-mono text-[11.5px] leading-relaxed focus:outline-none"
            />
          )}

          <div className="flex items-center justify-end gap-2 pt-1">
            <button
              type="button"
              disabled={!tex}
              onClick={handleCopy}
              className="h-9 px-3.5 rounded-lg border border-[#BFDBFE] bg-[#EFF6FF] hover:bg-[#DBEAFE] text-[#1D4ED8] text-xs font-semibold inline-flex items-center gap-1.5 disabled:opacity-50"
            >
              {copied ? <Check className="w-3.5 h-3.5 text-[#16A34A]" /> : <Copy className="w-3.5 h-3.5" />}
              {copied ? "คัดลอกแล้ว!" : "คัดลอกโค้ด LaTeX"}
            </button>
            <button
              type="button"
              disabled={!tex}
              onClick={handleDownload}
              className="h-9 px-3.5 rounded-lg bg-[#1D4ED8] hover:bg-[#1E40AF] text-white text-xs font-semibold inline-flex items-center gap-1.5 disabled:opacity-50"
            >
              <Download className="w-3.5 h-3.5" />
              ดาวน์โหลด {filename}
            </button>
          </div>
        </div>
      </div>
    </div>
  );
}
