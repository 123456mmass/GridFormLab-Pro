"""CLI entrypoint `gfl-hybrid` wrapping C ABI + Python utilities."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
from typing import List, Optional

from gfl_hybrid.analysis.gfm_gfl_ratio import run_ratio_study
from gfl_hybrid.importers import import_all_legacy_cases
from gfl_hybrid.parity import compare_mode_events
from gfl_hybrid.session import list_methods, list_solvers, run_study, solve_pf


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(prog="gfl-hybrid", description="GridFormLab-Hybrid CLI")
    sub = parser.add_subparsers(dest="cmd", required=True)

    sub.add_parser("list-solvers")
    sub.add_parser("list-methods")

    p_pf = sub.add_parser("pf")
    p_pf.add_argument("network_json")
    p_pf.add_argument("--method", default="newton_raphson")
    p_pf.add_argument("--tol", type=float, default=1e-12)

    p_run = sub.add_parser("run")
    p_run.add_argument("case_dir")
    p_run.add_argument("study_json")
    p_run.add_argument("--out-dir", default="")

    p_ratio = sub.add_parser("gfm-ratio")
    p_ratio.add_argument("case_dir")
    p_ratio.add_argument("study_json")
    p_ratio.add_argument("--out-dir", default="")

    p_imp = sub.add_parser("import-legacy-cases")
    p_imp.add_argument("legacy_root")
    p_imp.add_argument("target_cases_root")

    p_par = sub.add_parser("parity")
    p_par.add_argument("actual_mode_events_json")
    p_par.add_argument("expected_mode_events_json")
    p_par.add_argument("--tol-s", type=float, default=0.0005)

    args = parser.parse_args(argv)
    if args.cmd == "list-solvers":
        print(json.dumps(list_solvers(), indent=2))
        return 0
    if args.cmd == "list-methods":
        print(json.dumps(list_methods(), indent=2))
        return 0
    if args.cmd == "pf":
        res = solve_pf(args.network_json, method=args.method, tol=args.tol)
        print(
            json.dumps(
                {
                    "converged": res["converged"],
                    "iterations": res["iterations"],
                    "max_mismatch": res["max_mismatch"],
                },
                indent=2,
            )
        )
        return 0 if res["converged"] else 2
    if args.cmd == "run":
        out = run_study(args.case_dir, args.study_json, args.out_dir)
        print(json.dumps(out, indent=2))
        return 0 if out["return_code"] == 0 else 2
    if args.cmd == "gfm-ratio":
        rep = run_ratio_study(args.case_dir, args.study_json, args.out_dir)
        print(json.dumps(rep, indent=2))
        return 0
    if args.cmd == "import-legacy-cases":
        dirs = import_all_legacy_cases(Path(args.legacy_root), Path(args.target_cases_root))
        print(json.dumps([str(p) for p in dirs], indent=2))
        return 0
    if args.cmd == "parity":
        res = compare_mode_events(
            args.actual_mode_events_json,
            args.expected_mode_events_json,
            t_tol_s=args.tol_s,
        )
        print(json.dumps(res.__dict__, indent=2))
        return 0 if res.matched else 2
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
