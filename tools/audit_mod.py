#!/usr/bin/env python3
"""Audit mods under mods/<slug>/ for GD 2.2091 / Geode v6 readiness and resource/build hygiene."""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path


CPP_EXTS = {".cpp", ".cc", ".cxx"}
HEADER_OR_CPP_EXTS = {".cpp", ".cc", ".cxx", ".hpp", ".h", ".hh"}


def audit_one_mod(mod_dir: Path, strict: bool = False) -> tuple[list[str], list[str]]:
    errors: list[str] = []
    warnings: list[str] = []

    mod_json_path = mod_dir / "mod.json"
    cmake_path = mod_dir / "CMakeLists.txt"

    if not mod_json_path.is_file():
        errors.append("Missing mod.json")
        return errors, warnings
    if not cmake_path.is_file():
        errors.append("Missing CMakeLists.txt")
        return errors, warnings

    try:
        data = json.loads(mod_json_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        errors.append(f"Invalid mod.json: {exc}")
        return errors, warnings

    for req in ("id", "name", "version", "geode", "gd"):
        if req not in data:
            errors.append(f"mod.json missing required field '{req}'")
    if "developer" not in data and not (
        isinstance(data.get("developers"), list) and len(data["developers"]) > 0
    ):
        errors.append("mod.json missing required field 'developer' or non-empty 'developers'")

    geode_ver = str(data.get("geode", "")).lstrip("v")
    if not geode_ver.startswith("6."):
        warnings.append(f"mod.json geode version is '{data.get('geode')}' (expected 6.x for GD 2.2091)")
    if "-alpha." in geode_ver:
        errors.append(f"mod.json geode version '{data.get('geode')}' uses '-alpha.' which Geode v6 runtime rejects (use '6.0.0' or '-beta.N')")

    gd = data.get("gd")
    if isinstance(gd, str):
        if gd != "2.2091":
            warnings.append(f"mod.json gd version is '{gd}' (expected '2.2091')")
    elif isinstance(gd, dict):
        for plat, ver in gd.items():
            if ver != "2.2091":
                warnings.append(f"mod.json gd.{plat} is '{ver}' (expected '2.2091')")

    cmake_text = cmake_path.read_text(encoding="utf-8", errors="replace")
    has_translations_cmake = (mod_dir / "cmake" / "Translations.cmake").is_file() and "Translations.cmake" in cmake_text

    # Check resources
    resources = data.get("resources", {})
    if isinstance(resources, dict):
        for group in ("sprites", "files", "fonts"):
            items = resources.get(group, [])
            if isinstance(items, list):
                for item in items:
                    if not isinstance(item, str):
                        continue
                    # Glob wildcards or concrete path
                    if "*" in item:
                        if item == "resources/translations/*.json" and has_translations_cmake:
                            continue
                        if not list(mod_dir.glob(item)):
                            errors.append(f"Resource glob '{item}' ({group}) matched no files")
                    elif not (mod_dir / item).exists():
                        errors.append(f"Missing resource '{item}' declared in mod.json ({group})")
        sheets = resources.get("spritesheets", {})
        if isinstance(sheets, dict):
            for sheet_name, patterns in sheets.items():
                if isinstance(patterns, list):
                    for pat in patterns:
                        if "*" in pat:
                            if not list(mod_dir.glob(pat)):
                                errors.append(f"Spritesheet '{sheet_name}' glob '{pat}' matched no files")
                        elif not (mod_dir / pat).exists():
                            errors.append(f"Missing spritesheet file '{pat}' for '{sheet_name}'")

    # Check CMakeLists.txt sources & path hygiene
    if "CMAKE_SOURCE_DIR" in cmake_text:
        errors.append("CMakeLists.txt uses CMAKE_SOURCE_DIR instead of CMAKE_CURRENT_SOURCE_DIR / CMAKE_CURRENT_LIST_DIR")
    if "setup_geode_mod" not in cmake_text:
        errors.append("CMakeLists.txt does not call setup_geode_mod(...)")

    listed_sources = set(re.findall(r"\b([A-Za-z0-9_./-]+\.(?:cpp|cc|cxx))\b", cmake_text))
    for src in sorted(listed_sources):
        if not (mod_dir / src).is_file():
            errors.append(f"CMakeLists.txt references missing source '{src}'")

    src_dir = mod_dir / "src"
    if src_dir.is_dir():
        disk_cpps = {
            p.relative_to(mod_dir).as_posix()
            for p in src_dir.rglob("*")
            if p.is_file() and p.suffix.lower() in CPP_EXTS
        }
        unlisted = sorted(disk_cpps - listed_sources)
        if unlisted and not ("GLOB" in cmake_text or "GLOB_RECURSE" in cmake_text):
            warnings.append(f"Unlisted .cpp files not in CMakeLists.txt: {', '.join(unlisted)}")

    # Check old Geode v5 / non-portable patterns in dependencies and source
    deps = data.get("dependencies", {})
    if isinstance(deps, dict) and "geode.custom-keybinds" in deps:
        warnings.append("mod.json depends on 'geode.custom-keybinds' (Geode v6 uses built-in keybind settings)")

    if src_dir.is_dir():
        for file_path in sorted(src_dir.rglob("*")):
            if not file_path.is_file() or file_path.suffix.lower() not in HEADER_OR_CPP_EXTS:
                continue
            rel = file_path.relative_to(mod_dir).as_posix()
            text = file_path.read_text(encoding="utf-8", errors="replace")
            lines = text.splitlines()

            if "custom-keybinds/" in text:
                warnings.append(f"{rel}: includes old custom-keybinds headers")
            if re.search(r"\bEventListener\s*<", text):
                warnings.append(f"{rel}: uses legacy EventListener<> (check Geode v6 Event::listen)")
            if "getInputNode(" in text or "->defocus(" in text or (
                re.search(r"\bTextInputDelegate\b", text) and "TextInput::create" in text
            ):
                errors.append(f"{rel}: uses removed Geode v5 TextInput API (getInputNode/TextInputDelegate/defocus)")
            if re.search(r"\b(?:std::)?(?:stoi|stol|stoll|stof|stod)\s*\(", text):
                warnings.append(f"{rel}: uses std::stoi/stof/stod (prefer geode::utils::numFromString for Android -fno-exceptions safety)")

            has_win_guard = "GEODE_IS_WINDOWS" in text or "_WIN32" in text
            if ("<windows.h>" in text or "<Windows.h>" in text) and not has_win_guard:
                warnings.append(f"{rel}: includes <windows.h> without GEODE_IS_WINDOWS guard")
            if "platform/win32/" in text and not has_win_guard:
                errors.append(f"{rel}: includes platform/win32/ header without GEODE_IS_WINDOWS guard")
            if "m_closeBtn->m_bSelected" in text:
                errors.append(f"{rel}: accesses m_closeBtn->m_bSelected (use m_closeBtn->isSelected() in Geode v6)")
            if re.search(r"\.value_or\s*\(\s*\{\s*\}\s*\)", text):
                errors.append(f"{rel}: uses .value_or({{}}) (specify explicit default type for C++23 std::optional)")

            for idx, line in enumerate(lines, 1):
                if "Task<" in line and "//" not in line.split("Task<", 1)[0]:
                    warnings.append(f"{rel}:{idx}: references Task<...> (Geode v6 replaced Task with arc::Future)")
                    break

    if strict and warnings:
        errors.extend(f"[strict] {w}" for w in warnings)
        warnings = []

    return errors, warnings


def main() -> int:
    parser = argparse.ArgumentParser(description="Audit mods under mods/ for GD 2.2091 / Geode v6 readiness.")
    parser.add_argument("mod", nargs="?", default="all", help="Mod folder name under mods/ or 'all'")
    parser.add_argument("--repo-root", default=".", help="Repository root")
    parser.add_argument("--strict", action="store_true", help="Treat warnings as errors")
    args = parser.parse_args()

    repo_root = Path(args.repo_root).resolve()
    mods_dir = repo_root / "mods"
    if not mods_dir.is_dir():
        print("No mods/ directory found.", file=sys.stderr)
        return 1

    if args.mod == "all":
        targets = sorted(
            p for p in mods_dir.iterdir()
            if p.is_dir() and not p.name.startswith((".", "_"))
        )
    else:
        target = mods_dir / args.mod
        if not target.is_dir():
            print(f"Mod folder not found: {target}", file=sys.stderr)
            return 1
        targets = [target]

    exit_code = 0
    for mod_dir in targets:
        errors, warnings = audit_one_mod(mod_dir, strict=args.strict)
        print(f"=== {mod_dir.name} ===")
        for w in warnings:
            print(f"  WARN: {w}")
        for e in errors:
            print(f"  ERR : {e}")
        if not warnings and not errors:
            print("  OK  : All checks passed.")
        if errors:
            exit_code = 1

    return exit_code


if __name__ == "__main__":
    raise SystemExit(main())
