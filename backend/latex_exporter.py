"""Publication-grade IEEE booktabs LaTeX table generator for simulation, SSSA, optimizer, and contingency results."""

from __future__ import annotations

from typing import Any, Dict, List


def _esc(text: Any) -> str:
    s = str(text)
    for ch, rep in (("\\", "\\textbackslash{}"), ("_", "\\_"), ("%", "\\%"), ("&", "\\&"), ("#", "\\#")):
        s = s.replace(ch, rep)
    return s


def _fmt(v: Any, digits: int = 3, fallback: str = "--") -> str:
    if v is None:
        return fallback
    try:
        fv = float(v)
        if fv != fv:
            return fallback
        return f"{fv:.{digits}f}"
    except (TypeError, ValueError):
        return fallback


def generate_latex_table(kind: str, payload: Dict[str, Any]) -> str:
    """Return a ready-to-compile IEEE Transactions double/single-column booktabs LaTeX table."""
    if kind == "simulation":
        case_name = _esc(payload.get("case_name", payload.get("case_id", "Hybrid System")))
        rows: List[Dict[str, Any]] = list(payload.get("rows") or [])
        lines = [
            "\\begin{table}[!t]",
            "\\centering",
            f"\\caption{{Time-Domain Performance Comparison on {case_name}}}",
            "\\label{tab:td_compare}",
            "\\begin{tabular}{lccccc}",
            "\\toprule",
            "Control Method & $t_{\\text{end}}$ (s) & $V_{\\min}$ (pu) & $|\\Delta f|_{\\max}$ (Hz) & GFM Duty (MVA$\\cdot$s) & Status \\\\",
            "\\midrule",
        ]
        for r in rows:
            lines.append(
                f"{_esc(r.get('label', 'Method'))} & {_fmt(r.get('t_end_s'), 3)} & {_fmt(r.get('v_min_pu'), 4)} "
                f"& {_fmt(r.get('max_df_hz'), 3)} & {_fmt(r.get('gfm_duty_mvas'), 1)} & {_esc(r.get('status', 'OK'))} \\\\"
            )
        lines += ["\\bottomrule", "\\end{tabular}", "\\end{table}"]
        return "\n".join(lines)

    if kind == "sssa":
        case_name = _esc(payload.get("case_id", "Hybrid System"))
        modes: List[Dict[str, Any]] = list(payload.get("modes") or [])[:10]
        lines = [
            "\\begin{table}[!t]",
            "\\centering",
            f"\\caption{{Critical Small-Signal Modes and Dominant Participation Factors ({case_name})}}",
            "\\label{tab:sssa_modes}",
            "\\begin{tabular}{cccccl}",
            "\\toprule",
            "Mode & $\\sigma$ (1/s) & $f_{\\text{osc}}$ (Hz) & $\\zeta$ (\\%) & Dom. Device & Top State (PF) \\\\",
            "\\midrule",
        ]
        for idx, m in enumerate(modes, 1):
            top_s = (m.get("top_states") or [{}])[0]
            st_lbl = f"{_esc(top_s.get('state', '--'))} ({_fmt(top_s.get('pf', 0.0) * 100.0, 1)}\\%)" if top_s else "--"
            lines.append(
                f"{idx} & {_fmt(m.get('sigma'), 4)} & {_fmt(m.get('f_hz'), 3)} & {_fmt(m.get('zeta_pct'), 2)} "
                f"& {_esc(m.get('dominant_device', '--'))} & {st_lbl} \\\\"
            )
        lines += ["\\bottomrule", "\\end{tabular}", "\\end{table}"]
        return "\n".join(lines)

    if kind == "optimizer":
        algo = _esc(payload.get("algorithm", "Optimizer"))
        case_name = _esc(payload.get("case_id", "Hybrid System"))
        base = payload.get("baseline") or {}
        best = payload.get("best") or {}
        lines = [
            "\\begin{table}[!t]",
            "\\centering",
            f"\\caption{{Real-DAE Auto-Tuning Before vs. After ({algo} on {case_name})}}",
            "\\label{tab:opt_compare}",
            "\\begin{tabular}{lccc}",
            "\\toprule",
            "Metric & Baseline & Optimized & Change \\\\",
            "\\midrule",
        ]
        specs = [
            ("GFM Duty (MVA$\\cdot$s)", "gfm_duty_mvas", 1),
            ("Peak $|\\Delta f|$ (Hz)", "peak_df_hz", 4),
            ("Min Voltage $V_{\\min}$ (pu)", "v_min_pu", 4),
            ("Peak IBR Current $I_{\\text{peak}}$ (pu)", "i_peak_pu", 3),
            ("Min Damping $\\zeta_{\\min}$ (\\%)", "zeta_min_pct", 2),
            ("Composite Severity Objective", "severity_score", 4),
        ]
        for label, key, dig in specs:
            bv = base.get(key)
            ov = best.get(key)
            delta = (float(ov) - float(bv)) if (bv is not None and ov is not None) else None
            dstr = f"{delta:+.{dig}f}" if delta is not None else "--"
            lines.append(f"{label} & {_fmt(bv, dig)} & {_fmt(ov, dig)} & {dstr} \\\\")
        lines += ["\\bottomrule", "\\end{tabular}", "\\end{table}"]
        return "\n".join(lines)

    if kind == "contingency":
        case_name = _esc(payload.get("case_id", "Hybrid System"))
        items: List[Dict[str, Any]] = list(payload.get("items") or [])[:15]
        lines = [
            "\\begin{table}[!t]",
            "\\centering",
            f"\\caption{{Automated $N-1$ Contingency and CCT Screening Summary ({case_name})}}",
            "\\label{tab:contingency}",
            "\\begin{tabular}{lccccc}",
            "\\toprule",
            "Contingency & Type & Adap. Status & Fix. Status & Adap. $V_{\\min}$ & CCT (Adap./Fix. s) \\\\",
            "\\midrule",
        ]
        for it in items:
            cct_str = (
                f"{_fmt(it.get('cct_adaptive_s'), 3)} / {_fmt(it.get('cct_fixed_s'), 3)}"
                if it.get("kind") == "bus_cct"
                else "--"
            )
            lines.append(
                f"{_esc(it.get('label', '--'))} & {_esc(it.get('kind', '--'))} & {_esc(it.get('adaptive_status', '--'))} "
                f"& {_esc(it.get('fixed_status', '--'))} & {_fmt(it.get('adaptive_v_min_pu'), 4)} & {cct_str} \\\\"
            )
        lines += ["\\bottomrule", "\\end{tabular}", "\\end{table}"]
        return "\n".join(lines)

    raise ValueError(f"Unsupported LaTeX export kind: {kind}")
