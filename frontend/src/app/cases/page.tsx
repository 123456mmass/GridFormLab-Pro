"use client";

import React, { useEffect, useMemo, useState } from "react";
import Link from "next/link";
import {
  CheckCircle2,
  FileUp,
  Lock,
  Play,
  Plus,
  Save,
  ShieldCheck,
  Sparkles,
  Trash2,
  Upload,
} from "lucide-react";
import { EventBuilder } from "@/components/events/EventBuilder";
import {
  caseDisplayName,
  controlMethodLabel,
  pfMethodLabel,
  tsIntegratorLabel,
} from "@/lib/display-names";
import { HtmlMathText } from "@/lib/paper-math";
import type { CustomCaseSpec, ScheduledEventItem, TopologyGraph } from "@/lib/types";
import { useHybridWs } from "@/lib/ws-client";

const LOCKED_BASELINES = new Set([
  "ieee9_hybrid",
  "ieee14_1sg4ibr",
  "ne39_5sg5ibr",
  "ne39_1sg9ibr",
]);

function topologyToCaseSpec(topo: TopologyGraph): CustomCaseSpec {
  return {
    case_id: LOCKED_BASELINES.has(topo.case_id) ? `${topo.case_id}_custom` : topo.case_id,
    name: LOCKED_BASELINES.has(topo.case_id) ? `${caseDisplayName(topo.case_id, topo.name)} (Custom)` : topo.name,
    source_case_id: topo.case_id,
    base_mva: topo.base_mva,
    f_base_hz: topo.f_base_hz,
    v_base_kv: topo.v_base_kv,
    buses: topo.buses.map((b) => ({
      id: b.id,
      type: b.type,
      v_spec_pu: b.v_spec_pu,
      angle_deg: b.angle_deg,
      p_gen_pu: b.p_gen_pu,
      q_gen_pu: b.q_gen_pu,
      p_load_pu: b.p_load_pu,
      q_load_pu: b.q_load_pu,
      g_shunt_pu: b.g_shunt_pu,
      b_shunt_pu: b.b_shunt_pu,
    })),
    branches: topo.branches.map((br) => ({
      index: br.index,
      from: br.from,
      to: br.to,
      r_pu: br.r_pu,
      x_pu: br.x_pu,
      b_total_pu: br.b_total_pu,
      tap_ratio: br.tap_ratio,
      shift_deg: br.shift_deg,
      status: br.status,
      is_transformer: br.is_transformer,
    })),
    sgs: topo.sgs.map((sg) => ({
      id: sg.id,
      kind: sg.kind,
      bus: sg.bus,
      online: sg.online,
      mbase_mva: sg.mbase_mva,
      h_s: sg.h_s,
      pmax_pu: sg.pmax_pu,
      has_excitation: sg.has_excitation,
    })),
    ibrs: topo.ibrs.map((ibr) => ({
      id: ibr.id,
      kind: ibr.kind,
      bus: ibr.bus,
      initial_mode: ibr.initial_mode,
      online: ibr.online,
      rating_mva: ibr.rating_mva,
    })),
  };
}

export default function CasesExplorerPage() {
  const { connected, catalog, activeCaseId, setActiveCaseId, request, refreshCatalog, pushToast } = useHybridWs();
  const [tab, setTab] = useState<"editor" | "import" | "studies">("editor");

  // ================= TAB 1: INLINE CASE EDITOR =================
  const [topology, setTopology] = useState<TopologyGraph | null>(null);
  const [editSpec, setEditSpec] = useState<CustomCaseSpec | null>(null);
  const [allowOverwriteCustom, setAllowOverwriteCustom] = useState(false);
  const [savingCase, setSavingCase] = useState(false);
  const [lastSavedCaseId, setLastSavedCaseId] = useState<string | null>(null);
  const [caseSaveStatus, setCaseSaveStatus] = useState<{
    ok: boolean;
    message: string;
  } | null>(null);

  useEffect(() => {
    if (!connected) return;
    request<{ topology: TopologyGraph }>("get_topology", { case_id: activeCaseId })
      .then((res) => {
        setTopology(res.topology);
        setEditSpec(topologyToCaseSpec(res.topology));
        setAllowOverwriteCustom(!LOCKED_BASELINES.has(res.topology.case_id));
      })
      .catch(() => {});
  }, [connected, activeCaseId, request]);

  const handleSaveCustomCase = async (specToSave: CustomCaseSpec | null, allowUpdate: boolean) => {
    if (!connected || !specToSave) return;
    setSavingCase(true);
    setCaseSaveStatus(null);
    try {
      const res = await request<{
        case_id: string;
        pf_converged: boolean;
        pf_iterations: number;
        pf_mismatch: number;
        sim_ready?: boolean;
        sim_error?: string | null;
      }>("save_custom_case", {
        case_spec: specToSave,
        allow_update_custom: allowUpdate && !LOCKED_BASELINES.has(specToSave.case_id),
      });
      await refreshCatalog();
      setActiveCaseId(res.case_id);
      setLastSavedCaseId(res.case_id);
      const simNote = res.sim_ready
        ? " · พร้อมจำลอง Time-Domain ✓"
        : res.sim_error
          ? ` · เตือนจำลอง: ${res.sim_error}`
          : "";
      setCaseSaveStatus({
        ok: res.pf_converged && res.sim_ready !== false,
        message: `บันทึกเคส '${res.case_id}' สำเร็จ · PF ${
          res.pf_converged ? "Converged" : "Did Not Converge"
        } (${res.pf_iterations} iters, ‖ΔS‖_∞ = ${res.pf_mismatch.toExponential(2)})${simNote}`,
      });
      pushToast({
        kind: res.pf_converged && res.sim_ready !== false ? "success" : "warning",
        title: `บันทึกเคส ${res.case_id} สำเร็จ`,
        message: `PF ${res.pf_converged ? `Converged (${res.pf_iterations} iters)` : "ไม่ลู่เข้า"}${simNote}`,
        href: "/simulation",
        actionLabel: "ไปจำลองเคสนี้ทันที",
      });
    } catch (e) {
      setCaseSaveStatus({
        ok: false,
        message: e instanceof Error ? e.message : String(e),
      });
    } finally {
      setSavingCase(false);
    }
  };

  // ================= TAB 2: MATPOWER / CSV / BLANK CREATOR =================
  const [importFormat, setImportFormat] = useState<"matpower" | "csv">("matpower");
  const [importCaseId, setImportCaseId] = useState("case3_hybrid_demo");
  const [matpowerText, setMatpowerText] = useState("");
  const [busesCsv, setBusesCsv] = useState("");
  const [branchesCsv, setBranchesCsv] = useState("");
  const [devicesCsv, setDevicesCsv] = useState("");
  const [importPreview, setImportPreview] = useState<CustomCaseSpec | null>(null);
  const [importStatus, setImportStatus] = useState<{ ok: boolean; message: string } | null>(null);
  const [parsingImport, setParsingImport] = useState(false);

  const loadSampleTemplates = async (fmt: "matpower" | "csv" | "blank") => {
    if (!connected) return;
    setImportStatus(null);
    if (fmt === "blank") {
      setImportFormat("csv");
      setImportCaseId("my_new_grid");
      setBusesCsv(
        [
          "id,type,v_spec_pu,angle_spec_deg,p_gen_pu,q_gen_pu,p_load_pu,q_load_pu,g_shunt_pu,b_shunt_pu",
          "1,Slack,1.04,0.0,0.0,0.0,0.0,0.0,0.0,0.0",
          "2,PV,1.02,0.0,0.80,0.0,0.20,0.05,0.0,0.0",
          "3,PQ,1.00,0.0,0.0,0.0,1.00,0.35,0.0,0.0",
        ].join("\n")
      );
      setBranchesCsv(
        [
          "from,to,r_pu,x_pu,b_total_pu,tap_ratio,shift_deg,status",
          "1,2,0.01,0.06,0.06,1.0,0.0,1",
          "2,3,0.015,0.08,0.08,1.0,0.0,1",
          "1,3,0.012,0.07,0.07,1.0,0.0,1",
        ].join("\n")
      );
      setDevicesCsv(
        [
          "id,kind,bus,online,mbase_mva,h_s,initial_mode,rating_mva",
          "SG1,sg_kundur6,1,1,200,5.0,,",
          "IBR2,ibr_dual,2,1,,,GFL,150",
        ].join("\n")
      );
      return;
    }
    try {
      const tmpls = await request<{
        matpower_sample: string;
        buses_csv: string;
        branches_csv: string;
        devices_csv: string;
      }>("get_import_templates", {});
      if (fmt === "matpower") {
        setImportFormat("matpower");
        setMatpowerText(tmpls.matpower_sample);
        setImportCaseId("case3_hybrid_demo");
      } else {
        setImportFormat("csv");
        setBusesCsv(tmpls.buses_csv);
        setBranchesCsv(tmpls.branches_csv);
        setDevicesCsv(tmpls.devices_csv);
        setImportCaseId("csv3_hybrid_demo");
      }
    } catch (e) {
      setImportStatus({ ok: false, message: e instanceof Error ? e.message : String(e) });
    }
  };

  useEffect(() => {
    if (connected && tab === "import" && !matpowerText && !busesCsv) {
      loadSampleTemplates("matpower");
    }
  }, [connected, tab]); // eslint-disable-line react-hooks/exhaustive-deps

  const handleUploadFile = async (e: React.ChangeEvent<HTMLInputElement>, target: "matpower" | "buses" | "branches" | "devices") => {
    const f = e.target.files?.[0];
    if (!f) return;
    const text = await f.text();
    if (target === "matpower") {
      setImportFormat("matpower");
      setMatpowerText(text);
      const stem = f.name.replace(/\.[^.]+$/, "").replace(/[^A-Za-z0-9_-]/g, "_");
      if (stem) setImportCaseId(stem);
    } else if (target === "buses") {
      setImportFormat("csv");
      setBusesCsv(text);
    } else if (target === "branches") {
      setImportFormat("csv");
      setBranchesCsv(text);
    } else {
      setImportFormat("csv");
      setDevicesCsv(text);
    }
  };

  const handleParseImport = async () => {
    if (!connected) return;
    setParsingImport(true);
    setImportStatus(null);
    try {
      const res = await request<{ preview: CustomCaseSpec }>(
        "parse_case_import",
        importFormat === "matpower"
          ? { format: "matpower", text: matpowerText, case_id: importCaseId }
          : {
              format: "csv",
              buses_csv: busesCsv,
              branches_csv: branchesCsv,
              devices_csv: devicesCsv,
              case_id: importCaseId,
            }
      );
      setImportPreview(res.preview);
      setImportCaseId(res.preview.case_id);
      setImportStatus({
        ok: true,
        message: `อ่านโครงข่ายสำเร็จ: ${res.preview.buses.length} Buses · ${res.preview.branches.length} Branches · ${res.preview.sgs.length} SG + ${res.preview.ibrs.length} IBR`,
      });
    } catch (e) {
      setImportStatus({ ok: false, message: e instanceof Error ? e.message : String(e) });
    } finally {
      setParsingImport(false);
    }
  };

  const handleSaveImportedCase = async () => {
    if (!importPreview) return;
    const finalSpec: CustomCaseSpec = { ...importPreview, case_id: importCaseId.trim() || importPreview.case_id };
    setSavingCase(true);
    setImportStatus(null);
    try {
      const res = await request<{
        case_id: string;
        pf_converged: boolean;
        pf_iterations: number;
        pf_mismatch: number;
        sim_ready?: boolean;
        sim_error?: string | null;
      }>("save_custom_case", { case_spec: finalSpec, allow_update_custom: true });
      await refreshCatalog();
      setActiveCaseId(res.case_id);
      setLastSavedCaseId(res.case_id);
      const simNote = res.sim_ready
        ? " · พร้อมจำลอง Time-Domain ✓"
        : res.sim_error
          ? ` · เตือนจำลอง: ${res.sim_error}`
          : "";
      setImportStatus({
        ok: res.pf_converged && res.sim_ready !== false,
        message: `นำเข้าและบันทึก '${res.case_id}' สำเร็จ · PF ${
          res.pf_converged ? "Converged" : "Did Not Converge"
        } (${res.pf_iterations} iters)${simNote}`,
      });
      pushToast({
        kind: res.pf_converged && res.sim_ready !== false ? "success" : "warning",
        title: `สร้างเคสใหม่ ${res.case_id} สำเร็จ`,
        message: `PF ${res.pf_converged ? `Converged (${res.pf_iterations} iters)` : "ไม่ลู่เข้า"}${simNote}`,
        href: "/simulation",
        actionLabel: "ไปจำลองเคสนี้ทันที",
      });
    } catch (e) {
      setImportStatus({ ok: false, message: e instanceof Error ? e.message : String(e) });
    } finally {
      setSavingCase(false);
    }
  };

  // ================= TAB 3: VISUAL STUDY BUILDER =================
  const studies = catalog?.studies ?? [];
  const [selectedStudyIdx, setSelectedStudyIdx] = useState(0);
  const activeStudy = studies[selectedStudyIdx] ?? null;

  const [newFilename, setNewFilename] = useState("custom_study_v1");
  const [studyCaseId, setStudyCaseId] = useState("ieee9_hybrid");
  const [studyPfMethod, setStudyPfMethod] = useState("newton_raphson");
  const [studyIntegrator, setStudyIntegrator] = useState("trapezoidal");
  const [studyMethod, setStudyMethod] = useState("adaptive_restoration");
  const [studyDt, setStudyDt] = useState("0.001");
  const [studyTEnd, setStudyTEnd] = useState("10.0");
  const [studyEvents, setStudyEvents] = useState<ScheduledEventItem[]>([]);
  const [studyTopology, setStudyTopology] = useState<TopologyGraph | null>(null);
  const [studySaveMsg, setStudySaveMsg] = useState<string | null>(null);

  useEffect(() => {
    if (!activeStudy) return;
    setNewFilename(`${activeStudy.study_id}_copy`);
    setStudyCaseId(activeStudy.case_id);
    setStudyPfMethod(activeStudy.pf_method || "newton_raphson");
    setStudyIntegrator(activeStudy.integrator || "trapezoidal");
    setStudyMethod(activeStudy.method_name || "adaptive_restoration");
    setStudyDt(String(activeStudy.dt_s || 0.001));
    setStudyTEnd(String(activeStudy.t_end_s || 10.0));
    const evs = activeStudy.config?.events;
    setStudyEvents(Array.isArray(evs) ? (evs as ScheduledEventItem[]) : []);
  }, [activeStudy]);

  useEffect(() => {
    if (!connected || tab !== "studies" || !studyCaseId) return;
    request<{ topology: TopologyGraph }>("get_topology", { case_id: studyCaseId })
      .then((res) => setStudyTopology(res.topology))
      .catch(() => setStudyTopology(null));
  }, [connected, tab, studyCaseId, request]);

  const builtStudyConfig = useMemo(() => {
    const base = activeStudy ? JSON.parse(JSON.stringify(activeStudy.config)) : {};
    base.study_id = newFilename.trim() || "custom_study_v1";
    base.case_dir = `cases/${studyCaseId}`;
    base.pf = { ...(base.pf || {}), method: studyPfMethod, tol: 1e-12 };
    base.solver = {
      ...(base.solver || {}),
      integrator: studyIntegrator,
      dt_s: Number(studyDt) || 0.001,
      t_end_s: Number(studyTEnd) || 10.0,
    };
    base.method = { ...(base.method || {}), name: studyMethod };
    base.events = studyEvents;
    return base;
  }, [activeStudy, newFilename, studyCaseId, studyPfMethod, studyIntegrator, studyDt, studyTEnd, studyMethod, studyEvents]);

  const handleSaveStudyCopy = async () => {
    setStudySaveMsg(null);
    try {
      const res = await request<{ filename: string }>("save_study_copy", {
        filename_stem: newFilename.trim(),
        study_config: builtStudyConfig,
      });
      await refreshCatalog();
      setStudySaveMsg(`บันทึกไฟล์ใหม่ studies/${res.filename} สำเร็จ (แบบ non-destructive)`);
    } catch (e) {
      setStudySaveMsg(e instanceof Error ? e.message : String(e));
    }
  };

  return (
    <div className="space-y-5">
      {/* Top 3-Tab Switcher */}
      <div className="card-surface p-2 flex flex-wrap items-center gap-2">
        <button
          type="button"
          onClick={() => setTab("editor")}
          className={`h-9 px-4 rounded-lg text-xs font-bold ${
            tab === "editor" ? "bg-[#1D4ED8] text-white" : "text-[#475569] hover:bg-[#EFF6FF]"
          }`}
        >
          Case Editor — แก้ไขบัส สายส่ง SG/IBR ({catalog?.cases.length ?? 0})
        </button>
        <button
          type="button"
          onClick={() => setTab("import")}
          className={`h-9 px-4 rounded-lg text-xs font-bold flex items-center gap-1.5 ${
            tab === "import" ? "bg-[#1D4ED8] text-white" : "text-[#475569] hover:bg-[#EFF6FF]"
          }`}
        >
          <Upload className="w-3.5 h-3.5" />
          Import / Create Case (.m / CSV / Blank)
        </button>
        <button
          type="button"
          onClick={() => setTab("studies")}
          className={`h-9 px-4 rounded-lg text-xs font-bold ${
            tab === "studies" ? "bg-[#1D4ED8] text-white" : "text-[#475569] hover:bg-[#EFF6FF]"
          }`}
        >
          Visual Study Builder ({studies.length})
        </button>
      </div>

      {/* ========================== TAB 1: INLINE CASE EDITOR ========================== */}
      {tab === "editor" && (
        <div className="grid grid-cols-1 lg:grid-cols-12 gap-5 items-start">
          {/* Case Sidebar */}
          <div className="lg:col-span-3 space-y-2.5">
            <button
              type="button"
              onClick={() => {
                setEditSpec({
                  case_id: `custom_grid_${(catalog?.cases.length ?? 4) + 1}`,
                  name: `Custom Hybrid Grid #${(catalog?.cases.length ?? 4) + 1}`,
                  base_mva: 100,
                  f_base_hz: 60,
                  v_base_kv: 230,
                  buses: [
                    { id: 1, type: "Slack", v_spec_pu: 1.04, angle_deg: 0, p_gen_pu: 0, q_gen_pu: 0, p_load_pu: 0, q_load_pu: 0, g_shunt_pu: 0, b_shunt_pu: 0 },
                    { id: 2, type: "PV", v_spec_pu: 1.02, angle_deg: 0, p_gen_pu: 0.8, q_gen_pu: 0, p_load_pu: 0.2, q_load_pu: 0.05, g_shunt_pu: 0, b_shunt_pu: 0 },
                    { id: 3, type: "PQ", v_spec_pu: 1.0, angle_deg: 0, p_gen_pu: 0, q_gen_pu: 0, p_load_pu: 1.2, q_load_pu: 0.4, g_shunt_pu: 0, b_shunt_pu: 0 },
                  ],
                  branches: [
                    { from: 1, to: 2, r_pu: 0.01, x_pu: 0.06, b_total_pu: 0.06, tap_ratio: 1, shift_deg: 0, status: 1 },
                    { from: 2, to: 3, r_pu: 0.015, x_pu: 0.08, b_total_pu: 0.08, tap_ratio: 1, shift_deg: 0, status: 1 },
                    { from: 1, to: 3, r_pu: 0.012, x_pu: 0.07, b_total_pu: 0.07, tap_ratio: 1, shift_deg: 0, status: 1 },
                  ],
                  sgs: [
                    { id: "SG1", kind: "sg_kundur6", bus: 1, online: 1, mbase_mva: 250, h_s: 5.0, pmax_pu: 1.25, has_excitation: true },
                  ],
                  ibrs: [
                    { id: "IBR2", kind: "ibr_dual", bus: 2, initial_mode: "GFL", online: 1, rating_mva: 150 },
                  ],
                });
                setAllowOverwriteCustom(true);
                setCaseSaveStatus(null);
              }}
              className="w-full h-10 px-4 rounded-xl bg-[#1D4ED8] hover:bg-[#1E40AF] text-white text-xs font-bold flex items-center justify-center gap-1.5 shadow-xs transition-colors"
            >
              <Plus className="w-4 h-4" />
              สร้างเคสใหม่ (3-Bus Starter)
            </button>

            {(catalog?.cases ?? []).map((c) => {
              const isLocked = LOCKED_BASELINES.has(c.case_id);
              return (
                <button
                  key={c.case_id}
                  type="button"
                  onClick={() => setActiveCaseId(c.case_id)}
                  className={`w-full text-left p-3.5 rounded-xl border transition-colors ${
                    c.case_id === activeCaseId
                      ? "bg-[#EFF6FF] border-[#1D4ED8]"
                      : "bg-white border-[#DCE6F4] hover:border-[#93C5FD]"
                  }`}
                >
                  <div className="flex items-center justify-between gap-2">
                    <span className="text-xs font-bold text-[#0F2557] truncate">
                      {caseDisplayName(c.case_id, c.name)}
                    </span>
                    <span
                      className={`shrink-0 px-1.5 py-0.5 rounded text-[10px] font-semibold flex items-center gap-0.5 ${
                        isLocked ? "bg-[#F1F5F9] text-[#475569]" : "bg-[#DCFCE7] text-[#166534]"
                      }`}
                    >
                      {isLocked ? <Lock className="w-2.5 h-2.5" /> : <CheckCircle2 className="w-2.5 h-2.5" />}
                      {isLocked ? "Baseline" : "Custom"}
                    </span>
                  </div>
                  <div className="mt-1 font-mono text-[11px] text-[#64748B]">{c.case_id}</div>
                  <div className="mt-1.5 flex gap-3 font-mono text-[11px] text-[#1D4ED8]">
                    <span>{c.n_bus} Buses</span>
                    <span>{c.n_branch} Lines</span>
                    <span>
                      {c.n_sg} SG + {c.n_ibr} IBR
                    </span>
                  </div>
                </button>
              );
            })}
          </div>

          {/* Inline Editor Tables */}
          <div className="lg:col-span-9 space-y-4">
            {editSpec && (
              <>
                {/* Top Save & Metadata Card */}
                <div className="card-surface p-4 space-y-3">
                  <div className="flex flex-wrap items-center justify-between gap-3">
                    <div>
                      <h2 className="text-sm font-bold text-[#0F2557]">
                        แก้ไขพารามิเตอร์โครงข่าย — {caseDisplayName(activeCaseId, topology?.name)}
                      </h2>
                      <p className="text-[11px] text-[#64748B]">
                        แก้ไขค่าในตารางได้โดยตรง ไม่ต้องแก้ .json ด้วยตนเอง เคสมาตรฐานจะถูกป้องกันและบันทึกเป็น Case ID ใหม่
                      </p>
                    </div>
                    <button
                      type="button"
                      disabled={!connected || savingCase}
                      onClick={() => handleSaveCustomCase(editSpec, allowOverwriteCustom)}
                      className="h-9 px-4 rounded-lg bg-[#1D4ED8] hover:bg-[#1E40AF] disabled:opacity-50 text-white text-xs font-bold flex items-center gap-1.5"
                    >
                      <ShieldCheck className="w-4 h-4" />
                      {savingCase ? "กำลังตรวจสอบ PF & บันทึก..." : "ตรวจสอบ PF และบันทึกเคส"}
                    </button>
                  </div>

                  <div className="grid grid-cols-2 sm:grid-cols-5 gap-3 text-xs">
                    <div className="sm:col-span-2">
                      <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Target Case ID</label>
                      <input
                        type="text"
                        value={editSpec.case_id}
                        onChange={(e) => setEditSpec({ ...editSpec, case_id: e.target.value })}
                        className="w-full h-8 px-2.5 rounded border border-[#CBD5E1] bg-white font-mono text-xs text-[#0F2557]"
                      />
                    </div>
                    <div className="sm:col-span-2">
                      <label className="block text-[11px] font-semibold text-[#64748B] mb-1">ชื่อแสดงผล (Display Name)</label>
                      <input
                        type="text"
                        value={editSpec.name}
                        onChange={(e) => setEditSpec({ ...editSpec, name: e.target.value })}
                        className="w-full h-8 px-2.5 rounded border border-[#CBD5E1] bg-white text-xs text-[#0F2557]"
                      />
                    </div>
                    <div>
                      <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Base MVA</label>
                      <input
                        type="number"
                        value={editSpec.base_mva}
                        onChange={(e) => setEditSpec({ ...editSpec, base_mva: Number(e.target.value) || 100 })}
                        className="w-full h-8 px-2.5 rounded border border-[#CBD5E1] bg-white font-mono text-xs"
                      />
                    </div>
                  </div>

                  {!LOCKED_BASELINES.has(editSpec.case_id) && (
                    <label className="inline-flex items-center gap-2 text-[11px] text-[#475569] cursor-pointer">
                      <input
                        type="checkbox"
                        checked={allowOverwriteCustom}
                        onChange={(e) => setAllowOverwriteCustom(e.target.checked)}
                        className="accent-[#1D4ED8]"
                      />
                      อัปเดตทับเคส Custom ชื่อเดียวกันได้ (หากเปลี่ยนเป็นชื่อใหม่จะเป็นการสร้างเคสเพิ่ม)
                    </label>
                  )}

                  {caseSaveStatus && (
                    <div
                      className={`p-2.5 rounded-lg border text-xs font-mono flex flex-wrap items-center justify-between gap-2 ${
                        caseSaveStatus.ok
                          ? "bg-[#DCFCE7] border-[#86EFAC] text-[#166534]"
                          : "bg-[#FEF2F2] border-[#FECACA] text-[#991B1B]"
                      }`}
                    >
                      <span>
                        <HtmlMathText text={caseSaveStatus.message} />
                      </span>
                      {caseSaveStatus.ok && lastSavedCaseId && (
                        <Link
                          href="/simulation"
                          className="h-7 px-3 rounded-md bg-[#1D4ED8] hover:bg-[#1E40AF] text-white font-sans text-xs font-bold inline-flex items-center gap-1"
                        >
                          <Play className="w-3 h-3" /> ไปจำลอง {lastSavedCaseId} ทันที
                        </Link>
                      )}
                    </div>
                  )}
                </div>

                {/* Buses Inline Editable Table */}
                <div className="card-surface overflow-hidden">
                  <div className="px-4 py-2.5 border-b border-[#DCE6F4] flex items-center justify-between">
                    <h3 className="text-sm font-bold text-[#0F2557]">Buses ({editSpec.buses.length})</h3>
                    <button
                      type="button"
                      onClick={() => {
                        const nextId = Math.max(0, ...editSpec.buses.map((b) => b.id)) + 1;
                        setEditSpec({
                          ...editSpec,
                          buses: [
                            ...editSpec.buses,
                            {
                              id: nextId,
                              type: "PQ",
                              v_spec_pu: 1.0,
                              angle_deg: 0.0,
                              p_gen_pu: 0.0,
                              q_gen_pu: 0.0,
                              p_load_pu: 0.2,
                              q_load_pu: 0.05,
                              g_shunt_pu: 0.0,
                              b_shunt_pu: 0.0,
                            },
                          ],
                        });
                      }}
                      className="h-7 px-2.5 rounded border border-[#BFDBFE] bg-[#EFF6FF] text-xs font-semibold text-[#1D4ED8] flex items-center gap-1"
                    >
                      <Plus className="w-3.5 h-3.5" /> เพิ่มบัส
                    </button>
                  </div>
                  <div className="max-h-64 overflow-auto">
                    <table className="w-full text-xs">
                      <thead className="bg-[#F8FAFC] text-[#475569] sticky top-0 border-b border-[#E2E8F0]">
                        <tr>
                          <th className="py-2 px-2 text-left">ID</th>
                          <th className="py-2 px-2 text-left">Type</th>
                          <th className="py-2 px-2 text-right">
                            V<sub>spec</sub> (pu)
                          </th>
                          <th className="py-2 px-2 text-right">
                            P<sub>gen</sub> (pu)
                          </th>
                          <th className="py-2 px-2 text-right">
                            P<sub>load</sub> (pu)
                          </th>
                          <th className="py-2 px-2 text-right">
                            Q<sub>load</sub> (pu)
                          </th>
                          <th className="py-2 px-2 text-center">ลบ</th>
                        </tr>
                      </thead>
                      <tbody className="divide-y divide-[#F1F5F9] font-mono">
                        {editSpec.buses.map((b, idx) => (
                          <tr key={idx} className="hover:bg-[#F8FAFC]">
                            <td className="py-1 px-2 font-bold text-[#0F2557]">{b.id}</td>
                            <td className="py-1 px-2">
                              <select
                                value={b.type}
                                onChange={(e) => {
                                  const next = [...editSpec.buses];
                                  next[idx] = { ...b, type: e.target.value as "Slack" | "PV" | "PQ" };
                                  setEditSpec({ ...editSpec, buses: next });
                                }}
                                className="h-7 px-1.5 rounded border border-[#E2E8F0] bg-white text-[11px]"
                              >
                                <option value="Slack">Slack</option>
                                <option value="PV">PV</option>
                                <option value="PQ">PQ</option>
                              </select>
                            </td>
                            <td className="py-1 px-2 text-right">
                              <input
                                type="number"
                                step="0.005"
                                value={b.v_spec_pu}
                                onChange={(e) => {
                                  const next = [...editSpec.buses];
                                  next[idx] = { ...b, v_spec_pu: Number(e.target.value) };
                                  setEditSpec({ ...editSpec, buses: next });
                                }}
                                className="h-7 w-20 px-1.5 text-right rounded border border-[#E2E8F0]"
                              />
                            </td>
                            <td className="py-1 px-2 text-right">
                              <input
                                type="number"
                                step="0.05"
                                value={b.p_gen_pu}
                                onChange={(e) => {
                                  const next = [...editSpec.buses];
                                  next[idx] = { ...b, p_gen_pu: Number(e.target.value) };
                                  setEditSpec({ ...editSpec, buses: next });
                                }}
                                className="h-7 w-20 px-1.5 text-right rounded border border-[#E2E8F0]"
                              />
                            </td>
                            <td className="py-1 px-2 text-right">
                              <input
                                type="number"
                                step="0.05"
                                value={b.p_load_pu}
                                onChange={(e) => {
                                  const next = [...editSpec.buses];
                                  next[idx] = { ...b, p_load_pu: Number(e.target.value) };
                                  setEditSpec({ ...editSpec, buses: next });
                                }}
                                className="h-7 w-20 px-1.5 text-right rounded border border-[#E2E8F0]"
                              />
                            </td>
                            <td className="py-1 px-2 text-right">
                              <input
                                type="number"
                                step="0.05"
                                value={b.q_load_pu}
                                onChange={(e) => {
                                  const next = [...editSpec.buses];
                                  next[idx] = { ...b, q_load_pu: Number(e.target.value) };
                                  setEditSpec({ ...editSpec, buses: next });
                                }}
                                className="h-7 w-20 px-1.5 text-right rounded border border-[#E2E8F0]"
                              />
                            </td>
                            <td className="py-1 px-2 text-center">
                              <button
                                type="button"
                                onClick={() =>
                                  setEditSpec({
                                    ...editSpec,
                                    buses: editSpec.buses.filter((_, k) => k !== idx),
                                  })
                                }
                                className="p-1 text-[#94A3B8] hover:text-[#DC2626]"
                              >
                                <Trash2 className="w-3.5 h-3.5" />
                              </button>
                            </td>
                          </tr>
                        ))}
                      </tbody>
                    </table>
                  </div>
                </div>

                {/* Branches Inline Editable Table */}
                <div className="card-surface overflow-hidden">
                  <div className="px-4 py-2.5 border-b border-[#DCE6F4] flex items-center justify-between">
                    <h3 className="text-sm font-bold text-[#0F2557]">Branches &amp; Transformers ({editSpec.branches.length})</h3>
                    <button
                      type="button"
                      onClick={() => {
                        const b1 = editSpec.buses[0]?.id ?? 1;
                        const b2 = editSpec.buses[1]?.id ?? b1;
                        setEditSpec({
                          ...editSpec,
                          branches: [
                            ...editSpec.branches,
                            {
                              from: b1,
                              to: b2,
                              r_pu: 0.01,
                              x_pu: 0.08,
                              b_total_pu: 0.05,
                              tap_ratio: 1.0,
                              shift_deg: 0.0,
                              status: 1,
                            },
                          ],
                        });
                      }}
                      className="h-7 px-2.5 rounded border border-[#BFDBFE] bg-[#EFF6FF] text-xs font-semibold text-[#1D4ED8] flex items-center gap-1"
                    >
                      <Plus className="w-3.5 h-3.5" /> เพิ่มสายส่ง
                    </button>
                  </div>
                  <div className="max-h-60 overflow-auto">
                    <table className="w-full text-xs">
                      <thead className="bg-[#F8FAFC] text-[#475569] sticky top-0 border-b border-[#E2E8F0]">
                        <tr>
                          <th className="py-2 px-2 text-left">From</th>
                          <th className="py-2 px-2 text-left">To</th>
                          <th className="py-2 px-2 text-right">R (pu)</th>
                          <th className="py-2 px-2 text-right">X (pu)</th>
                          <th className="py-2 px-2 text-right">
                            B<sub>tot</sub> (pu)
                          </th>
                          <th className="py-2 px-2 text-right">Tap</th>
                          <th className="py-2 px-2 text-center">ลบ</th>
                        </tr>
                      </thead>
                      <tbody className="divide-y divide-[#F1F5F9] font-mono">
                        {editSpec.branches.map((br, idx) => (
                          <tr key={idx} className="hover:bg-[#F8FAFC]">
                            <td className="py-1 px-2">
                              <input
                                type="number"
                                value={br.from}
                                onChange={(e) => {
                                  const next = [...editSpec.branches];
                                  next[idx] = { ...br, from: Number(e.target.value) };
                                  setEditSpec({ ...editSpec, branches: next });
                                }}
                                className="h-7 w-16 px-1.5 rounded border border-[#E2E8F0]"
                              />
                            </td>
                            <td className="py-1 px-2">
                              <input
                                type="number"
                                value={br.to}
                                onChange={(e) => {
                                  const next = [...editSpec.branches];
                                  next[idx] = { ...br, to: Number(e.target.value) };
                                  setEditSpec({ ...editSpec, branches: next });
                                }}
                                className="h-7 w-16 px-1.5 rounded border border-[#E2E8F0]"
                              />
                            </td>
                            <td className="py-1 px-2 text-right">
                              <input
                                type="number"
                                step="0.002"
                                value={br.r_pu}
                                onChange={(e) => {
                                  const next = [...editSpec.branches];
                                  next[idx] = { ...br, r_pu: Number(e.target.value) };
                                  setEditSpec({ ...editSpec, branches: next });
                                }}
                                className="h-7 w-20 px-1.5 text-right rounded border border-[#E2E8F0]"
                              />
                            </td>
                            <td className="py-1 px-2 text-right">
                              <input
                                type="number"
                                step="0.005"
                                value={br.x_pu}
                                onChange={(e) => {
                                  const next = [...editSpec.branches];
                                  next[idx] = { ...br, x_pu: Number(e.target.value) };
                                  setEditSpec({ ...editSpec, branches: next });
                                }}
                                className="h-7 w-20 px-1.5 text-right rounded border border-[#E2E8F0]"
                              />
                            </td>
                            <td className="py-1 px-2 text-right">
                              <input
                                type="number"
                                step="0.005"
                                value={br.b_total_pu}
                                onChange={(e) => {
                                  const next = [...editSpec.branches];
                                  next[idx] = { ...br, b_total_pu: Number(e.target.value) };
                                  setEditSpec({ ...editSpec, branches: next });
                                }}
                                className="h-7 w-20 px-1.5 text-right rounded border border-[#E2E8F0]"
                              />
                            </td>
                            <td className="py-1 px-2 text-right">
                              <input
                                type="number"
                                step="0.01"
                                value={br.tap_ratio}
                                onChange={(e) => {
                                  const next = [...editSpec.branches];
                                  next[idx] = { ...br, tap_ratio: Number(e.target.value) || 1.0 };
                                  setEditSpec({ ...editSpec, branches: next });
                                }}
                                className="h-7 w-16 px-1.5 text-right rounded border border-[#E2E8F0]"
                              />
                            </td>
                            <td className="py-1 px-2 text-center">
                              <button
                                type="button"
                                onClick={() =>
                                  setEditSpec({
                                    ...editSpec,
                                    branches: editSpec.branches.filter((_, k) => k !== idx),
                                  })
                                }
                                className="p-1 text-[#94A3B8] hover:text-[#DC2626]"
                              >
                                <Trash2 className="w-3.5 h-3.5" />
                              </button>
                            </td>
                          </tr>
                        ))}
                      </tbody>
                    </table>
                  </div>
                </div>

                {/* Generators & IBRs Inline Table */}
                <div className="card-surface overflow-hidden">
                  <div className="px-4 py-2.5 border-b border-[#DCE6F4] flex flex-wrap items-center justify-between gap-2">
                    <h3 className="text-sm font-bold text-[#0F2557]">
                      Generators &amp; Inverters ({editSpec.sgs.length} SG + {editSpec.ibrs.length} IBR)
                    </h3>
                    <div className="flex items-center gap-2">
                      <button
                        type="button"
                        onClick={() =>
                          setEditSpec({
                            ...editSpec,
                            sgs: [
                              ...editSpec.sgs,
                              {
                                id: `SG_${editSpec.sgs.length + 1}`,
                                kind: "sg_kundur6",
                                bus: editSpec.buses[0]?.id ?? 1,
                                online: 1,
                                mbase_mva: 250,
                                h_s: 5.0,
                                pmax_pu: 1.25,
                                has_excitation: true,
                              },
                            ],
                          })
                        }
                        className="h-7 px-2.5 rounded border border-[#FECACA] bg-[#FEF2F2] text-xs font-semibold text-[#B91C1C] flex items-center gap-1"
                      >
                        <Plus className="w-3.5 h-3.5" /> เพิ่ม SG
                      </button>
                      <button
                        type="button"
                        onClick={() =>
                          setEditSpec({
                            ...editSpec,
                            ibrs: [
                              ...editSpec.ibrs,
                              {
                                id: `IBR_${editSpec.ibrs.length + 1}`,
                                kind: "ibr_dual",
                                bus: editSpec.buses[1]?.id ?? editSpec.buses[0]?.id ?? 1,
                                initial_mode: "GFL",
                                online: 1,
                                rating_mva: 100,
                              },
                            ],
                          })
                        }
                        className="h-7 px-2.5 rounded border border-[#BFDBFE] bg-[#EFF6FF] text-xs font-semibold text-[#1D4ED8] flex items-center gap-1"
                      >
                        <Plus className="w-3.5 h-3.5" /> เพิ่ม IBR
                      </button>
                    </div>
                  </div>
                  <div className="max-h-64 overflow-auto">
                    <table className="w-full text-xs">
                      <thead className="bg-[#F8FAFC] text-[#475569] sticky top-0 border-b border-[#E2E8F0]">
                        <tr>
                          <th className="py-2 px-3 text-left">Device ID</th>
                          <th className="py-2 px-2 text-left">ประเภท / โมเดล</th>
                          <th className="py-2 px-2 text-right">Bus</th>
                          <th className="py-2 px-2 text-right">MVA Rating</th>
                          <th className="py-2 px-2 text-right">H (s) / Mode</th>
                          <th className="py-2 px-3 text-right">ดำเนินการ</th>
                        </tr>
                      </thead>
                      <tbody className="divide-y divide-[#F1F5F9]">
                        {editSpec.sgs.map((sg, idx) => (
                          <tr key={`sg-${idx}`} className="hover:bg-[#F8FAFC]">
                            <td className="py-1.5 px-3 font-mono font-bold text-[#B91C1C]">
                              <input
                                type="text"
                                value={sg.id}
                                onChange={(e) => {
                                  const next = [...editSpec.sgs];
                                  next[idx] = { ...sg, id: e.target.value };
                                  setEditSpec({ ...editSpec, sgs: next });
                                }}
                                className="h-7 w-24 px-1.5 rounded border border-[#E2E8F0]"
                              />
                            </td>
                            <td className="py-1.5 px-2">
                              <select
                                value={sg.kind}
                                onChange={(e) => {
                                  const next = [...editSpec.sgs];
                                  next[idx] = { ...sg, kind: e.target.value };
                                  setEditSpec({ ...editSpec, sgs: next });
                                }}
                                className="h-7 px-2 rounded border border-[#E2E8F0] bg-white text-[11px]"
                              >
                                <option value="sg_kundur6">Synchronous Generator (6th-Order)</option>
                                <option value="sg_classical">Classical Synchronous Generator</option>
                              </select>
                            </td>
                            <td className="py-1.5 px-2 text-right">
                              <input
                                type="number"
                                value={sg.bus}
                                onChange={(e) => {
                                  const next = [...editSpec.sgs];
                                  next[idx] = { ...sg, bus: Number(e.target.value) };
                                  setEditSpec({ ...editSpec, sgs: next });
                                }}
                                className="h-7 w-14 px-1.5 text-right rounded border border-[#E2E8F0] font-mono"
                              />
                            </td>
                            <td className="py-1.5 px-2 text-right">
                              <input
                                type="number"
                                value={sg.mbase_mva}
                                onChange={(e) => {
                                  const next = [...editSpec.sgs];
                                  next[idx] = { ...sg, mbase_mva: Number(e.target.value) || 100 };
                                  setEditSpec({ ...editSpec, sgs: next });
                                }}
                                className="h-7 w-20 px-1.5 text-right rounded border border-[#E2E8F0] font-mono"
                              />
                            </td>
                            <td className="py-1.5 px-2 text-right">
                              <input
                                type="number"
                                step="0.5"
                                value={sg.h_s}
                                onChange={(e) => {
                                  const next = [...editSpec.sgs];
                                  next[idx] = { ...sg, h_s: Number(e.target.value) || 4.0 };
                                  setEditSpec({ ...editSpec, sgs: next });
                                }}
                                className="h-7 w-16 px-1.5 text-right rounded border border-[#E2E8F0] font-mono"
                              />
                            </td>
                            <td className="py-1.5 px-3 text-right">
                              <button
                                type="button"
                                onClick={() =>
                                  setEditSpec({
                                    ...editSpec,
                                    sgs: editSpec.sgs.filter((_, k) => k !== idx),
                                  })
                                }
                                className="p-1 text-[#94A3B8] hover:text-[#DC2626]"
                              >
                                <Trash2 className="w-3.5 h-3.5" />
                              </button>
                            </td>
                          </tr>
                        ))}

                        {editSpec.ibrs.map((ibr, idx) => (
                          <tr key={`ibr-${idx}`} className="hover:bg-[#F8FAFC]">
                            <td className="py-1.5 px-3 font-mono font-bold text-[#1D4ED8]">
                              <input
                                type="text"
                                value={ibr.id}
                                onChange={(e) => {
                                  const next = [...editSpec.ibrs];
                                  next[idx] = { ...ibr, id: e.target.value };
                                  setEditSpec({ ...editSpec, ibrs: next });
                                }}
                                className="h-7 w-24 px-1.5 rounded border border-[#E2E8F0]"
                              />
                            </td>
                            <td className="py-1.5 px-2 text-[#475569]">Dual-Mode Inverter (GFL/GFM)</td>
                            <td className="py-1.5 px-2 text-right">
                              <input
                                type="number"
                                value={ibr.bus}
                                onChange={(e) => {
                                  const next = [...editSpec.ibrs];
                                  next[idx] = { ...ibr, bus: Number(e.target.value) };
                                  setEditSpec({ ...editSpec, ibrs: next });
                                }}
                                className="h-7 w-14 px-1.5 text-right rounded border border-[#E2E8F0] font-mono"
                              />
                            </td>
                            <td className="py-1.5 px-2 text-right">
                              <input
                                type="number"
                                value={ibr.rating_mva}
                                onChange={(e) => {
                                  const next = [...editSpec.ibrs];
                                  next[idx] = { ...ibr, rating_mva: Number(e.target.value) || 100 };
                                  setEditSpec({ ...editSpec, ibrs: next });
                                }}
                                className="h-7 w-20 px-1.5 text-right rounded border border-[#E2E8F0] font-mono"
                              />
                            </td>
                            <td className="py-1.5 px-2 text-right">
                              <select
                                value={ibr.initial_mode}
                                onChange={(e) => {
                                  const next = [...editSpec.ibrs];
                                  next[idx] = { ...ibr, initial_mode: e.target.value };
                                  setEditSpec({ ...editSpec, ibrs: next });
                                }}
                                className="h-7 px-2 rounded border border-[#E2E8F0] bg-white font-mono text-[11px] font-bold text-[#1D4ED8]"
                              >
                                <option value="GFL">GFL</option>
                                <option value="GFM">GFM</option>
                              </select>
                            </td>
                            <td className="py-1.5 px-3 text-right">
                              <button
                                type="button"
                                onClick={() =>
                                  setEditSpec({
                                    ...editSpec,
                                    ibrs: editSpec.ibrs.filter((_, k) => k !== idx),
                                  })
                                }
                                className="p-1 text-[#94A3B8] hover:text-[#DC2626]"
                              >
                                <Trash2 className="w-3.5 h-3.5" />
                              </button>
                            </td>
                          </tr>
                        ))}
                      </tbody>
                    </table>
                  </div>
                </div>
              </>
            )}
          </div>
        </div>
      )}

      {/* ========================== TAB 2: IMPORT / CREATE CASE ========================== */}
      {tab === "import" && (
        <div className="grid grid-cols-1 xl:grid-cols-12 gap-5 items-start">
          <div className="xl:col-span-7 card-surface p-5 space-y-4">
            <div className="flex flex-wrap items-center justify-between gap-2">
              <div className="flex items-center gap-2">
                <button
                  type="button"
                  onClick={() => setImportFormat("matpower")}
                  className={`h-8 px-3 rounded-lg text-xs font-bold border ${
                    importFormat === "matpower"
                      ? "bg-[#EFF6FF] border-[#1D4ED8] text-[#1D4ED8]"
                      : "bg-white border-[#CBD5E1] text-[#475569]"
                  }`}
                >
                  MATPOWER (.m)
                </button>
                <button
                  type="button"
                  onClick={() => setImportFormat("csv")}
                  className={`h-8 px-3 rounded-lg text-xs font-bold border ${
                    importFormat === "csv"
                      ? "bg-[#EFF6FF] border-[#1D4ED8] text-[#1D4ED8]"
                      : "bg-white border-[#CBD5E1] text-[#475569]"
                  }`}
                >
                  CSV Format (Buses / Branches / Devices)
                </button>
              </div>

              <div className="flex items-center gap-1.5">
                <button
                  type="button"
                  onClick={() => loadSampleTemplates("matpower")}
                  className="h-7 px-2.5 rounded border border-[#CBD5E1] bg-white hover:bg-[#F8FAFC] text-[11px] font-semibold text-[#334155]"
                >
                  ตัวอย่าง MATPOWER .m
                </button>
                <button
                  type="button"
                  onClick={() => loadSampleTemplates("csv")}
                  className="h-7 px-2.5 rounded border border-[#CBD5E1] bg-white hover:bg-[#F8FAFC] text-[11px] font-semibold text-[#334155]"
                >
                  ตัวอย่าง CSV
                </button>
                <button
                  type="button"
                  onClick={() => loadSampleTemplates("blank")}
                  className="h-7 px-2.5 rounded border border-[#BFDBFE] bg-[#EFF6FF] hover:bg-[#DBEAFE] text-[11px] font-semibold text-[#1D4ED8]"
                >
                  Blank 3-Bus Starter
                </button>
              </div>
            </div>

            {importFormat === "matpower" ? (
              <div className="space-y-2.5">
                <label className="inline-flex items-center gap-2 h-8 px-3 rounded-lg border border-dashed border-[#93C5FD] bg-[#F8FAFF] text-xs font-semibold text-[#1D4ED8] cursor-pointer">
                  <FileUp className="w-3.5 h-3.5" />
                  เลือกไฟล์ .m จากเครื่อง
                  <input
                    type="file"
                    accept=".m,.txt"
                    className="hidden"
                    onChange={(e) => handleUploadFile(e, "matpower")}
                  />
                </label>
                <textarea
                  value={matpowerText}
                  onChange={(e) => setMatpowerText(e.target.value)}
                  rows={14}
                  placeholder="วางเนื้อหาไฟล์ MATPOWER mpc.bus / mpc.gen / mpc.branch ที่นี่..."
                  className="w-full p-3 rounded-lg border border-[#CBD5E1] bg-[#F8FAFC] font-mono text-xs text-[#0F2557] focus:outline-none focus:border-[#1D4ED8]"
                />
              </div>
            ) : (
              <div className="space-y-3">
                <div>
                  <div className="flex items-center justify-between mb-1">
                    <label className="text-xs font-bold text-[#0F2557]">1. Buses CSV</label>
                    <label className="text-[11px] font-semibold text-[#1D4ED8] cursor-pointer">
                      อัปโหลด buses.csv
                      <input type="file" accept=".csv,.txt" className="hidden" onChange={(e) => handleUploadFile(e, "buses")} />
                    </label>
                  </div>
                  <textarea
                    value={busesCsv}
                    onChange={(e) => setBusesCsv(e.target.value)}
                    rows={5}
                    className="w-full p-2.5 rounded-lg border border-[#CBD5E1] bg-[#F8FAFC] font-mono text-[11px]"
                  />
                </div>
                <div>
                  <div className="flex items-center justify-between mb-1">
                    <label className="text-xs font-bold text-[#0F2557]">2. Branches CSV</label>
                    <label className="text-[11px] font-semibold text-[#1D4ED8] cursor-pointer">
                      อัปโหลด branches.csv
                      <input type="file" accept=".csv,.txt" className="hidden" onChange={(e) => handleUploadFile(e, "branches")} />
                    </label>
                  </div>
                  <textarea
                    value={branchesCsv}
                    onChange={(e) => setBranchesCsv(e.target.value)}
                    rows={5}
                    className="w-full p-2.5 rounded-lg border border-[#CBD5E1] bg-[#F8FAFC] font-mono text-[11px]"
                  />
                </div>
                <div>
                  <div className="flex items-center justify-between mb-1">
                    <label className="text-xs font-bold text-[#0F2557]">3. Devices CSV (ไม่ใส่ก็ได้ — ระบบสร้างให้จาก PV/Slack อัตโนมัติ)</label>
                    <label className="text-[11px] font-semibold text-[#1D4ED8] cursor-pointer">
                      อัปโหลด devices.csv
                      <input type="file" accept=".csv,.txt" className="hidden" onChange={(e) => handleUploadFile(e, "devices")} />
                    </label>
                  </div>
                  <textarea
                    value={devicesCsv}
                    onChange={(e) => setDevicesCsv(e.target.value)}
                    rows={4}
                    className="w-full p-2.5 rounded-lg border border-[#CBD5E1] bg-[#F8FAFC] font-mono text-[11px]"
                  />
                </div>
              </div>
            )}

            <div className="flex flex-wrap items-center gap-3">
              <input
                type="text"
                value={importCaseId}
                onChange={(e) => setImportCaseId(e.target.value)}
                placeholder="ตั้งชื่อ Case ID ใหม่"
                className="h-9 px-3 rounded-lg border border-[#CBD5E1] bg-white font-mono text-xs text-[#0F2557]"
              />
              <button
                type="button"
                disabled={!connected || parsingImport}
                onClick={handleParseImport}
                className="h-9 px-4 rounded-lg bg-[#0F2557] hover:bg-[#1E3A8A] text-white text-xs font-bold flex items-center gap-1.5"
              >
                <Sparkles className="w-3.5 h-3.5" />
                {parsingImport ? "กำลังอ่านข้อมูล..." : "Parse & Preview"}
              </button>
            </div>

            {importStatus && (
              <div
                className={`p-2.5 rounded-lg border text-xs font-mono ${
                  importStatus.ok
                    ? "bg-[#DCFCE7] border-[#86EFAC] text-[#166534]"
                    : "bg-[#FEF2F2] border-[#FECACA] text-[#991B1B]"
                }`}
              >
                {importStatus.message}
              </div>
            )}
          </div>

          {/* Preview + Assign SG/IBR Panel */}
          <div className="xl:col-span-5 card-surface p-5 space-y-4">
            <h3 className="text-sm font-bold text-[#0F2557]">ตัวอย่างโครงข่ายและการกำหนด SG / IBR</h3>
            {importPreview ? (
              <>
                <div className="grid grid-cols-3 gap-2.5 text-center">
                  <div className="p-2.5 rounded-lg bg-[#F8FAFC] border border-[#DCE6F4]">
                    <div className="text-[11px] text-[#64748B]">Buses</div>
                    <div className="text-lg font-bold text-[#0F2557]">{importPreview.buses.length}</div>
                  </div>
                  <div className="p-2.5 rounded-lg bg-[#F8FAFC] border border-[#DCE6F4]">
                    <div className="text-[11px] text-[#64748B]">Branches</div>
                    <div className="text-lg font-bold text-[#0F2557]">{importPreview.branches.length}</div>
                  </div>
                  <div className="p-2.5 rounded-lg bg-[#EFF6FF] border border-[#BFDBFE]">
                    <div className="text-[11px] text-[#1D4ED8]">SG + IBR</div>
                    <div className="text-lg font-bold text-[#1D4ED8]">
                      {importPreview.sgs.length} + {importPreview.ibrs.length}
                    </div>
                  </div>
                </div>

                <div className="border border-[#E2E8F0] rounded-lg overflow-hidden">
                  <table className="w-full text-xs">
                    <thead className="bg-[#F8FAFC] text-[#475569] border-b border-[#E2E8F0]">
                      <tr>
                        <th className="py-2 px-3 text-left">ID</th>
                        <th className="py-2 px-2 text-right">Bus</th>
                        <th className="py-2 px-2 text-left">ชนิดอุปกรณ์</th>
                        <th className="py-2 px-3 text-right">สลับ SG↔IBR</th>
                      </tr>
                    </thead>
                    <tbody className="divide-y divide-[#F1F5F9]">
                      {importPreview.sgs.map((sg, idx) => (
                        <tr key={`psg-${idx}`}>
                          <td className="py-1.5 px-3 font-mono font-bold text-[#B91C1C]">{sg.id}</td>
                          <td className="py-1.5 px-2 text-right font-mono">{sg.bus}</td>
                          <td className="py-1.5 px-2 text-[#B91C1C] font-semibold">SG (Kundur6)</td>
                          <td className="py-1.5 px-3 text-right">
                            <button
                              type="button"
                              onClick={() => {
                                const remSgs = importPreview.sgs.filter((_, k) => k !== idx);
                                const addIbr = {
                                  id: sg.id.replace(/^SG/i, "IBR"),
                                  kind: "ibr_dual",
                                  bus: sg.bus,
                                  initial_mode: "GFL",
                                  online: 1,
                                  rating_mva: sg.mbase_mva,
                                };
                                setImportPreview({
                                  ...importPreview,
                                  sgs: remSgs,
                                  ibrs: [...importPreview.ibrs, addIbr],
                                });
                              }}
                              className="px-2 py-0.5 rounded bg-[#EFF6FF] text-[#1D4ED8] font-semibold text-[11px]"
                            >
                              เปลี่ยนเป็น IBR
                            </button>
                          </td>
                        </tr>
                      ))}
                      {importPreview.ibrs.map((ibr, idx) => (
                        <tr key={`pibr-${idx}`}>
                          <td className="py-1.5 px-3 font-mono font-bold text-[#1D4ED8]">{ibr.id}</td>
                          <td className="py-1.5 px-2 text-right font-mono">{ibr.bus}</td>
                          <td className="py-1.5 px-2 text-[#1D4ED8] font-semibold">IBR ({ibr.initial_mode})</td>
                          <td className="py-1.5 px-3 text-right">
                            <button
                              type="button"
                              onClick={() => {
                                const remIbrs = importPreview.ibrs.filter((_, k) => k !== idx);
                                const addSg = {
                                  id: ibr.id.replace(/^IBR/i, "SG"),
                                  kind: "sg_kundur6",
                                  bus: ibr.bus,
                                  online: 1,
                                  mbase_mva: ibr.rating_mva,
                                  h_s: 5.0,
                                  pmax_pu: 1.25,
                                  has_excitation: true,
                                };
                                setImportPreview({
                                  ...importPreview,
                                  ibrs: remIbrs,
                                  sgs: [...importPreview.sgs, addSg],
                                });
                              }}
                              className="px-2 py-0.5 rounded bg-[#FEF2F2] text-[#B91C1C] font-semibold text-[11px]"
                            >
                              เปลี่ยนเป็น SG
                            </button>
                          </td>
                        </tr>
                      ))}
                    </tbody>
                  </table>
                </div>

                <button
                  type="button"
                  disabled={!connected || savingCase}
                  onClick={handleSaveImportedCase}
                  className="w-full h-9 px-4 rounded-lg bg-[#1D4ED8] hover:bg-[#1E40AF] disabled:opacity-50 text-white text-xs font-bold flex items-center justify-center gap-1.5"
                >
                  <ShieldCheck className="w-4 h-4" />
                  {savingCase ? "กำลังตรวจสอบ PF และบันทึก..." : "นำเข้า ตรวจสอบ PF และบันทึกเคส"}
                </button>
              </>
            ) : (
              <div className="py-10 text-center text-xs text-[#64748B]">
                วางข้อความหรืออัปโหลดไฟล์ .m / .csv แล้วกดปุ่ม <strong className="text-[#0F2557]">Parse &amp; Preview</strong> ด้านซ้าย
              </div>
            )}
          </div>
        </div>
      )}

      {/* ========================== TAB 3: VISUAL STUDY BUILDER ========================== */}
      {tab === "studies" && (
        <div className="grid grid-cols-1 lg:grid-cols-12 gap-5 items-start">
          <div className="lg:col-span-4 space-y-2">
            {studies.map((s, idx) => (
              <button
                key={s.filename}
                type="button"
                onClick={() => setSelectedStudyIdx(idx)}
                className={`w-full text-left p-3.5 rounded-xl border transition-colors ${
                  idx === selectedStudyIdx
                    ? "bg-[#EFF6FF] border-[#1D4ED8]"
                    : "bg-white border-[#DCE6F4] hover:border-[#93C5FD]"
                }`}
              >
                <div className="text-xs font-bold text-[#0F2557]">{s.study_id}</div>
                <div className="mt-0.5 text-[11px] text-[#475569]">
                  {caseDisplayName(s.case_id)} · {controlMethodLabel(s.method_name)}
                </div>
                <div className="mt-1 font-mono text-[10px] text-[#64748B]">{s.filename}</div>
              </button>
            ))}
          </div>

          <div className="lg:col-span-8 card-surface p-4 space-y-4">
            <div className="flex flex-wrap items-center justify-between gap-3">
              <div>
                <h2 className="text-sm font-bold text-[#0F2557]">สร้าง Study Config แบบ Visual (ไม่เขียนทับไฟล์เดิม)</h2>
                <p className="text-[11px] text-[#64748B]">กำหนด Case, Solver และเหตุการณ์ผ่านเมนูด้านล่างได้ทันที</p>
              </div>
              <div className="flex items-center gap-2">
                <input
                  type="text"
                  value={newFilename}
                  onChange={(e) => setNewFilename(e.target.value)}
                  className="h-8 px-2.5 rounded-lg border border-[#CBD5E1] font-mono text-xs"
                />
                <button
                  type="button"
                  disabled={!connected}
                  onClick={handleSaveStudyCopy}
                  className="h-8 px-3 rounded-lg bg-[#1D4ED8] hover:bg-[#1E40AF] text-white text-xs font-bold flex items-center gap-1.5"
                >
                  <Save className="w-3.5 h-3.5" />
                  Save Study Copy
                </button>
              </div>
            </div>

            {studySaveMsg && <div className="text-xs font-mono text-[#1E40AF]">{studySaveMsg}</div>}

            <div className="grid grid-cols-1 sm:grid-cols-3 gap-3 text-xs">
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Case</label>
                <select
                  value={studyCaseId}
                  onChange={(e) => setStudyCaseId(e.target.value)}
                  className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-medium text-[#0F2557]"
                >
                  {(catalog?.cases ?? []).map((c) => (
                    <option key={c.case_id} value={c.case_id}>
                      {caseDisplayName(c.case_id, c.name)}
                    </option>
                  ))}
                </select>
              </div>
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">PF Method</label>
                <select
                  value={studyPfMethod}
                  onChange={(e) => setStudyPfMethod(e.target.value)}
                  className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-medium text-[#0F2557]"
                >
                  {(catalog?.solvers.pf_methods ?? ["newton_raphson"]).map((m) => (
                    <option key={m} value={m}>
                      {pfMethodLabel(m)}
                    </option>
                  ))}
                </select>
              </div>
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">TS Integrator</label>
                <select
                  value={studyIntegrator}
                  onChange={(e) => setStudyIntegrator(e.target.value)}
                  className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-medium text-[#0F2557]"
                >
                  {(catalog?.solvers.ts_integrators ?? ["trapezoidal"]).map((it) => (
                    <option key={it} value={it}>
                      {tsIntegratorLabel(it)}
                    </option>
                  ))}
                </select>
              </div>
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Control Method</label>
                <select
                  value={studyMethod}
                  onChange={(e) => setStudyMethod(e.target.value)}
                  className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-medium text-[#0F2557]"
                >
                  {(catalog?.methods ?? ["adaptive_restoration", "fixed", "instant"]).map((m) => (
                    <option key={m} value={m}>
                      {controlMethodLabel(m)}
                    </option>
                  ))}
                </select>
              </div>
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Step Size dt (s)</label>
                <input
                  type="text"
                  value={studyDt}
                  onChange={(e) => setStudyDt(e.target.value)}
                  className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-mono"
                />
              </div>
              <div>
                <label className="block text-[11px] font-semibold text-[#64748B] mb-1">Horizon t_end (s)</label>
                <input
                  type="text"
                  value={studyTEnd}
                  onChange={(e) => setStudyTEnd(e.target.value)}
                  className="w-full h-9 px-2.5 rounded-lg border border-[#CBD5E1] bg-white font-mono"
                />
              </div>
            </div>

            <EventBuilder topology={studyTopology} events={studyEvents} onChange={setStudyEvents} compact />

            <details className="rounded-lg border border-[#E2E8F0] bg-[#F8FAFC] p-2.5">
              <summary className="text-xs font-semibold text-[#475569] cursor-pointer select-none">
                ดูตัวอย่าง JSON ที่สร้างอัตโนมัติ (ขั้นสูง)
              </summary>
              <pre className="mt-2 p-2.5 rounded bg-white border border-[#E2E8F0] font-mono text-[11px] text-[#0F2557] overflow-auto max-h-60">
                {JSON.stringify(builtStudyConfig, null, 2)}
              </pre>
            </details>
          </div>
        </div>
      )}
    </div>
  );
}
