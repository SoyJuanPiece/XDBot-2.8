# xdBot (v2.8.0)

![xdBot logo](logo.png)

xdBot is a Geometry Dash botting and macro utility built as a Geode mod. It is
designed to be easy to use for showcases, macro playback, recording, practice
tools, trajectory helpers, and high-quality rendering where the platform
supports it.

Current target: Geometry Dash 2.2091

Current Geode SDK: 6.0.0


## Socials

<p>
  <img src="telegram.png" width="24" align="left" style="margin-right: 8px;">
  <b>GDMacros:</b> https://t.me/gdmacros
</p>

<p>
  <img src="bwacord.png" width="24" align="left" style="margin-right: 8px;">
  <b>Discord:</b> https://discord.gg/GsvGnqYvaz
</p>

<p>
  <img src="gdmodding.png" width="24" align="left" style="margin-right: 8px;">
  <b>GDModding:</b> https://t.me/gdm_modding
</p>

## Features

- Record and play back macros with xdBot's macro system.
- Continue botting from practice checkpoints.
- TPS Bypass, SpeedHack, Speed Audio Sync, and Frame Stepper tools.
- Show Trajectory with portal, orb, pad, and frame-perfect support.
- Autoclicker, Clickbot, Ghost Playback, Path Finder, Layout Mode, and other
  utility features.
- Import support for classic & modern macro formats: `.gdr`, `.gdr2`, `.gdr.json`, `.tcm` (TCBot v1/v2), `.slc`/`.slc2`/`.slc3` (Silicate 1/2/3), `.ybot`/`.ybf`, `.re`/`.re2`/`.re21`/`.re3` (ReplayEngine), `.mhr`/`.mhr.json` (MegaHack), `.zbf`, `.echo`/`.echo.json`, `.zr` (Zephyrus), `.ddhor`, `.xbot`, `.rbot`, `.kd`, `.replaybot`, `.rsh`, `.uv` (uvBot), `.thyst` (Amethyst), `.macro` (GDMO), `.txt`, `.json` (TASBot/MegaHack), `.xd`, and compatible `.cml`.
- Native saving/exporting in `.gdr`, `.gdr.json`, and `.gdr2`.
- Auto Safe Mode to reduce accidental unsafe playback situations.

## Rendering

xdBot includes a rendering system for creating showcase videos.

- Windows: rendering is available with `ffmpeg.exe` configured in the mod
  settings, or with `eclipse.ffmpeg-api` (`>=v2.0.0`).
- Android: rendering uses `eclipse.ffmpeg-api` (`>=v2.0.0`).

## Platforms

| Platform | Status | Notes |
| --- | --- | --- |
| Windows (x64) | Supported | Full feature set, including rendering (`ffmpeg.exe` or `eclipse.ffmpeg-api`) |
| Android (32/64-bit) | Supported | Full feature set; rendering requires `eclipse.ffmpeg-api` |

## Building & Installation

1. Multi-platform `.geode` packages (Windows, Android32, Android64) are built via
   GitHub Actions (`.github/workflows/multi-platform.yml`) using Geode SDK `v6.0.0`.
2. Or install the combined `.geode` release into your Geode `mods` folder and
   launch Geometry Dash 2.2091.

## Notes

xdBot is intended for showcases, testing, and macro workflows. Use it
responsibly and follow the rules of the communities where you share your
content.

This project is not affiliated with RobTop Games or the official Geode team.
