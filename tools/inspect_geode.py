#!/usr/bin/env python3
"""Inspect a .geode package or compiled .dll/.so mod binary to assist with porting to GD 2.2091 / Geode v6."""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from collections import defaultdict
from pathlib import Path
from typing import Any


GD_CLASS_HINT_RE = re.compile(
    r"\b((?:GJ|CC|FMOD|FLAlert|Game|Play|Level|Menu|Pause|Editor|Player|Profile|Account|"
    r"Info|More|Creator|Secret|Shop|Gauntlet|MapPack|Daily|Challenge|Achievement|"
    r"Leaderboard|Song|Audio|CustomSong|SetGroup|Setup|ColorSelect|DrawGrid|"
    r"AppDelegate|CCEGLView|CCDirector|CCScheduler|CCKeyboardDispatcher|"
    r"CCTouchDispatcher|CCSprite|CCNode|CCLayer|CCScene)[A-Za-z0-9_]*)::([A-Za-z0-9_~]+)"
)
MODIFY_RE = re.compile(r"Modify<([^,>]+),\s*([^>]+)>")
MSVC_MODIFY_RE = re.compile(r"ModifyDerive@(?:U\?\$([A-Za-z0-9_]+)@[^@]+@@@@|U([A-Za-z0-9_]+)@@)V([A-Za-z0-9_]+)@@")
MSVC_RTTI_CLASS_RE = re.compile(r"\.\?AV([A-Za-z0-9_]+)@@")
STRING_FILTER_RE = re.compile(
    r"(https?://\S+|geode\.[a-z0-9_-]+|[a-z0-9_-]+\.[a-z0-9_-]{2,}|"
    r"resources/[^\s\"']+|\{gd_dir\}[^\s\"']*|[A-Za-z0-9_]+Layer|[A-Za-z0-9_]+Delegate)"
)


def run_cmd(cmd: list[str]) -> str:
    if not shutil.which(cmd[0]):
        return ""
    proc = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
    return proc.stdout if proc.returncode == 0 else proc.stdout + "\n" + proc.stderr


def demangle_lines(symbols: list[str]) -> list[str]:
    if not symbols:
        return []
    if not shutil.which("c++filt"):
        return symbols
    proc = subprocess.run(
        ["c++filt"],
        input="\n".join(symbols),
        capture_output=True,
        text=True,
        errors="replace",
    )
    if proc.returncode != 0:
        return symbols
    return proc.stdout.splitlines()


def extract_elf_symbols(binary_path: Path) -> list[str]:
    raw_syms: list[str] = []
    for cmd in (
        ["nm", "-D", "--defined-only", str(binary_path)],
        ["nm", "--defined-only", str(binary_path)],
        ["readelf", "-W", "-s", str(binary_path)],
    ):
        out = run_cmd(cmd)
        if not out:
            continue
        for line in out.splitlines():
            parts = line.strip().split()
            if not parts:
                continue
            cand = parts[-1]
            if cand.startswith("_Z"):
                raw_syms.append(cand)
        if raw_syms:
            break

    # Also grab dynamic undefined imports (shows GD/Cocos/Geode symbols referenced)
    dyn_out = run_cmd(["nm", "-D", "-u", str(binary_path)])
    for line in dyn_out.splitlines():
        parts = line.strip().split()
        if parts and parts[-1].startswith("_Z"):
            raw_syms.append(parts[-1])

    deduped = list(dict.fromkeys(raw_syms))
    return demangle_lines(deduped)


def extract_pe_symbols_and_imports(binary_path: Path) -> tuple[list[str], list[str]]:
    out = run_cmd(["objdump", "-p", str(binary_path)])
    dll_imports: list[str] = []
    mangled_syms: list[str] = []
    for line in out.splitlines():
        s = line.strip()
        if s.startswith("DLL Name:"):
            dll_imports.append(s.split(":", 1)[1].strip())
        elif s.startswith("_Z") or "?" in s:
            for tok in s.split():
                if tok.startswith("_Z"):
                    mangled_syms.append(tok)
    demangled = demangle_lines(list(dict.fromkeys(mangled_syms)))
    return dll_imports, demangled


def extract_strings(binary_path: Path, min_len: int = 6) -> list[str]:
    out = run_cmd(["strings", "-n", str(min_len), str(binary_path)])
    if not out:
        # Pure-Python fallback if strings isn't installed
        data = binary_path.read_bytes()
        out = "\n".join(
            m.decode("ascii", errors="ignore")
            for m in re.findall(rb"[\x20-\x7e]{%d,}" % min_len, data)
        )
    return out.splitlines()


def load_bindings(bindings_dir: Path) -> dict[str, set[str]]:
    methods_by_class: dict[str, set[str]] = defaultdict(set)
    if not bindings_dir.is_dir():
        return methods_by_class
    class_re = re.compile(r"^\s*class\s+([A-Za-z0-9_]+)")
    method_re = re.compile(r"^\s*(?:static\s+|virtual\s+|inline\s+|const\s+)*[A-Za-z0-9_:<>*&,\s]+\s+([A-Za-z0-9_~]+)\s*\(")
    for bro in bindings_dir.rglob("*.bro"):
        current_cls = None
        for line in bro.read_text(encoding="utf-8", errors="replace").splitlines():
            cm = class_re.match(line)
            if cm:
                current_cls = cm.group(1)
                continue
            if line.strip() == "}":
                current_cls = None
                continue
            if current_cls:
                mm = method_re.match(line)
                if mm:
                    methods_by_class[current_cls].add(mm.group(1))
    return methods_by_class


def analyze_binary(binary_path: Path, bindings: dict[str, set[str]]) -> dict[str, Any]:
    suffix = binary_path.suffix.lower()
    imports: list[str] = []
    demangled: list[str] = []

    if suffix == ".so":
        demangled = extract_elf_symbols(binary_path)
    elif suffix == ".dll":
        imports, demangled = extract_pe_symbols_and_imports(binary_path)
    else:
        demangled = extract_elf_symbols(binary_path)

    all_strings = extract_strings(binary_path)
    combined_text = demangled + all_strings

    hooks: dict[str, set[str]] = defaultdict(set)
    modify_pairs: set[tuple[str, str]] = set()
    rtti_classes: set[str] = set()
    mod_ids: set[str] = set()
    urls: set[str] = set()
    resource_refs: set[str] = set()

    for line in combined_text:
        for mm in MODIFY_RE.finditer(line):
            modify_pairs.add((mm.group(1).strip(), mm.group(2).strip()))
        for mv in MSVC_MODIFY_RE.finditer(line):
            derived = (mv.group(1) or mv.group(2) or "Hook").strip()
            base = mv.group(3).strip()
            modify_pairs.add((derived, base))
        for rc in MSVC_RTTI_CLASS_RE.finditer(line):
            cname = rc.group(1)
            if not cname.startswith(("type_info", "bad_", "exception", "runtime_error", "logic_error")):
                rtti_classes.add(cname)
        for gm in GD_CLASS_HINT_RE.finditer(line):
            cls, meth = gm.group(1), gm.group(2)
            hooks[cls].add(meth)
        for sm in STRING_FILTER_RE.finditer(line):
            val = sm.group(1)
            if val.startswith(("http://", "https://")):
                urls.add(val)
            elif val.startswith(("resources/", "{gd_dir}")):
                resource_refs.add(val)
            elif "." in val and "/" not in val and not val.endswith((".png", ".mp3", ".ogg", ".dll", ".so", ".json")):
                if re.match(r"^[a-z0-9_-]+\.[a-z0-9_-]{2,}$", val):
                    mod_ids.add(val)

    missing_in_bindings: list[str] = []
    if bindings:
        for cls, meths in sorted(hooks.items()):
            if cls in bindings:
                for m in sorted(meths):
                    if m not in bindings[cls] and not m.startswith(("on", "~", "operator")):
                        missing_in_bindings.append(f"{cls}::{m}")

    return {
        "file": binary_path.name,
        "size_bytes": binary_path.stat().st_size,
        "pe_dll_imports": sorted(set(imports)),
        "demangled_symbol_count": len(demangled),
        "modify_classes": sorted(f"{a} -> {b}" for a, b in modify_pairs),
        "rtti_classes": sorted(rtti_classes)[:60],
        "gd_cocos_refs": {k: sorted(v) for k, v in sorted(hooks.items())},
        "binding_warnings": missing_in_bindings[:80],
        "detected_mod_ids": sorted(mod_ids)[:40],
        "urls": sorted(urls)[:30],
        "resource_refs": sorted(resource_refs)[:50],
    }


def inspect_archive(geode_path: Path, bindings: dict[str, set[str]], extract_dir: Path | None) -> dict[str, Any]:
    with zipfile.ZipFile(geode_path, "r") as zf:
        entries = zf.namelist()
        mod_json = {}
        if "mod.json" in entries:
            mod_json = json.loads(zf.read("mod.json").decode("utf-8", errors="replace"))

        binary_names = [n for n in entries if n.lower().endswith((".dll", ".so", ".dylib"))]
        binaries_report = []

        with tempfile.TemporaryDirectory() as tmpdir:
            target_dir = extract_dir if extract_dir else Path(tmpdir)
            target_dir.mkdir(parents=True, exist_ok=True)
            if extract_dir:
                zf.extractall(target_dir)
            for bname in binary_names:
                out_path = target_dir / bname
                if not extract_dir:
                    out_path.parent.mkdir(parents=True, exist_ok=True)
                    out_path.write_bytes(zf.read(bname))
                binaries_report.append(analyze_binary(out_path, bindings))

        return {
            "package": str(geode_path),
            "mod_json": mod_json,
            "entry_count": len(entries),
            "entries": sorted(entries),
            "binaries": binaries_report,
        }


def render_markdown(report: dict[str, Any]) -> str:
    lines: list[str] = []
    mj = report.get("mod_json", {})
    if mj:
        lines.append(f"# Geode Package Inspection: `{mj.get('name', '?')}` (`{mj.get('id', '?')}`)")
        lines.append("")
        lines.append(f"- **Version:** `{mj.get('version', '?')}`")
        lines.append(f"- **Geode SDK:** `{mj.get('geode', '?')}`")
        lines.append(f"- **GD Target:** `{json.dumps(mj.get('gd', '?'))}`")
        lines.append(f"- **Developer:** `{mj.get('developer', '?')}`")
        deps = mj.get("dependencies", {})
        if deps:
            lines.append(f"- **Dependencies:** `{json.dumps(deps)}`")
        settings = mj.get("settings", {})
        if settings:
            lines.append(f"- **Settings keys ({len(settings)}):** `{', '.join(settings.keys())}`")
        resources = mj.get("resources", {})
        if resources:
            lines.append(f"- **Resources:** `{json.dumps(resources)}`")
        lines.append("")

    for b in report.get("binaries", []):
        lines.append(f"## Binary: `{b['file']}` ({b['size_bytes']:,} bytes)")
        lines.append(f"- Demangled C++ symbols found: `{b['demangled_symbol_count']}`")
        if b["pe_dll_imports"]:
            lines.append(f"- PE DLL imports: `{', '.join(b['pe_dll_imports'])}`")
        if b["modify_classes"]:
            lines.append("- `$modify` classes:")
            for mc in b["modify_classes"][:50]:
                lines.append(f"  - `{mc}`")
        if b.get("rtti_classes"):
            lines.append(f"- Mod C++ classes (RTTI, {len(b['rtti_classes'])} shown):")
            lines.append("  " + ", ".join(f"`{c}`" for c in b["rtti_classes"][:40]))
        if b["gd_cocos_refs"]:
            lines.append("- GD / Cocos2d class::method references:")
            for cls, meths in list(b["gd_cocos_refs"].items())[:40]:
                lines.append(f"  - `{cls}`: {', '.join(f'`{m}`' for m in meths[:15])}")
        if b["binding_warnings"]:
            lines.append("- Methods not directly matched in `--bindings-dir`:")
            for w in b["binding_warnings"][:30]:
                lines.append(f"  - `{w}`")
        if b["urls"]:
            lines.append("- URLs:")
            for u in b["urls"]:
                lines.append(f"  - `{u}`")
        lines.append("")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description="Inspect a .geode package or .dll/.so binary.")
    parser.add_argument("target", help="Path to .geode archive or .dll/.so binary")
    parser.add_argument("--bindings-dir", default="", help="Optional path to bindings/<version>/ directory for hook checking")
    parser.add_argument("--extract-dir", default="", help="Optional directory to extract .geode contents into")
    parser.add_argument("--json", action="store_true", help="Print JSON output instead of Markdown")
    parser.add_argument("--report", default="", help="Optional path to save Markdown report")
    args = parser.parse_args()

    target = Path(args.target)
    if not target.is_file():
        print(f"Error: file not found: {target}", file=sys.stderr)
        return 1

    bindings = load_bindings(Path(args.bindings_dir)) if args.bindings_dir else {}
    extract_dir = Path(args.extract_dir) if args.extract_dir else None

    if target.suffix.lower() == ".geode" or zipfile.is_zipfile(target):
        report = inspect_archive(target, bindings, extract_dir)
    else:
        report = {
            "package": str(target),
            "mod_json": {},
            "entry_count": 1,
            "entries": [target.name],
            "binaries": [analyze_binary(target, bindings)],
        }

    output = json.dumps(report, indent=2) if args.json else render_markdown(report)
    if args.report:
        Path(args.report).write_text(output + "\n", encoding="utf-8")
    print(output)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
