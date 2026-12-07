export interface SolverCatalog {
  pf_methods: string[];
  ts_integrators: string[];
}

export interface CaseSummary {
  case_id: string;
  name: string;
  n_bus: number;
  n_branch: number;
  n_sg: number;
  n_ibr: number;
  base_mva: number;
  f_base_hz: number;
}

export interface StudySummary {
  filename: string;
  study_id: string;
  case_dir: string;
  case_id: string;
  pf_method: string;
  integrator: string;
  dt_s: number;
  t_end_s: number;
  method_name: string;
  is_ratio_study: boolean;
  config: Record<string, unknown>;
}

export interface SolverFailureInfo {
  stop_on_failure: boolean;
  first_failed_t_s: number;
  last_accepted_t_s: number;
  requested_t_end_s: number;
  steps_attempted: number;
  steps_accepted: number;
  steps_failed: number;
}

export interface RunSummary {
  run_id: string;
  name: string;
  kind: "trajectory" | "ratio";
  has_traj: boolean;
  has_ratio: boolean;
  method?: string | null;
  integrator?: string | null;
  converged?: boolean | null;
  n_mode_events?: number | null;
  solver_failure?: SolverFailureInfo | null;
}

export interface CatalogPayload {
  solvers: SolverCatalog;
  methods: string[];
  cases: CaseSummary[];
  studies: StudySummary[];
  runs: RunSummary[];
}

export interface BusNode {
  id: number;
  type: "Slack" | "PV" | "PQ";
  v_spec_pu: number;
  angle_deg: number;
  p_gen_pu: number;
  q_gen_pu: number;
  p_load_pu: number;
  q_load_pu: number;
  g_shunt_pu: number;
  b_shunt_pu: number;
  x: number;
  y: number;
}

export interface BranchEdge {
  index: number;
  from: number;
  to: number;
  r_pu: number;
  x_pu: number;
  b_total_pu: number;
  tap_ratio: number;
  shift_deg: number;
  status: number;
  is_transformer: boolean;
}

export interface SgDevice {
  index: number;
  id: string;
  kind: string;
  bus: number;
  online: number;
  mbase_mva: number;
  h_s: number;
  pmax_pu: number;
  has_excitation: boolean;
}

export interface IbrDevice {
  index: number;
  id: string;
  kind: string;
  bus: number;
  initial_mode: string;
  online: number;
  rating_mva: number;
  rating_rule: string;
}

export interface TopologyGraph {
  case_id: string;
  name: string;
  base_mva: number;
  f_base_hz: number;
  v_base_kv: number;
  system_base_mva: number;
  buses: BusNode[];
  branches: BranchEdge[];
  sgs: SgDevice[];
  ibrs: IbrDevice[];
  view_box: { width: number; height: number };
}

export interface ScheduledEventItem {
  t_s: number;
  kind:
    | "sg_trip"
    | "sg_close"
    | "ibr_trip"
    | "load_scale"
    | "bus_load_restore"
    | "branch_open"
    | "branch_close"
    | "bus_fault"
    | "fault_clear";
  device_index?: number;
  device_id?: string;
  bus_ext?: number;
  branch_index?: number;
  from_ext?: number;
  to_ext?: number;
  r_pu?: number;
  x_pu?: number;
  load_scale?: number;
}

export interface CustomCaseSpec {
  case_id: string;
  name: string;
  source_case_id?: string;
  base_mva: number;
  f_base_hz: number;
  v_base_kv: number;
  buses: Array<{
    id: number;
    type: "Slack" | "PV" | "PQ";
    v_spec_pu: number;
    angle_deg: number;
    p_gen_pu: number;
    q_gen_pu: number;
    p_load_pu: number;
    q_load_pu: number;
    g_shunt_pu: number;
    b_shunt_pu: number;
  }>;
  branches: Array<{
    index?: number;
    from: number;
    to: number;
    r_pu: number;
    x_pu: number;
    b_total_pu: number;
    tap_ratio: number;
    shift_deg: number;
    status: number;
    is_transformer?: boolean;
  }>;
  sgs: Array<{
    id: string;
    kind: string;
    bus: number;
    online: number;
    mbase_mva: number;
    h_s: number;
    pmax_pu: number;
    has_excitation: boolean;
  }>;
  ibrs: Array<{
    id: string;
    kind: string;
    bus: number;
    initial_mode: string;
    online: number;
    rating_mva: number;
  }>;
}

export interface PfSolverRow {
  method: string;
  converged: boolean;
  iterations: number;
  max_mismatch: number | null;
  runtime_ms: number;
  max_dv_vs_nr?: number | null;
  error?: string;
  v_mag: number[];
  v_ang_deg: number[];
}

export interface ModeInterval {
  ibr_id: string;
  start_t: number;
  end_t: number;
  mode: number;
}

export interface ModeEventRecord {
  t: number;
  device: number;
  from: number;
  to: number;
  committed: number;
  policy: string;
  evidence: string;
  reason: string;
  reference_owner: number;
  kcl_max_g?: number;
  continuity?: { jump: number; tol: number };
  severity?: {
    S_i: number;
    Jv: number;
    Jf: number;
    Jrocof: number;
    Jrocov: number;
    f_coi: number;
    f_local: number;
  };
}

export interface GuardStage2Info {
  any_reclosed: boolean;
  last_reclose_t_s: number;
  events: Array<{
    t_s: number;
    sg_index: number;
    permitted: boolean;
    dV_pu: number;
    df_hz: number;
    dtheta_deg: number;
    status: string;
  }>;
}

export interface Kundur6RecoveryInfo {
  q_return_s: number;
  sg_return_s: number;
  q_start_t: number;
  q_done_t: number;
  q_done: boolean;
  sg_start_t: number;
  sg_done_t: number;
  sg_done: boolean;
  final_t_s: number;
}

export interface ConverterRatingEntry {
  id: string;
  bus: number;
  rating_MVA: number;
  P0_pu: number;
  Q0_pu: number;
  kappa: number;
}

export interface RunMetadata {
  run_id: string;
  n_samples: number;
  t_min: number;
  t_max: number;
  system_base_mva: number;
  f_base_hz: number;
  sg_ids: string[];
  ibr_ids: string[];
  bus_ids: number[];
  available_columns: string[];
  mode_intervals: ModeInterval[];
  mode_events: {
    format?: string;
    method?: string;
    integrator?: string;
    pf_method?: string;
    converged?: boolean;
    reference_owner?: number;
    n_events?: number;
    events?: ModeEventRecord[];
  };
  guard_stage2?: GuardStage2Info | null;
  kundur6_recovery?: Kundur6RecoveryInfo | null;
  solver_failure?: SolverFailureInfo | null;
  converter_rating?: {
    system_base_MVA: number;
    converters: ConverterRatingEntry[];
  };
  study_config?: Record<string, unknown> | null;
  severity_source?: "exact" | "reconstructed" | "none";
}

export interface BinarySeriesItem {
  column: string;
  t: Float64Array;
  y: Float64Array;
}

export interface TrajectoryBinaryResult {
  run_id: string;
  slot: string;
  t_min: number;
  t_max: number;
  series: Record<string, BinarySeriesItem>;
}

export interface RatioPoint {
  label: string;
  rho_gfm_pct: number;
  k_z: number;
  m1_valid: boolean;
  m1_passed: boolean;
  zeta_min_pct: number;
  scr_min_gfl: number;
  m2_converged: boolean;
  m2_passed: boolean;
  dtheta_observe_deg: number;
  dtheta_first_swing_deg?: number;
  service_coverage: number;
  v_min_pu: number;
  j_gfm_peak: number;
}

export interface CriticalScrPoint {
  rho_gfm_pct: number;
  found_m1_boundary: boolean;
  m1_crit_k_z: number;
  m1_crit_scr_min: number;
  found_m2_boundary: boolean;
  m2_crit_k_z: number;
  m2_crit_scr_min: number;
}

export interface RatioReport {
  points: RatioPoint[];
  critical_scr: CriticalScrPoint[];
}

export interface LiveSgState {
  index: number;
  id: string;
  bus_ext: number;
  online: number;
  delta_rad: number;
  omega_pu: number;
  p_sys_pu: number;
  q_sys_pu: number;
  p_ref_pu: number;
  external_trim_pu: number;
}

export interface LiveIbrState {
  index: number;
  id: string;
  bus_ext: number;
  mode: number;
  online: number;
  rating_mva: number;
  kappa: number;
  v_mag_pu: number;
  f_local_hz: number;
  p_sys_pu: number;
  q_sys_pu: number;
  p_ref_pu: number;
  q_ref_pu: number;
  scr_local: number;
  severity_index: number;
}

export interface LiveSnapshot {
  t_s: number;
  dt_s: number;
  gra: number;
  ref_owner_ibr: number;
  f_sys_hz: number;
  rocof_hz_s: number;
  v_min_pu: number;
  v_max_pu: number;
  qstop_passing: boolean;
  qstop_fail_mask: number;
  bus_v_mag: number[];
  bus_v_ang_rad: number[];
  sgs: LiveSgState[];
  ibrs: LiveIbrState[];
}

export interface SssaResult {
  valid: boolean;
  passed: boolean;
  zeta_min: number;
  re_max: number;
  f_min_hz: number;
  f_crit_hz: number;
  n_mode: number;
  n_neg: number;
}

export interface BackgroundJob {
  job_id: string;
  kind: "simulation" | "simulation_pair" | "ratio_sweep" | "sssa_sweep" | "optimizer" | "contingency";
  title: string;
  case_id: string;
  status: "running" | "paused" | "completed" | "cancelled" | "failed";
  stage: string;
  pct: number;
  t_s: number;
  t_end_s: number;
  done: number;
  total: number;
  elapsed_s: number;
  eta_s: number | null;
  f_sys_hz?: number | null;
  v_min_pu?: number | null;
  n_gfm?: number | null;
  n_ibr?: number | null;
  cpu_threads: number;
  compare_fixed: boolean;
  primary_method: string;
  created_at: string;
  error?: string | null;
  result?: {
    primary_run_id?: string | null;
    baseline_run_id?: string | null;
    primary_summary?: { converged?: boolean; halted?: boolean; t_s?: number; error?: string | null } | null;
    baseline_summary?: { converged?: boolean; halted?: boolean; t_s?: number; error?: string | null } | null;
    run_id?: string | null;
    report?: unknown;
  };
  latest_sssa?: SssaResult | null;
}

export interface LiveTrackData {
  t: number[];
  f_sys_hz: number[];
  v_min_pu: number[];
  ibr_ids: string[];
  sg_ids: string[];
  ibr_p: Record<string, number[]>;
  ibr_q: Record<string, number[]>;
  ibr_v: Record<string, number[]>;
  ibr_f: Record<string, number[]>;
  ibr_mode: Record<string, number[]>;
  ibr_sev: Record<string, number[]>;
  sg_p: Record<string, number[]>;
  sg_q: Record<string, number[]>;
  sg_f: Record<string, number[]>;
  mode_intervals: ModeInterval[];
  mode_events: Array<{ t: number; ibr_id: string; from: number; to: number }>;
  latest_snapshot: LiveSnapshot | null;
  halted_at_t: number | null;
  converged: boolean | null;
}

export interface AppToast {
  id: string;
  kind: "success" | "info" | "warning" | "error";
  title: string;
  message: string;
  href?: string;
  actionLabel?: string;
  createdAt: number;
}

// ================= GridFormLab Pro Types =================

export interface SssaModeStatePf {
  state: string;
  device: string;
  pf: number;
}

export interface SssaModeDevicePf {
  device: string;
  pf: number;
}

export interface SssaModeShapeEntry {
  device: string;
  state: string;
  magnitude: number;
  angle_deg: number;
}

export interface SssaModalMode {
  id: number;
  sigma: number;
  omega: number;
  f_hz: number;
  zeta_pct: number;
  is_oscillatory: boolean;
  is_upper_conj: boolean;
  is_lower_conj: boolean;
  dominant_device: string;
  dominant_state: string;
  top_states: SssaModeStatePf[];
  top_devices: SssaModeDevicePf[];
  mode_shape: SssaModeShapeEntry[];
}

export interface SssaModalReport {
  valid: boolean;
  case_id: string;
  k_z: number;
  gfm_indices: number[];
  trip_sg_index?: number | null;
  f_base_hz?: number;
  df_equil_hz?: number;
  f_equil_hz?: number;
  equil_max_residual?: number;
  ibr_ids?: string[];
  sg_ids?: string[];
  nx_total?: number;
  nx_active?: number;
  n_modes?: number;
  n_unstable?: number;
  n_poorly_damped?: number;
  zeta_min_pct?: number;
  re_max?: number;
  passed?: boolean;
  zeta_target_pct?: number;
  critical_mode?: SssaModalMode | null;
  modes: SssaModalMode[];
  error?: string;
}

export interface RootLocusStep {
  idx: number;
  param_val: number;
  label: string;
  k_z: number;
  gfm_indices: number[];
  valid: boolean;
  passed: boolean;
  zeta_min_pct?: number | null;
  re_max?: number | null;
  n_unstable: number;
  critical_mode?: SssaModalMode | null;
  modes: Array<{
    sigma: number;
    omega: number;
    f_hz: number;
    zeta_pct: number;
    dominant_device: string;
    dominant_state: string;
  }>;
  error?: string | null;
}

export interface RootLocusReport {
  case_id: string;
  sweep_param: string;
  zeta_target_pct?: number;
  elapsed_s?: number;
  steps: RootLocusStep[];
}

export interface OptimizerParamSpec {
  key: string;
  group: "policy" | "converter";
  label: string;
  unit: string;
  min: number;
  max: number;
  default: number;
}

export interface PendingSimOverride {
  sourceLabel: string;
  case_id: string;
  method?: Record<string, unknown>;
  params?: Record<string, number>;
  events?: ScheduledEventItem[];
  t_end_s?: number;
  dt_s?: number;
}

export interface TrialWaveformTrace {
  t: number[];
  f_sys_hz: number[];
  v_min_pu: number[];
  gfm_mva: number[];
}

export interface OptimizerTrial {
  trial_id: number;
  params: Record<string, number>;
  converged: boolean;
  feasible: boolean;
  cv: number;
  gfm_duty_mvas: number;
  peak_df_hz: number;
  v_min_pu: number;
  i_peak_pu: number;
  t_recover_s: number;
  n_switches: number;
  zeta_min_pct?: number | null;
  severity_score: number;
  objective_single: number;
  trace?: TrialWaveformTrace | null;
  sim_override?: {
    case_id: string;
    method: Record<string, unknown>;
    params: Record<string, number>;
    events: ScheduledEventItem[];
    t_end_s: number;
    dt_s: number;
  };
}

export interface BuiltinAutoTunePreset {
  id: string;
  name: string;
  badge: string;
  description: string;
  builtin: true;
  objective_weights: { severity: number; duty: number };
}

export interface CustomConfigPreset {
  id: string;
  name: string;
  description: string;
  created_at: string;
  builtin: false;
  config: {
    algorithm?: "nsga2" | "cmaes" | "bo";
    param_keys?: string[];
    bounds?: Record<string, [number, number]>;
    pop_size?: number;
    n_generations?: number;
    t_end_s?: number;
    dt_s?: number;
    check_sssa?: boolean;
    objective_weights?: { severity: number; duty: number };
    constraints?: { i_max_pu: number; v_min_pu: number; zeta_min_pct: number };
  };
}

export interface SavedTunedProfile {
  id: string;
  name: string;
  case_id: string;
  algorithm: string;
  created_at: string;
  params: Record<string, number>;
  metrics: {
    gfm_duty_mvas?: number | null;
    peak_df_hz?: number | null;
    v_min_pu?: number | null;
    i_peak_pu?: number | null;
    severity_score?: number | null;
    feasible?: boolean | null;
  };
  baseline_metrics?: {
    gfm_duty_mvas?: number | null;
    peak_df_hz?: number | null;
    v_min_pu?: number | null;
    severity_score?: number | null;
  } | null;
  sim_override?: OptimizerTrial["sim_override"];
  exported_study?: string | null;
}

export interface OptimizerPresetsPayload {
  builtin: BuiltinAutoTunePreset[];
  custom_configs: CustomConfigPreset[];
  saved_profiles: SavedTunedProfile[];
}

export interface OptimizerConvergencePoint {
  gen: number;
  evals: number;
  best_obj: number;
  best_severity: number;
  best_duty: number;
  best_cv: number;
  feasible: boolean;
}

export interface OptimizerReport {
  case_id: string;
  f_base_hz?: number;
  preset_id?: string | null;
  preset_name?: string | null;
  algorithm: "nsga2" | "cmaes" | "bo";
  param_keys: string[];
  bounds: Record<string, [number, number]>;
  constraints: { i_max_pu: number; v_min_pu: number; zeta_min_pct: number };
  objective_weights?: { severity: number; duty: number };
  generation: number;
  n_generations: number;
  n_evals: number;
  n_feasible: number;
  n_workers: number;
  elapsed_s: number;
  baseline: OptimizerTrial;
  best: OptimizerTrial;
  pareto_front: OptimizerTrial[];
  convergence: OptimizerConvergencePoint[];
  trials: OptimizerTrial[];
}

export interface ContingencyItem {
  id: string;
  kind: "sg_trip" | "line_outage" | "bus_cct";
  label: string;
  bus_ext?: number | null;
  branch_index?: number | null;
  from_ext?: number | null;
  to_ext?: number | null;
  device_index?: number | null;
  adaptive_status: "PASS" | "MARGINAL" | "FAIL" | "CANCELLED";
  fixed_status: string;
  adaptive_survived?: boolean;
  fixed_survived?: boolean | null;
  adaptive_v_min_pu?: number | null;
  fixed_v_min_pu?: number | null;
  adaptive_max_df_hz?: number | null;
  fixed_max_df_hz?: number | null;
  adaptive_max_gfm?: number;
  cct_adaptive_s?: number | null;
  cct_fixed_s?: number | null;
  risk_score: number;
  sim_events: ScheduledEventItem[];
}

export interface ContingencyReport {
  case_id: string;
  compare_fixed: boolean;
  elapsed_s: number;
  n_workers: number;
  summary: {
    total_contingencies: number;
    adaptive_pass: number;
    adaptive_fail: number;
    adaptive_survival_pct: number;
    fixed_pass?: number | null;
    fixed_fail?: number | null;
    fixed_survival_pct?: number | null;
    avg_cct_adaptive_s?: number | null;
    avg_cct_fixed_s?: number | null;
    worst_case?: ContingencyItem | null;
    n_skipped_islanding: number;
  };
  items: ContingencyItem[];
  bus_risk_map: Record<string, number>;
  branch_risk_map: Record<string, number>;
}
