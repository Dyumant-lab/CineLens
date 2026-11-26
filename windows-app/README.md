# CineLens for Windows

The CineLens editor: C++20, Qt 6 for the interface, FFmpeg for decoding and encoding, and
zimg (through FFmpeg's `zscale`) for colour conversion.

## Build and run

Needs the toolchain in `D:\dev` (Visual Studio 2022 Build Tools, CMake, Ninja, Qt 6.11.3,
the FFmpeg 8.1 shared developer package).

```
build.bat      compile (RelWithDebInfo by default; "build.bat Release" for a release build)
run.bat        start the editor
```

The finished program is `build\CineLens.exe`, with the Qt and FFmpeg DLLs copied next to it.

## Tests

```
powershell -File tools\make-test-media.ps1          generates test clips in D:\CineLens-Media\test
build\cinelens_selftest.exe D:/CineLens-Media/test  all checks
build\cinelens_selftest.exe D:/CineLens-Media/test h264_high   only one export preset
```

The self-test checks frame-accurate seeking (lossless clips whose brightness encodes the frame
number, read in random order through B-frames), sample-accurate audio reads, and every export
preset (frame count, pixel format, size, colour tags, audio).

## Packaging

```
powershell -File tools\package.ps1      Release build; makes in ..\dist: CineLens-<version>-win64.zip (portable), -setup.exe (installer, needs Inno Setup 6) and a SHA-256 list. "-SkipInstaller" makes the zip only.
```

The zip holds CineLens.exe, the Qt and FFmpeg DLLs, the Visual C++ runtime, LICENSE and
THIRD-PARTY-NOTICES.txt. The version comes from `project(CineLens VERSION ...)` in CMakeLists.txt.

## Layout

| Folder | Contents |
|---|---|
| `src/engine` | No UI. Timeline model, decoders, colour pipeline, renderers, exporter |
| `src/app` | Qt interface: main window, media bin, viewer, timeline, playback, export dialog |
| `src/tests` | Engine self-test |
| `third_party/miniaudio` | Audio output (public domain / MIT-0) |
| `tools` | Test media generator |

## How a frame is rendered for export

1. **Untouched frames take the pass-through path.** A frame that is a single full-size
   Rec.709 source picture with nothing applied goes straight from the decoded YUV to the
   encoder's format, changing only bit depth and chroma subsampling. For H.264/H.265/AV1
   output this is bit-identical to encoding the source directly with FFmpeg.
2. **Everything else goes through 32-bit float.** The source is converted to float RGB
   (Rec.709 primaries, Rec.709 gamma, out-of-range values kept), composited, then converted
   to the output format with error-diffusion dithering. Chroma is upsampled with spline36,
   which measured 4.7 dB more accurate than FFmpeg's default against a 4:4:4 ground truth.
   For 4:2:2/4:4:4 outputs chroma is decimated at the co-sited positions, which makes the
   YUV -> float -> YUV round trip exact. Exact transfer functions are used (`agamma=0`).
3. Output is tagged BT.709 (primaries, transfer, matrix, limited range, left chroma siting),
   with a `colr` atom in MOV/MP4, so players show the colours you saw in the editor.

Compositing is done in gamma space, like DaVinci Resolve's default. A linear-light round
trip measured worse (it clips out-of-gamut values), so linear light will be used only where
blending needs it.

## Timing

* Timeline positions are integer frames. Source times are seconds, and the nearest source
  frame is picked, so mixed frame rates and variable-frame-rate phone footage conform to the
  timeline rate.
* Audio is mixed at 48 kHz in float. Mono sources play at full level in both channels.
* During playback the audio device's sample count is the master clock. If decoding falls
  behind, frames are skipped rather than letting picture drift from sound.
