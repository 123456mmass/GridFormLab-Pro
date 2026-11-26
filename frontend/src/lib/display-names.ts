/** Polished human-readable engineering display names (no raw snake_case exposed in primary UI). */

const CASE_TITLES: Record<string, string> = {
  ieee9_hybrid: "WSCC 9-Bus Hybrid (2 SG + 1 IBR)",
  ieee14_1sg4ibr: "IEEE 14-Bus Hybrid (1 SG + 4 IBR)",
  ne39_5sg5ibr: "New England 39-Bus (5 SG + 5 IBR)",
  ne39_1sg9ibr: "New England 39-Bus (1 SG + 9 IBR)",
  ieee118_hybrid: "IEEE 118-Bus 3-Area Hybrid (15 SG + 15 IBR · PSS/LVRT)",
};

export function caseDisplayName(caseId: string, fallbackName?: string): string {
  if (CASE_TITLES[caseId]) return CASE_TITLES[caseId];
  if (fallbackName && fallbackName.trim() && fallbackName !== caseId) return fallbackName;
  return caseId.replace(/_/g, " ").replace(/\b\w/g, (c) => c.toUpperCase());
}

export function deviceKindLabel(kind: string): string {
  switch (kind) {
    case "sg_kundur6":
      return "Synchronous Generator (6th-Order)";
    case "sg_classical":
      return "Classical Synchronous Generator";
    case "ibr_dual":
      return "Dual-Mode Inverter (GFL/GFM)";
    default:
      return kind.replace(/_/g, " ");
  }
}

export function pfMethodLabel(method: string): string {
  switch (method) {
    case "newton_raphson":
      return "Newton-Raphson (Full AC)";
    case "damped_newton":
      return "Damped Newton-Raphson (Backtracking)";
    case "gauss_seidel":
      return "Gauss-Seidel (Accelerated)";
    case "fast_decoupled_xb":
      return "Fast Decoupled (XB)";
    case "fast_decoupled_bx":
      return "Fast Decoupled (BX)";
    case "dc_power_flow":
      return "DC Power Flow (Linearized)";
    default:
      return method.replace(/_/g, " ");
  }
}

export function tsIntegratorLabel(integrator: string): string {
  switch (integrator) {
    case "trapezoidal":
      return "Trapezoidal Rule (Implicit, A-Stable)";
    case "trbdf2":
      return "TR-BDF2 Composite (L-Stable)";
    case "backward_euler":
      return "Backward Euler (1st-Order L-Stable)";
    case "bdf2":
      return "BDF-2 (2nd-Order Gear)";
    case "implicit_midpoint":
      return "Implicit Midpoint (Symplectic)";
    case "adaptive_trapezoidal":
      return "Adaptive Trapezoidal (Variable Step)";
    default:
      return integrator.replace(/_/g, " ");
  }
}

export function controlMethodLabel(method: string): string {
  switch (method) {
    case "adaptive_restoration":
      return "Adaptive GFL/GFM Restoration";
    case "fixed":
      return "Fixed Operating Mode";
    case "instant":
      return "Instantaneous Mode Switch";
    case "external":
      return "Manual Interactive Control (Step-API)";
    default:
      return method.replace(/_/g, " ");
  }
}

export function eventKindLabel(kind: string): string {
  switch (kind) {
    case "sg_trip":
      return "Trip Synchronous Generator";
    case "sg_close":
      return "Reclose Synchronous Generator";
    case "ibr_trip":
      return "Trip Dual-Mode Inverter (IBR)";
    case "load_scale":
      return "Load Step Change";
    case "bus_load_restore":
      return "Restore Nominal Loads (1.0×)";
    case "branch_open":
      return "Trip Transmission Line";
    case "branch_close":
      return "Reclose Transmission Line";
    case "bus_fault":
      return "3-Phase Short-Circuit Fault";
    case "fault_clear":
      return "Clear Short-Circuit Fault";
    default:
      return kind.replace(/_/g, " ");
  }
}
