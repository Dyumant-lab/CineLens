# CineLens: status

As of 2026-10-21. Project started 2026-10-16. Version 0.1.0 (not released yet).

## How it is checked

| Check | What it covers | Result |
|---|---|---|
| `cinelens_selftest` | the engine on synthetic media: frame and sample accuracy, every export preset, editing tools, colour, LUTs, curves, scopes, audio effects, stabiliser, tracking, HDR, frame-rate conversion | 520 checks, 0 failures |
| `cinelens_gputest` | 50 pictures drawn by the CPU and by the graphics card, compared | 50 of 50 agree |
| `cinelens_realtest` | **real footage** (see `docs/REAL-FOOTAGE-TEST.md`): seeking, colour against FFmpeg, audio jumps, export length and sync, scrubbing speed, a soak run for memory | 34 files (3 real films, 31 phone / camera / odd-format variants), 0 failures, 1 documented limit |
| Driven by hand | the real app, with mouse and keyboard (`docs/HAND-TEST.md`) | three rounds, results recorded there |

## v0.1 scope checklist

| # | v0.1 item | State |
|---|---|---|
| 1 | Top-tier export quality | Done and measured (H.264, HEVC, NVENC, ProRes, DNxHR, FFV1, HDR10 / HLG output) |
| 2 | Frame-accurate video cuts, sample-accurate audio cuts, linked A/V | Done, now also checked on real footage |
| 3 | Clip speed with pitch-preserving audio | Done, 1%-10000%, reverse, speed ramps, frame blending and optical flow |
| 4 | Text and titles incl. Devanagari | Done (Qt + HarfBuzz) |
| 5 | Opacity, blend modes, alpha | Done |

## Since the first review

Colour correction, LUTs, curves, scopes, chroma key, stabiliser, motion tracking, auto reframe, audio EQ / noise reduction / true-peak limiter, loudness normalisation, HDR in and out, proxies, transitions, SRT captions, In/Out marks, export options, crash recovery, GPU preview compositing (see below).

## Refinement round (2026-10-18)

Real footage and hand driving found and fixed:
- **Wrong colours on cinema-crop HD** (1280x534, 1920x800): untagged footage was judged SD by height alone and decoded as Rec.601. Now the rule of mpv / VLC (HD when 1280 wide or taller than 576), in one place (`looksHd`). Tears of Steel was affected.
- **44.1 kHz sound was not sample-exact after a jump** (resampler phase restarted at an arbitrary point, errors of -20 to -35 dB): the resampler now starts on a whole output sample. A jump and a play-through are bit-identical.
- **The first ~500 samples of AAC after a jump back to the start were wrong** (the priming packet was skipped): a jump to the start now reopens the stream.
- **Seek warm-up is counted in samples**, not frames (MP3's bit reservoir reaches back several frames).
- Mouse wheel over a number field no longer changes it while scrolling Effect Controls; the Transition section moved to the top; Ripple Delete says why when it keeps a gap.

## Workflow batch (2026-10-21)

Added after comparing the editing workflow with Premiere: **markers** (M, names, colours, snapping, saved), **Insert (,) and
Overwrite (.)** of the clip selected in the Media tab, **Lift (;) and Extract (')** between the In / Out marks, **J / K / L
shuttle** (no sound except at 1x forwards), and a **target bit rate** plus **audio bit rate** in the Export dialog (measured
within 3 % of the target). Selftest 458 -> 491 checks, all pass. Markers were checked in the real app (screenshot); the other
new UI (shortcuts, Export dialog rows, J/K/L) has **not been hand-tested yet**.

## Export dialog: encoder choice and estimate (2026-10-25)

H.264 and H.265 now have one entry each with an **Encoder** box (CPU or GPU) instead of separate NVENC rows, and an
**Estimate size and time** button that encodes a few short slices of the real timeline (size within 2-4 % of the real file
on the test timeline; time within 5-36 %, see FEATURES.md). Found on the way and fixed: after an export or estimate the Audio box
came back on for ProRes. The "GPU file is about 10 % bigger" claim is not confirmed: on the test clip the NVENC file was 26 %
bigger than x264 at the preset values, and at 540p the GPU export was only 12 % faster, because decoding and compositing
(CPU) dominate. To be measured on real footage in the export-quality run. New dev option `--screenshot-export-dialog`.
**Not hand-tested** by a person yet (checked by screenshot and by the selftest).

## Installer (2026-10-25)

`windows-app\tools\package.ps1` now makes three things in `dist\`: the portable zip, **`CineLens-0.1.0-win64-setup.exe`**
(Inno Setup 6.7.3, installed on D:\dev\InnoSetup; 68.8 MB) and a `-SHA256.txt` with the sums. The installer is per-user by
default (no administrator prompt; the wizard offers all users), has Start menu entries, an optional desktop shortcut, an
optional `.cinelens` file association, shows the GPL, upgrades an older install in place (fixed AppId) and leaves user
settings and autosave alone on uninstall. The program now carries version information (publisher, product, version).
Checked on this PC: silent install to a scratch folder (42 files), the installed program starts and reads a 1080p film, silent
uninstall removes the folder, shortcuts, file type and uninstall entry. **Not done:** a test on a clean PC without developer
tools, and code signing (Windows SmartScreen will warn "unknown publisher" until the installer is signed).

## Fixes (2026-10-19)

- **Palette PNGs (pal8) lost their transparency** (the conversion in front of zscale dropped the alpha). Fixed in `sourceToWorkingFilter`; checked in the selftest for the export renderer and the preview.
- **EXIF orientation of JPEG photos was ignored** (a phone photo came in sideways). Photos carry it on the decoded frame, so the probe now decodes a still once to read it. Checked in the selftest (landscape file, orientation 6: upright 160x240, red above blue).
- **Memory while scrubbing:** a long jump back no longer fills the backward-stepping cache (one GOP per clip, up to 600 MB each); the cache now belongs to small steps back only and is capped for all clips together. Soak: 1.5 GB -> 0.65 GB in the first two minutes, 1.3 GB at the end.
- Selftest 458 checks, realtest (quick) 0 failures.

## Known limits (measured, not hidden)

- **MPEG program streams (.mpg, .vob, DVD rips):** the sound after a jump can sit one frame (32 ms) off, because libavformat has few timestamps in these files (FFmpeg's own `-ss` does the same). AVCHD `.mts` (MPEG-TS) is fine.
- **Matroska (.mkv / .webm):** timestamps are in milliseconds, so the sound after a jump can sit up to 1 ms (48 samples) off. Measured at 0.33 ms for FLAC and 1.0 ms for Opus.
- **AC-3 / E-AC-3:** the codec adds dither noise that restarts after a jump (about -30 to -45 dB). Same in every player.
- **AAC from encoders that use noise substitution (PNS)** decodes different noise after a jump (about -30 dB). Same in every player.
- **Scrubbing speed on long-GOP 1080p60** (Big Buck Bunny): about 150 ms typical, 300 ms slowest; use Proxies for smoother scrubbing.

## Known gaps and open items

- **Not committed to a public repository.** A local git repository exists; publishing is your decision.
- **No installer.** The release is a portable zip (no Inno Setup / WiX on this PC).
- **No speech-to-text captions, no screen recording.**
- **No export queue** (one export at a time). No two-pass bit-rate mode (single pass with a 1.5x cap).
- **J / K / L:** silent except at 1x forwards; reverse is as fast as scrubbing back, so use proxies on long-GOP footage.
- **Insert / Overwrite** use the whole clip (no source monitor with its own In / Out yet).
- **Preview speed:** per-pixel effects run on all cores through a shared worker pool (`engine/Parallel`); heavy frames (colour, LUT, curves, key, blend modes, several layers, stabiliser, frame blending, rotation) are drawn on the graphics card (OpenGL 3.3, `src/gpu`; Playback > Use GPU Compositing). Plain clips stay on the CPU because it is faster there. Optical flow is the one effect still over budget at a 1080p viewer (about 35-43 ms; the preview works on a 960-wide picture for it, export is unchanged). The export never uses the GPU path.
- **Proxy details:** 540p only; made for the whole project at once; no cancel button (closing the app cancels); not regenerated for clips added later.
- **Transitions cannot be dragged on the timeline**, and are always centred on the cut.
- **Single sequence, no nested sequences, no multicam.**
- **Ripple Delete keeps a gap when another track still has footage there** (deliberate; it now says so).
- **Key colour picker:** colour dialog and Green / Blue buttons only (no eyedropper on the viewer).
- **Mirrored photos:** EXIF rotation of JPGs is now read (turned 90 / 180 / 270), but the mirrored EXIF orientations (2, 4, 5, 7) are not flipped.
- **Memory is steady, still on the high side:** about 650 MB in the first two minutes of random scrubbing over three 1080p films, then 100-400 MB steps the first time the cursor lands on certain footage, flat at about 1.3 GB afterwards (5-minute soak, 15 980 frames: no leak; was 1.5 GB before 2026-10-19). The backward-stepping frame cache is shared by all clips (600 MB in total) and only filled by small steps back, not by scrubbing. What causes the later 100-400 MB steps is not found yet (the backward cache is at 0 MB then).
- **Windows only.**

## Build facts

- Toolchain on D: (VS 2022 Build Tools, CMake, Ninja, Qt 6.11.3, FFmpeg 8.1 shared). Build with `build.bat`, run
  with `run.bat` (rebuilds first). Close CineLens.exe before building (link error LNK1168 otherwise).
- Test media lives in `D:\CineLens-Media`; regenerate the synthetic set with `tools\make-test-media.ps1`. The real
  footage and its variants: see `docs/REAL-FOOTAGE-TEST.md`.
- Target dev PC: i5-12450H, GTX 1650 (no AV1 NVENC), Intel UHD.
