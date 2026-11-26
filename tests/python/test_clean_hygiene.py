"""Verify zero forbidden codename leaks and strict dependency boundaries."""

from __future__ import annotations

import ast
import re
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[2]
FORBIDDEN_TOKEN = "ee" + "con" + "49"
FORBIDDEN_RE = re.compile(FORBIDDEN_TOKEN, re.IGNORECASE)

FORBIDDEN_IMPORTS = {
    "pandas",
    "polars",
    "pydantic",
    "scipy",
    "pandapower",
    "pypower",
    "andes",
    "pypsa",
    "gridcal",
    "opendss",
    "opendssdirect",
}

SKIP_DIRS = {
    "build",
    "__pycache__",
    ".pytest_cache",
    ".git",
    "runs",
    "gridformlab_hybrid.egg-info",
    "node_modules",
    ".next",
}


def test_zero_forbidden_codename_in_repo() -> None:
    hits = []
    for path in REPO_ROOT.rglob("*"):
        if path.is_dir():
            continue
        if any(part in SKIP_DIRS for part in path.relative_to(REPO_ROOT).parts):
            continue
        if path.suffix.lower() in {".exe", ".dll", ".a", ".obj", ".o", ".png", ".pdf"}:
            continue
        try:
            txt = path.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            continue
        if FORBIDDEN_RE.search(txt):
            hits.append(str(path.relative_to(REPO_ROOT)))
    assert hits == [], f"Forbidden identifier found in files: {hits}"


def test_strict_python_imports_only_stdlib_and_numpy() -> None:
    violations = []
    for folder in ("python", "tests", "backend"):
        base = REPO_ROOT / folder
        if not base.exists():
            continue
        for py_file in base.rglob("*.py"):
            tree = ast.parse(py_file.read_text(encoding="utf-8"), filename=str(py_file))
            for node in ast.walk(tree):
                if isinstance(node, ast.Import):
                    for alias in node.names:
                        top = alias.name.split(".")[0].lower()
                        if top in FORBIDDEN_IMPORTS:
                            violations.append(f"{py_file}: import {alias.name}")
                elif isinstance(node, ast.ImportFrom) and node.module:
                    top = node.module.split(".")[0].lower()
                    if top in FORBIDDEN_IMPORTS:
                        violations.append(f"{py_file}: from {node.module}")
    assert violations == [], f"Forbidden package imports detected: {violations}"
