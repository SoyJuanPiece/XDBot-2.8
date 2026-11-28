# GD 2.2091 / Geode v6.0.0 Mod Ports

Multi-mod repository for porting and building Geometry Dash **2.2091** mods targeting **Geode SDK v6.0.0** across **Windows (`Win64`)**, **Android (`Android32` & `Android64`)**, with automated `.geode` multi-platform packaging and **GitHub Releases**.

## Mods

| Mod | Folder | ID | Version | Platforms | Docs |
| --- | --- | --- | --- | --- | --- |
| **xdBot** | [`mods/xdbot`](mods/xdbot) | `zilko.xdbot` | `v2.8.0` | Windows, Android32, Android64 | [README](mods/xdbot/README.md) · [Changelog](mods/xdbot/changelog.md) |

Pre-built multi-platform `.geode` packages are published in [**GitHub Releases**](https://github.com/SoyJuanPiece/XDBot-2.8/releases).

## Repository Layout

```text
.
├── .github/workflows/
│   └── multi-platform.yml   # Auto-discovers changed mods, builds Win64/Android32/Android64, merges .geode & publishes Releases
├── mods/
│   └── xdbot/               # Each mod lives in its own self-contained folder under mods/<slug>/
│       ├── CMakeLists.txt
│       ├── mod.json
│       ├── changelog.md
│       ├── resources/
│       └── src/
└── tools/
    ├── audit_mod.py         # Pre-CI validation (mod.json, resources, CMakeLists, Geode v6 / Android checks)
    ├── discover_mods.py     # Discovers mods/<slug>/ & filters changed mods for CI
    └── inspect_geode.py     # Unpacks & inspects .geode / .dll / .so binaries (hooks, symbols, bindings check)
```

## Adding a New Mod

1. Create a folder `mods/<slug>/` containing at minimum:
   - `CMakeLists.txt` (calling `setup_geode_mod(${PROJECT_NAME})`)
   - `mod.json` (with `"geode": "6.0.0"`, `"gd": { "win": "2.2091", "android": "2.2091" }`, and valid `resources`)
   - `src/` and any `resources/`
   - Optional `changelog.md` (`# <version>` headings are extracted automatically for Release notes)
2. Validate locally before pushing:
   ```bash
   python3 tools/audit_mod.py <slug> --strict
   ```
3. Push / merge into `main`. GitHub Actions will automatically:
   - Detect which `mods/<slug>/` directories changed (or run all/selected via **Actions → Build Geode Mods → Run workflow**).
   - Compile only the modified mod(s) for the platforms declared in `mod.json`'s `gd` map (`Win64`, `Android32`, `Android64`).
   - Combine them via `geode package merge --zstd --optimize-pngs` into `<id>.geode`.
   - Upload the build artifact and publish/update a GitHub Release tagged `<slug>-<version>` (for example `xdbot-v2.8.0`).

## Inspecting Unupdated `.geode` / `.dll` / `.so` Mods

For mods that have not yet been updated to Geometry Dash `2.2091` / Geode `v6.0.0`:

```bash
python3 tools/inspect_geode.py path/to/mod.geode --bindings-dir /path/to/bindings/2.2091 --report analysis.md
```

`inspect_geode.py` extracts `mod.json`, lists resources/dependencies/settings, inspects embedded `.dll` / `.so` binaries (`readelf`, `nm`, `objdump`, `c++filt`, `strings`), identifies `$modify` hooks and Geometry Dash / Cocos2d classes referenced, and flags methods that may have changed in `2.2091`.

> **Note:** Open-source mods should be ported directly from their upstream source repository (honoring their license). Compiled C++ `.dll`/`.so` binaries do not automatically decompile into clean, drop-in C++ source code, so closed-source binaries require symbol/disassembly analysis or clean-room reimplementation where permitted.
