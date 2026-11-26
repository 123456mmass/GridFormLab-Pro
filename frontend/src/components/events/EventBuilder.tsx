"use client";

import React, { useMemo, useState } from "react";
import { Plus, Trash2, Zap } from "lucide-react";
import { eventKindLabel } from "@/lib/display-names";
import type { ScheduledEventItem, TopologyGraph } from "@/lib/types";

interface EventBuilderProps {
  topology: TopologyGraph | null;
  events: ScheduledEventItem[];
  onChange: (events: ScheduledEventItem[]) => void;
  title?: string;
  compact?: boolean;
}

const FAULT_PRESETS = [
  { id: "bolted", label: "Bolted (R=0.001, X=0.005 pu)", r: 0.001, x: 0.005 },
  { id: "lowz", label: "Low-Z Fault (R=0.005, X=0.020 pu)", r: 0.005, x: 0.02 },
  { id: "highz", label: "Impedance Fault (R=0.050, X=0.100 pu)", r: 0.05, x: 0.1 },
  { id: "custom", label: "กำหนด R_f และ X_f เอง", r: 0.01, x: 0.05 },
];

export function EventBuilder({
  topology,
  events,
  onChange,
  title = "Event Timeline Builder (ตั้งค่าเหตุการณ์จำลอง)",
  compact = false,
}: EventBuilderProps) {
  const [kind, setKind] = useState<ScheduledEventItem["kind"]>("sg_trip");
  const [timeStr, setTimeStr] = useState("20.0");
  const [sgIdx, setSgIdx] = useState(0);
  const [ibrIdx, setIbrIdx] = useState(0);
  const [branchIdx1Based, setBranchIdx1Based] = useState(1);
  const [busExt, setBusExt] = useState<number>(0);
  const [loadMode, setLoadMode] = useState<"single" | "all_pq">("all_pq");
  const [loadScaleStr, setLoadScaleStr] = useState("1.08");
  const [faultPreset, setFaultPreset] = useState("lowz");
  const [faultRStr, setFaultRStr] = useState("0.005");
  const [faultXStr, setFaultXStr] = useState("0.020");
  const [autoClear, setAutoClear] = useState(true);
  const [clearDurStr, setClearDurStr] = useState("0.10");

  const sgs = topology?.sgs ?? [];
  const ibrs = topology?.ibrs ?? [];
  const buses = topology?.buses ?? [];
  const branches = topology?.branches ?? [];

  const pqLoadBuses = useMemo(
    () => buses.filter((b) => Math.abs(b.p_load_pu) > 1e-6 || Math.abs(b.q_load_pu) > 1e-6),
    [buses]
  );

  const selectedBusDefault = useMemo(() => {
    if (busExt > 0 && buses.some((b) => b.id === busExt)) return busExt;
    return pqLoadBuses[0]?.id ?? buses[0]?.id ?? 1;
  }, [buses, busExt, pqLoadBuses]);

  const selectedLoadBusObj = useMemo(
    () => buses.find((b) => b.id === selectedBusDefault) ?? null,
    [buses, selectedBusDefault]
  );
  const isSelectedZeroLoad = Boolean(
    kind === "load_scale" &&
      loadMode === "single" &&
      selectedLoadBusObj &&
      Math.abs(selectedLoadBusObj.p_load_pu) <= 1e-6 &&
      Math.abs(selectedLoadBusObj.q_load_pu) <= 1e-6
  );

  type DisplayEventRow =
    | { grouped: false; ev: ScheduledEventItem; origIdx: number }
    | { grouped: true; t_s: number; load_scale: number; busExts: number[]; origIndices: number[] };

  const displayRows = useMemo<DisplayEventRow[]>(() => {
    const indexed = events.map((ev, origIdx) => ({ ev, origIdx })).sort((a, b) => a.ev.t_s - b.ev.t_s);
    const out: DisplayEventRow[] = [];
    let i = 0;
    while (i < indexed.length) {
      const cur = indexed[i];
      if (cur.ev.kind === "load_scale") {
        const grp = [cur];
        let j = i + 1;
        while (
          j < indexed.length &&
          indexed[j].ev.kind === "load_scale" &&
          Math.abs(indexed[j].ev.t_s - cur.ev.t_s) < 1e-9 &&
          Math.abs((indexed[j].ev.load_scale ?? 1) - (cur.ev.load_scale ?? 1)) < 1e-9
        ) {
          grp.push(indexed[j]);
          j++;
        }
        if (grp.length >= 2) {
          out.push({
            grouped: true,
            t_s: cur.ev.t_s,
            load_scale: cur.ev.load_scale ?? 1,
            busExts: grp.map((x) => Number(x.ev.bus_ext ?? 0)),
            origIndices: grp.map((x) => x.origIdx),
          });
          i = j;
          continue;
        }
      }
      out.push({ grouped: false, ev: cur.ev, origIdx: cur.origIdx });
      i++;
    }
    return out;
  }, [events]);

  const handleFaultPresetChange = (id: string) => {
    setFaultPreset(id);
    const p = FAULT_PRESETS.find((x) => x.id === id);
    if (p && id !== "custom") {
      setFaultRStr(String(p.r));
      setFaultXStr(String(p.x));
    }
  };

  const handleAddEvent = () => {
    const t = Math.max(0, Number(timeStr) || 0);
    const additions: ScheduledEventItem[] = [];

    if (kind === "sg_trip" || kind === "sg_close") {
      const target = sgs[sgIdx] ?? sgs[0];
      additions.push({
        t_s: t,
        kind,
        device_index: target ? target.index : sgIdx,
        device_id: target?.id,
      });
    } else if (kind === "ibr_trip") {
      const target = ibrs[ibrIdx] ?? ibrs[0];
      additions.push({
        t_s: t,
        kind,
        device_index: target ? target.index : ibrIdx,
        device_id: target?.id,
      });
    } else if (kind === "load_scale") {
      const mult = Math.max(0.05, Number(loadScaleStr) || 1.2);
      if (loadMode === "all_pq") {
        const targets = pqLoadBuses.length > 0 ? pqLoadBuses : buses.filter((b) => b.type === "PQ");
        for (const b of targets) {
          additions.push({ t_s: t, kind: "load_scale", bus_ext: b.id, load_scale: mult });
        }
      } else {
        additions.push({ t_s: t, kind: "load_scale", bus_ext: selectedBusDefault, load_scale: mult });
      }
    } else if (kind === "bus_load_restore") {
      additions.push({ t_s: t, kind: "bus_load_restore" });
    } else if (kind === "branch_open" || kind === "branch_close") {
      const br = branches[(branchIdx1Based - 1)] ?? branches[0];
      additions.push({
        t_s: t,
        kind,
        branch_index: br ? br.index + 1 : branchIdx1Based,
        from_ext: br?.from,
        to_ext: br?.to,
      });
    } else if (kind === "bus_fault") {
      const r = Number(faultRStr) || 0.005;
      const x = Number(faultXStr) || 0.02;
      additions.push({
        t_s: t,
        kind: "bus_fault",
        bus_ext: selectedBusDefault,
        r_pu: r,
        x_pu: x,
      });
      if (autoClear) {
        const dur = Math.max(0.01, Number(clearDurStr) || 0.1);
        additions.push({
          t_s: Number((t + dur).toFixed(4)),
          kind: "fault_clear",
        });
      }
    } else if (kind === "fault_clear") {
      additions.push({ t_s: t, kind: "fault_clear" });
    }

    if (additions.length > 0) {
      onChange([...events, ...additions]);
    }
  };

  const describeEvent = (ev: ScheduledEventItem): string => {
    switch (ev.kind) {
      case "sg_trip":
      case "sg_close": {
        const sg = sgs.find((s) => s.index === ev.device_index || (ev.device_id && s.id === ev.device_id));
        return sg ? `${sg.id} (Bus ${sg.bus})` : ev.device_id ?? `SG #${(ev.device_index ?? 0) + 1}`;
      }
      case "ibr_trip": {
        const r = ibrs.find((x) => x.index === ev.device_index || (ev.device_id && x.id === ev.device_id));
        return r ? `${r.id} (Bus ${r.bus})` : ev.device_id ?? `IBR #${(ev.device_index ?? 0) + 1}`;
      }
      case "load_scale":
        return `Bus ${ev.bus_ext} × ${(ev.load_scale ?? 1).toFixed(2)}`;
      case "bus_load_restore":
        return "All load buses → 1.00×";
      case "branch_open":
      case "branch_close": {
        const br = branches[(ev.branch_index ?? 1) - 1];
        return br
          ? `Line #${br.index + 1}: Bus ${br.from} ↔ ${br.to}`
          : `Line #${ev.branch_index ?? "?"}`;
      }
      case "bus_fault":
        return `Bus ${ev.bus_ext} (Z_f = ${(ev.r_pu ?? 0).toFixed(4)} + j${(ev.x_pu ?? 0).toFixed(4)} pu)`;
      case "fault_clear":
        return "Remove active fault";
      default:
        return JSON.stringify(ev);
    }
  };

  return (
    <div className="rounded-xl border border-[#DCE6F4] bg-[#F8FAFF] p-3.5 space-y-3">
      <div className="flex flex-wrap items-center justify-between gap-2">
        <div className="flex items-center gap-2">
          <Zap className="w-4 h-4 text-[#1D4ED8]" />
          <span className="text-xs font-bold text-[#0F2557]">{title}</span>
        </div>
        <div className="flex flex-wrap items-center gap-1.5">
          {sgs.length > 0 && (
            <button
              type="button"
              onClick={() =>
                onChange([{ t_s: 1.0, kind: "sg_trip", device_index: sgs[0].index, device_id: sgs[0].id }])
              }
              className="h-6 px-2 rounded border border-[#CBD5E1] bg-white hover:bg-[#EFF6FF] text-[11px] font-medium text-[#334155]"
            >
              รีเซ็ต: Trip {sgs[0].id} @ 1.0s
            </button>
          )}
          {events.length > 0 && (
            <button
              type="button"
              onClick={() => onChange([])}
              className="h-6 px-2 rounded border border-[#FECACA] bg-[#FEF2F2] hover:bg-[#FEE2E2] text-[11px] font-medium text-[#B91C1C]"
            >
              ล้างทั้งหมด ({events.length})
            </button>
          )}
        </div>
      </div>

      {/* Event Creator Row */}
      <div className={`grid grid-cols-1 ${compact ? "md:grid-cols-6" : "sm:grid-cols-2 lg:grid-cols-6"} gap-2.5 items-end bg-white p-3 rounded-lg border border-[#E2E8F0]`}>
        <div>
          <label className="block text-[11px] font-semibold text-[#64748B] mb-1">เวลาเกิดเหตุ (s)</label>
          <input
            type="text"
            value={timeStr}
            onChange={(e) => setTimeStr(e.target.value)}
            className="w-full h-8 px-2.5 rounded-md border border-[#CBD5E1] font-mono text-xs text-[#0F2557]"
          />
        </div>

        <div className="sm:col-span-2">
          <label className="block text-[11px] font-semibold text-[#64748B] mb-1">ชนิดเหตุการณ์ (Event Kind)</label>
          <select
            value={kind}
            onChange={(e) => setKind(e.target.value as ScheduledEventItem["kind"])}
            className="w-full h-8 px-2 rounded-md border border-[#CBD5E1] bg-white text-xs font-medium text-[#0F2557]"
          >
            <option value="sg_trip">Trip Synchronous Generator (ปลด SG)</option>
            <option value="sg_close">Reclose Synchronous Generator (สับกลับ SG)</option>
            <option value="ibr_trip">Trip Dual-Mode Inverter (ปลด IBR)</option>
            <option value="load_scale">Load Step Change (ปรับโหลด)</option>
            <option value="bus_load_restore">Restore All Loads (คืนโหลด 1.0×)</option>
            <option value="branch_open">Trip Transmission Line (ปลดสายส่ง)</option>
            <option value="branch_close">Reclose Transmission Line (สับสายส่งกลับ)</option>
            <option value="bus_fault">3-Phase Short-Circuit Fault (ลัดวงจรบัส)</option>
            <option value="fault_clear">Clear Short-Circuit Fault (เคลียร์ฟอลต์)</option>
          </select>
        </div>

        {/* Dynamic Parameter Inputs per Event Kind */}
        {(kind === "sg_trip" || kind === "sg_close") && (
          <div className="sm:col-span-2">
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">เลือก Synchronous Generator</label>
            <select
              value={sgIdx}
              onChange={(e) => setSgIdx(Number(e.target.value))}
              className="w-full h-8 px-2 rounded-md border border-[#CBD5E1] bg-white text-xs font-mono"
            >
              {sgs.map((s) => (
                <option key={s.id} value={s.index}>
                  {s.id} — Bus {s.bus} ({s.mbase_mva.toFixed(0)} MVA)
                </option>
              ))}
              {sgs.length === 0 && <option value={0}>SG #1 (index 0)</option>}
            </select>
          </div>
        )}

        {kind === "ibr_trip" && (
          <div className="sm:col-span-2">
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">เลือก IBR Unit</label>
            <select
              value={ibrIdx}
              onChange={(e) => setIbrIdx(Number(e.target.value))}
              className="w-full h-8 px-2 rounded-md border border-[#CBD5E1] bg-white text-xs font-mono"
            >
              {ibrs.map((r) => (
                <option key={r.id} value={r.index}>
                  {r.id} — Bus {r.bus} ({r.rating_mva.toFixed(0)} MVA)
                </option>
              ))}
              {ibrs.length === 0 && <option value={0}>IBR #1 (index 0)</option>}
            </select>
          </div>
        )}

        {(kind === "branch_open" || kind === "branch_close") && (
          <div className="sm:col-span-2">
            <label className="block text-[11px] font-semibold text-[#64748B] mb-1">เลือกสายส่ง / หม้อแปลง</label>
            <select
              value={branchIdx1Based}
              onChange={(e) => setBranchIdx1Based(Number(e.target.value))}
              className="w-full h-8 px-2 rounded-md border border-[#CBD5E1] bg-white text-xs font-mono"
            >
              {branches.map((br) => (
                <option key={br.index} value={br.index + 1}>
                  Line #{br.index + 1}: Bus {br.from} → {br.to} (X={br.x_pu.toFixed(4)})
                </option>
              ))}
            </select>
          </div>
        )}

        {kind === "load_scale" && (
          <>
            <div>
              <label className="block text-[11px] font-semibold text-[#64748B] mb-1">เป้าหมายโหลด</label>
              <select
                value={loadMode === "all_pq" ? "all" : String(selectedBusDefault)}
                onChange={(e) => {
                  if (e.target.value === "all") setLoadMode("all_pq");
                  else {
                    setLoadMode("single");
                    setBusExt(Number(e.target.value));
                  }
                }}
                className="w-full h-8 px-2 rounded-md border border-[#CBD5E1] bg-white text-xs font-mono"
              >
                <option value="all">ทุก PQ Load Bus ({pqLoadBuses.length} บัส · แนะนำ)</option>
                {buses.map((b) => {
                  const hasLoad = Math.abs(b.p_load_pu) > 1e-6 || Math.abs(b.q_load_pu) > 1e-6;
                  return (
                    <option key={b.id} value={b.id}>
                      Bus {b.id} ({hasLoad ? `P=${b.p_load_pu.toFixed(2)}, Q=${b.q_load_pu.toFixed(2)} pu` : "0.00 pu — ไม่มีโหลด"})
                    </option>
                  );
                })}
              </select>
            </div>
            <div>
              <label className="block text-[11px] font-semibold text-[#64748B] mb-1">ตัวคูณโหลด (×)</label>
              <input
                type="text"
                value={loadScaleStr}
                onChange={(e) => setLoadScaleStr(e.target.value)}
                placeholder="1.20"
                className="w-full h-8 px-2 rounded-md border border-[#CBD5E1] font-mono text-xs"
              />
            </div>
          </>
        )}

        {kind === "bus_fault" && (
          <>
            <div>
              <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Fault Bus</label>
              <select
                value={selectedBusDefault}
                onChange={(e) => setBusExt(Number(e.target.value))}
                className="w-full h-8 px-2 rounded-md border border-[#CBD5E1] bg-white text-xs font-mono"
              >
                {buses.map((b) => (
                  <option key={b.id} value={b.id}>
                    Bus {b.id} ({b.type})
                  </option>
                ))}
              </select>
            </div>
            <div>
              <label className="block text-[11px] font-semibold text-[#64748B] mb-1">รูปแบบ Fault Impedance</label>
              <select
                value={faultPreset}
                onChange={(e) => handleFaultPresetChange(e.target.value)}
                className="w-full h-8 px-2 rounded-md border border-[#CBD5E1] bg-white text-xs"
              >
                {FAULT_PRESETS.map((p) => (
                  <option key={p.id} value={p.id}>
                    {p.label}
                  </option>
                ))}
              </select>
            </div>
          </>
        )}

        {(kind === "bus_load_restore" || kind === "fault_clear") && <div className="sm:col-span-2" />}

        <div>
          <button
            type="button"
            onClick={handleAddEvent}
            className="w-full h-8 px-3 rounded-md bg-[#1D4ED8] hover:bg-[#1E40AF] text-white text-xs font-bold flex items-center justify-center gap-1"
          >
            <Plus className="w-3.5 h-3.5" />
            เพิ่มเหตุการณ์
          </button>
        </div>

        {isSelectedZeroLoad && (
          <div className="sm:col-span-6 text-[11px] font-medium text-[#B45309] bg-[#FFFBEB] border border-[#FDE68A] rounded-md px-2.5 py-1.5">
            คำเตือน: Bus {selectedBusDefault} มีโหลดตั้งต้น 0.00 pu การคูณโหลดเฉพาะบัสนี้จะไม่เกิดการเปลี่ยนแปลงโหลดจริง แนะนำให้เลือก &ldquo;ทุก PQ Load Bus ({pqLoadBuses.length} บัส)&rdquo; หรือเลือกบัสที่มีโหลด
          </div>
        )}
        {kind === "bus_load_restore" && (
          <div className="sm:col-span-6 text-[11px] text-[#1E40AF] bg-[#EFF6FF] border border-[#BFDBFE] rounded-md px-2.5 py-1.5">
            หมายเหตุ: ในโหมด Adaptive GFL/GFM Restoration ระบบจะคืนโหลด 1.00× อัตโนมัติหลังสับ SG กลับ 10 s (เช่น 120.5 s → 130.5 s) จึงไม่ต้องเพิ่มเหตุการณ์นี้ซ้ำ
          </div>
        )}

        {/* Extra row for Bus Fault Custom Impedance + Auto Clear */}
        {kind === "bus_fault" && (
          <div className="sm:col-span-6 pt-2 border-t border-[#F1F5F9] flex flex-wrap items-center gap-4 text-xs">
            <label className="flex items-center gap-1.5 font-mono">
              <span>R<sub>f</sub> (pu):</span>
              <input
                type="text"
                value={faultRStr}
                onChange={(e) => {
                  setFaultPreset("custom");
                  setFaultRStr(e.target.value);
                }}
                className="w-20 h-7 px-2 rounded border border-[#CBD5E1] text-xs"
              />
            </label>
            <label className="flex items-center gap-1.5 font-mono">
              <span>X<sub>f</sub> (pu):</span>
              <input
                type="text"
                value={faultXStr}
                onChange={(e) => {
                  setFaultPreset("custom");
                  setFaultXStr(e.target.value);
                }}
                className="w-20 h-7 px-2 rounded border border-[#CBD5E1] text-xs"
              />
            </label>
            <label className="inline-flex items-center gap-1.5 cursor-pointer">
              <input
                type="checkbox"
                checked={autoClear}
                onChange={(e) => setAutoClear(e.target.checked)}
                className="rounded border-[#CBD5E1]"
              />
              <span>Auto-Clear หลังระยะเวลา (s):</span>
            </label>
            {autoClear && (
              <input
                type="text"
                value={clearDurStr}
                onChange={(e) => setClearDurStr(e.target.value)}
                className="w-20 h-7 px-2 rounded border border-[#CBD5E1] font-mono text-xs"
              />
            )}
          </div>
        )}
      </div>

      {/* Scheduled Events List */}
      {displayRows.length === 0 ? (
        <div className="text-xs text-[#64748B] px-2 py-1">ยังไม่มีเหตุการณ์ในรายการ — เพิ่มเหตุการณ์ด้านบนเพื่อให้ตัวจำลองทำงานตามลำดับเวลา</div>
      ) : (
        <div className="max-h-48 overflow-auto divide-y divide-[#E2E8F0] rounded-lg border border-[#E2E8F0] bg-white">
          {displayRows.map((row) => {
            if (row.grouped) {
              const removeSet = new Set(row.origIndices);
              const previewBuses =
                row.busExts.length <= 6
                  ? row.busExts.join(", ")
                  : `${row.busExts.slice(0, 4).join(", ")}, ..., ${row.busExts[row.busExts.length - 1]}`;
              return (
                <div
                  key={`grp-${row.t_s}-${row.load_scale}-${row.origIndices[0]}`}
                  className="px-3 py-1.5 flex items-center justify-between gap-2 text-xs hover:bg-[#F8FAFC]"
                >
                  <div className="flex items-center gap-2.5 min-w-0">
                    <span className="font-mono font-bold text-[#0F2557] w-16 shrink-0">t = {row.t_s.toFixed(2)}s</span>
                    <span className="px-2 py-0.5 rounded text-[11px] font-semibold shrink-0 bg-[#EFF6FF] text-[#1D4ED8]">
                      {eventKindLabel("load_scale")}
                    </span>
                    <span className="font-mono text-[#334155] truncate">
                      All {row.busExts.length} Load Buses × {row.load_scale.toFixed(2)} (Bus {previewBuses})
                    </span>
                  </div>
                  <button
                    type="button"
                    onClick={() => onChange(events.filter((_, i) => !removeSet.has(i)))}
                    title={`ลบชุดปรับโหลดทั้งหมด ${row.busExts.length} บัส`}
                    className="p-1 text-[#94A3B8] hover:text-[#DC2626] shrink-0"
                  >
                    <Trash2 className="w-3.5 h-3.5" />
                  </button>
                </div>
              );
            }
            const { ev, origIdx } = row;
            const isFault = ev.kind === "bus_fault" || ev.kind === "sg_trip" || ev.kind === "branch_open" || ev.kind === "ibr_trip";
            return (
              <div key={`${origIdx}-${ev.t_s}-${ev.kind}`} className="px-3 py-1.5 flex items-center justify-between gap-2 text-xs hover:bg-[#F8FAFC]">
                <div className="flex items-center gap-2.5 min-w-0">
                  <span className="font-mono font-bold text-[#0F2557] w-16 shrink-0">t = {ev.t_s.toFixed(2)}s</span>
                  <span
                    className={`px-2 py-0.5 rounded text-[11px] font-semibold shrink-0 ${
                      isFault ? "bg-[#FEF2F2] text-[#B91C1C]" : "bg-[#EFF6FF] text-[#1D4ED8]"
                    }`}
                  >
                    {eventKindLabel(ev.kind)}
                  </span>
                  <span className="font-mono text-[#334155] truncate">{describeEvent(ev)}</span>
                </div>
                <button
                  type="button"
                  onClick={() => onChange(events.filter((_, i) => i !== origIdx))}
                  title="ลบเหตุการณ์นี้"
                  className="p-1 text-[#94A3B8] hover:text-[#DC2626] shrink-0"
                >
                  <Trash2 className="w-3.5 h-3.5" />
                </button>
              </div>
            );
          })}
        </div>
      )}
    </div>
  );
}
