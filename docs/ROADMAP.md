# CineLens: roadmap

Order within each group is the suggested priority. Move items to FEATURES.md when they ship.

## Direction (decided 2026-10-17)

Windows only. Quality over quantity: one feature at a time, each measured with tests before the next starts.
Export quality is the standard to hold everything to: the goal is output as good as Premiere Pro / Resolve.

Planned order:
1. ~~LUTs~~ (done)
2. ~~Curves~~ (done: master + R/G/B, monotone splines, graph editor)
3. ~~Scopes~~ (done: waveform, RGB parade, vectorscope, histogram)
4. ~~Audio EQ~~ (done), ~~noise reduction~~ (done), ~~true-peak limiter~~ (done)
5. ~~Stabiliser~~ (done: own tracker, smoothing, auto-scale; vid.stab is in the FFmpeg build but is sequential and could not be controlled or tested)
6. ~~Motion tracking~~ (done: one point, position only; attach bakes editable keyframes)
7. ~~Auto reframe~~ (done: saliency + motion subject finder, no face detection)
8. An **export quality audit** (2026-10-17: audio chain, HDR input, HDR output (HDR10 / HLG) and frame-rate
   conversion done and measured; linear-light blending and frame blending done too; SDR "reference white at 100 %" choice and optical-flow retime done; still to do: scaling
   comparison against reference encodes). Original description: against Premiere / Resolve behaviour (HDR and wide gamut, 10-bit paths, scaling
   and frame-rate conversion quality, linear-light blending option), done as its own piece of work.

## AI features (decided 2026-11-05)

Same rules as everything else: **one feature at a time, quality over quantity, each measured before the next starts.**
Nothing here is trained by us; every feature uses an existing open model, and its licence must be compatible with
GPL-3.0 and free use before it is added (no non-commercial licences; no AGPL such as YOLO). The licence of every model and
runtime goes into `THIRD-PARTY-NOTICES.txt` when it ships. Every AI job runs in the background with progress and a
cancel button, has a CPU fallback (the 4 GB graphics card is also drawing the preview), and never changes the timeline
until the user accepts the result (one undo step). Footage never leaves the PC.

**AI components are not part of the main installer.** The main installer stays small. AI runtimes and models come as a
separate **CineLens AI Components** installer / in-app download. Models and other downloaded sources go to a folder the
user chooses (default on the drive with the most free space; **D:\CineLens-AI on the development PC**), never to C:.
Every download is checked against a SHA-256 sum, can resume, and can be cancelled. See `AI-COMPONENTS.md` once written.

Order (each item is done, measured and documented before the next one):

0. **AI components installer and model folder** (the base for everything below).
1. **Auto-captions**: offline Whisper, Hindi / English / Marathi, silence skipped with voice-activity detection.
   Measured on real recordings (word error rate, timing against hand-made captions) before it ships.
2. **Word-by-word highlighted captions** and caption styling presets (word timestamps from #1).
3. **Pause and filler-word remover** (silence from audio analysis, fillers from the transcript).
4. **Edit by transcript**: deleting words in the text cuts the video and audio.
5. **Voice isolation** (AI noise removal, replaces nothing: the classic noise reduction stays as an option).
6. **Auto-ducking** of music under speech.
7. **Scene-cut detection** and auto-split.
8. **Face / person-aware auto reframe** (permissively licensed detector).
9. **Search footage by description** and auto-tagging of the media bin.
10. **Highlight finder**, chapters, titles and post text from the transcript (local Qwen).
11. **Caption translation**.
12. **Background removal / rotoscope**.
13. **In-app help chat** answered from these docs (local Qwen plus search).
14. **Auto colour match** between shots.
15. **AI upscale, frame interpolation, video denoise** (heavy; only if they beat what is measured now).
16. Then, as a separate step: **AI as editor**: a local control port and MCP server over the `engine/Editing` functions,
    so an assistant (Claude, local Qwen, or any MCP client) can edit from a description. Needs #1, #7 and the project
    state as the assistant's eyes. The user brings their own key or uses a local model.

Not planned: speaker labels (restrictive models), object removal / inpainting, generative video.

## Done since the first review (2026-10-17)

LUTs (.cube, tetrahedral), 

Still images, transition controls, audio edge fades, reverse speed, In/Out marks, export range / size / quality,
loudness normalisation, colour correction, chroma key, SRT captions, safe-area guides, proxies, release
packaging, LICENSE, notices, landing page.

## Next: make v0.1 public

1. **Hand-test the new panels and shortcuts** (Transition, Colour, Chroma Key, Export options and rate control, Proxies,
   markers, Insert / Overwrite / Lift / Extract, J / K / L) in the running app.
2. **UI improvement round** (layout, spacing, a source monitor, in the order we agree).
3. **Commit** the work (a local repository exists; a public one is the owner's decision; the GPL-3.0 LICENSE is in place).
4. ~~Installer~~ (done 2026-10-25: Inno Setup, `tools\package.ps1` builds the zip, the installer and SHA-256 sums; install, start and uninstall
   tested on this PC). Still to do: **clean-PC test** (a Windows PC with no developer tools) and the **signing decision**.
5. **Export queue** and "export again with the same settings".
6. **Download page**: add the release zip and its checksum to `website/`.

## Next features (v0.2)

**Editing speed**
- ~~Markers, insert / overwrite, lift / extract, J / K / L~~ (done 2026-10-21). Still open: source monitor with its own In / Out,
  4-point edits, marker comments, choosing target tracks.
- Multiple sequences and nested sequences.
- Drag transitions on the timeline; default-transition shortcut (Ctrl+D).
- Copy / paste clip attributes; adjustment layers.
- Eyedropper for the chroma key colour; keyframes for colour and key settings.

**Look**
- ~~Curves, LUTs, scopes, stabilisation~~ (done). Still open: crop, blur, sharpen, vignette, drop shadow, masks.
- Bezier ease for keyframes.
- ~~HDR input and HDR10 / HLG export~~ (done).

**Titles and captions**
- Title templates, lower thirds, animated text, per-word styling.
- Auto-captions (speech-to-text with an offline model), Hindi included; caption styling presets.

**Audio**
- ~~EQ, noise reduction, true-peak limiter~~ (done). Still open: compressor, de-esser, voice-over recording, ducking under speech, true-peak limiter
  for the loudness option, per-track meters.

**Speed / quality**
- ~~Frame blending and optical flow slow motion~~ (done).
- ~~GPU preview compositing~~ (done 2026-10-18, see STATUS.md). Still open: optical flow on the GPU, zero-copy display (no read-back), GPU decode by default where it wins.
- Proxy sizes (360p / 720p), automatic proxy creation on import.

**Creator extras**
- ~~Auto reframe~~ (done, no face detection).
- Screen recording and webcam capture.
- Background removal.
- Beat detection and snap-to-beat for music edits.
- Stock browser for music, sound effects and overlays.

**Platform**
- EDL / FCPXML / AAF interchange.
- macOS / Linux builds.
- Plugin / effects API.
- Interface translations, including Hindi.

## Not planned for v0.1 (so we don't drift)

Multi-camera editing, 3D, cloud collaboration.
