#!/usr/bin/env python3
"""Discover Geode mods under mods/ and generate CI build matrices."""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path
from typing import Any


TARGET_SPECS = {
    "win": [
        {
            "target_name": "Windows",
            "os": "windows-latest",
            "target": "Win64",
            "target_id": "win",
            "build_type": "RelWithDebInfo",
        }
    ],
    "android": [
        {
            "target_name": "Android32",
            "os": "ubuntu-latest",
            "target": "Android32",
            "target_id": "android32",
            "build_type": "Release",
        },
        {
            "target_name": "Android64",
            "os": "ubuntu-latest",
            "target": "Android64",
            "target_id": "android64",
            "build_type": "Release",
        },
    ],
}


def load_all_mods(repo_root: Path) -> list[dict[str, Any]]:
    mods_dir = repo_root / "mods"
    if not mods_dir.is_dir():
        return []

    mods: list[dict[str, Any]] = []
    for entry in sorted(mods_dir.iterdir(), key=lambda p: p.name.lower()):
        if not entry.is_dir() or entry.name.startswith((".", "_")):
            continue
        mod_json_path = entry / "mod.json"
        cmake_path = entry / "CMakeLists.txt"
        if not mod_json_path.is_file() or not cmake_path.is_file():
            continue

        data = json.loads(mod_json_path.read_text(encoding="utf-8"))
        gd = data.get("gd", {})
        targets: list[dict[str, str]] = []

        if isinstance(gd, str):
            targets.extend(TARGET_SPECS["win"])
            targets.extend(TARGET_SPECS["android"])
            gd_label = gd
        elif isinstance(gd, dict):
            if "win" in gd:
                targets.extend(TARGET_SPECS["win"])
            if "android" in gd:
                targets.extend(TARGET_SPECS["android"])
            gd_parts = [f"{k}:{v}" for k, v in gd.items()]
            gd_label = gd.get("win") or gd.get("android") or ", ".join(gd_parts) or "2.2091"
        else:
            gd_label = "2.2091"

        mods.append(
            {
                "slug": entry.name,
                "path": f"mods/{entry.name}",
                "id": data.get("id", entry.name),
                "name": data.get("name", entry.name),
                "version": data.get("version", "v1.0.0"),
                "geode": str(data.get("geode", "6.0.0")).lstrip("v"),
                "gd_label": str(gd_label),
                "targets": targets,
            }
        )
    return mods


def detect_changed_slugs(repo_root: Path, base: str, head: str) -> tuple[bool, set[str]]:
    """Return (build_all, changed_mod_slugs)."""
    if not base or set(base) == {"0"} or not head:
        return True, set()

    proc = subprocess.run(
        ["git", "diff", "--name-only", base, head],
        cwd=repo_root,
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        return True, set()

    changed_files = [line.strip() for line in proc.stdout.splitlines() if line.strip()]
    if not changed_files:
        return False, set()

    trigger_all_paths = {
        ".github/workflows/multi-platform.yml",
        "tools/discover_mods.py",
    }
    if any(p in trigger_all_paths for p in changed_files):
        return True, set()

    slugs: set[str] = set()
    for path in changed_files:
        parts = Path(path).parts
        if len(parts) >= 2 and parts[0] == "mods" and not parts[1].startswith((".", "_")):
            slugs.add(parts[1])
    return False, slugs


def main() -> int:
    parser = argparse.ArgumentParser(description="Discover mods in mods/ for CI builds.")
    parser.add_argument("--repo-root", default=".", help="Path to repository root")
    parser.add_argument("--filter-mod", default="all", help="Mod folder name or 'all'")
    parser.add_argument("--changed-only", action="store_true", help="Only select mods touched between base and head")
    parser.add_argument("--base", default="", help="Base git commit SHA")
    parser.add_argument("--head", default="HEAD", help="Head git commit SHA")
    parser.add_argument("--github-output", action="store_true", help="Write outputs to $GITHUB_OUTPUT")
    args = parser.parse_args()

    repo_root = Path(args.repo_root).resolve()
    all_mods = load_all_mods(repo_root)

    selected_mods = all_mods
    if args.filter_mod and args.filter_mod != "all":
        selected_mods = [m for m in all_mods if m["slug"] == args.filter_mod]
        if not selected_mods:
            available = ", ".join(m["slug"] for m in all_mods) or "(none)"
            print(f"Error: mod '{args.filter_mod}' not found. Available: {available}", file=sys.stderr)
            return 1
    elif args.changed_only:
        build_all, changed_slugs = detect_changed_slugs(repo_root, args.base, args.head)
        if not build_all:
            selected_mods = [m for m in all_mods if m["slug"] in changed_slugs]

    mods_matrix = [
        {k: v for k, v in m.items() if k != "targets"}
        for m in selected_mods
        if m["targets"]
    ]
    jobs_matrix = []
    for m in selected_mods:
        for t in m["targets"]:
            jobs_matrix.append(
                {
                    "slug": m["slug"],
                    "path": m["path"],
                    "id": m["id"],
                    "name": m["name"],
                    "version": m["version"],
                    "geode": m["geode"],
                    "gd_label": m["gd_label"],
                    **t,
                }
            )

    has_mods = "true" if jobs_matrix else "false"
    payload = {
        "has_mods": has_mods,
        "mods": mods_matrix,
        "jobs": jobs_matrix,
    }

    if args.github_output:
        gh_out = os.environ.get("GITHUB_OUTPUT")
        if not gh_out:
            print("GITHUB_OUTPUT is not set", file=sys.stderr)
            return 1
        with open(gh_out, "a", encoding="utf-8") as f:
            f.write(f"has_mods={has_mods}\n")
            f.write(f"mods={json.dumps(mods_matrix, separators=(',', ':'))}\n")
            f.write(f"jobs={json.dumps(jobs_matrix, separators=(',', ':'))}\n")
    else:
        print(json.dumps(payload, indent=2))

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
