# CineLens: hand-test checklist

How: double-click the **CineLens** shortcut on the Desktop (it rebuilds, then starts the app).
Test clips: `D:\CineLens-Media\test` (use `src_1080p2997_h264.mp4`, `shaky_1280x720.mp4`, `greenscreen_320x240.mp4`,
`still_halfalpha.png`, `lut_square.cube`).

For each line: tick it if it works. If not, write what you saw (one line is enough) and which step.

## 1. Start (2 min)
- [ ] App opens, start screen shows. New Project works (name, folder, size).
- [ ] Import (Ctrl+I) `src_1080p2997_h264.mp4`: it lands on the timeline, picture shows in the viewer.
- [ ] Space plays with sound, Space pauses. Left / Right step one frame. Home / End jump.

## 2. Playback and GPU (5 min)  <- newest code, most important
- [ ] Playback menu > "Use GPU Compositing" is ticked.
- [ ] Add `shaky_1280x720.mp4` on V2, scale it to 40 %, opacity 70 %. Press Space: smooth, no stutter, sound in sync.
- [ ] Change its blend mode to Multiply, Screen, Overlay: the picture changes and keeps playing smoothly.
- [ ] Colour panel: move Exposure and Saturation while playing. The picture follows at once.
- [ ] LUT panel: load `lut_square.cube`. Picture changes. Intensity slider works.
- [ ] Curves: click on the graph to add a point, drag it, double-click to remove it. Picture follows.
- [ ] Untick "Use GPU Compositing": the picture looks the same (small edge differences are normal).
- [ ] Tick it again. Scrub the playhead fast across the timeline: no freezing, no black frames.
- [ ] Leave it playing for a minute: no slow-down, no crash.

## 3. Editing (5 min)
- [ ] Razor (C): cut a clip. Selection (V): move it, trim an edge. Ctrl+Z undoes, Ctrl+Y redoes.
- [ ] Ctrl+K splits at the playhead. Delete and Shift+Delete (ripple) work.
- [ ] Speed (Ctrl+R): set 50 %. Plays slow, sound keeps its pitch.
- [ ] Between frames: Frame blending, then Optical flow. Slow motion looks smoother. Note if it stutters.
- [ ] Reverse speed plays backwards.
- [ ] Transition: Edit > Add Transition between two clips. Change the type in Effect Controls and the length.

## 4. Effects panels (5 min)
- [ ] Chroma Key on `greenscreen_320x240.mp4` (V2 over another clip): "Remove the background colour" makes it see-through.
- [ ] Stabilizer on `shaky_1280x720.mp4`: progress bar shows, Cancel works, then the picture steadies.
- [ ] Motion Tracking: "Track a point...", click a spot, then attach a title to it.
- [ ] Title (Ctrl+T): type English and Hindi text, change font, colour, box.
- [ ] Rotation 12 deg and Position keyframes (tick Animate): the clip moves between keys.
- [ ] Audio: Equalizer graph (drag a dot), Noise Reduction slider on a noisy clip.
- [ ] View > Scopes (Ctrl+Alt+S): waveform, parade, vectorscope, histogram move with the picture.

## 5. Save and recover (3 min)
- [ ] Save (Ctrl+S), close, open the project again: everything is back (effects, LUT path, keyframes).
- [ ] Rename or move the media folder: opens with "offline" clips, no crash.
- [ ] Close the app with Task Manager, start it again: it offers to recover.

## 6. Export (5 min)
- [ ] Ctrl+E, preset H.264, press Export: progress bar, file plays in another player, picture and sound match the viewer.
- [ ] Export with In / Out marks (I and O keys): only that part is exported.
- [ ] Try one NVENC preset and one ProRes preset.
- [ ] Press Cancel during an export: it stops and the half file is removed.
- [ ] Open the exported file next to the viewer picture: colours look the same.

## Report back
Send me the lines that failed, in this form: `section.step: what happened`.
Anything that looks ugly or confusing counts too, even if it "works".

---

# Results of the driven hand-test (2026-10-18, Claude drove the real app with keyboard and mouse)

Build: `build-release\CineLens.exe` (GPU compositing on, GTX 1650). Pictures were checked by screenshot, saved project
files were read back, exports were probed with ffprobe.

Worked:
- Space play / pause at real-time speed; Left / Right step; Home / End; Ctrl+K split, Ctrl+Z undo, Ctrl+Y redo (with "Undo Split" in the status bar).
- Effect Controls: Scale, Rotation, Opacity, Exposure, Saturation take typed values; they reach the saved project file.
- Save, close, reopen: effects come back, and open + save again gives a byte-identical file. "Unsaved changes" prompt works.
- Export dialog: H.264 export gave 1920x1080, 180 frames, BT.709, AAC, 6.006 s. Cancel at 70 % stopped it and removed the partial file.
- Speed (Ctrl+R): 50 % doubles the clip (6 s to 12 s) and labels it "[50%]". Optical flow selected and plays in real time.
- Title (Ctrl+T) shows in the viewer; Scopes opens and follows the picture; Curves click / drag / Reset; .cube LUT loads through
  the file dialog and changes the picture; transition menu lists all types; Playback menu shows "Use GPU Compositing" ticked.
- Memory stayed at 807-809 MB over four full loops of GPU-composited playback (no leak).

Findings (to fix or decide):
1. **Mouse wheel over a number field changes the value** instead of scrolling the Effect Controls panel (Rotation went from 10 to 2 by scrolling). Easy to do by accident.
2. The **Transition section sits at the very bottom** of Effect Controls (below Chroma Key). Adding a transition between two clips used in full does nothing visible; the panel explains why, but only if you scroll down to it.
3. Ctrl+Alt+S for Scopes did not visibly open the panel in the driven run (View > Scopes did). Probably a key-sending limitation, please try it by hand.
4. Memory is about 800 MB with a small project open (not a leak, but high).

Not tested in this run: Stabilizer, Motion Tracking, Chroma Key on the green-screen clip, EQ graph, Noise Reduction, Hindi title, Proxies,
mouse trimming with Ripple / Rolling / Slip tools, start screen, crash recovery, NVENC and ProRes exports.

---

# Second driven round (2026-10-18)

Worked:
- **Chroma Key** on the green-screen clip: the green half goes transparent, a blue key colour leaves it alone, off restores the picture.
- **Stabilizer**: "Analysed 120 frames. Largest correction 4.6 % of the width, zoom 1.10x"; plays smoothly through the GPU path.
- **Motion Tracking**: "A point is tracked over 120 frames (100 % followed)".
- **Hindi title** renders correctly (conjuncts and matras intact).
- **EQ graph**: dragging a dot switches the band on and sets frequency and gain (1448 Hz, -8.0 dB); the response curve redraws. Noise Reduction on and playing with sound: meters move.
- **Exports** (checked with ffprobe): NVENC H.264, 501 frames, High profile, BT.709, AAC, done in 7.0 s. ProRes 422 HQ, 10-bit 4:2:2, 501 frames, BT.709, 24-bit PCM, done in 9.2 s.
- **Proxies**: "Proxies are ready. Playback and scrubbing use them; export still uses the originals."
- **Mouse editing**: dragging a clip edge trims it and its linked audio together; dragging a clip snaps it flush to its neighbour; Ctrl+Z undoes ("Undo: Move"); Razor (C) cuts where you click; Ripple Delete from the Edit menu closes the gap (right piece slid to the start, video and audio together).
- **Start screen**: recent projects, formats, frame size and rate, "clips that don't match", Skip / Open Project / Create Project. Ctrl+I imports into the media bin; a double-click puts the clip on the timeline.
- **Crash recovery**: after a hard kill the next start asks "CineLens did not close properly last time (saved automatically at 18 Oct, 12:38 PM). Recover that work?"; Yes brought back the project name, media bin, clip and picture.
- "Unsaved changes" prompt (Save / Discard / Cancel) on close.

Open notes:
5. Ripple Delete on a busy multi-track timeline (a picture-in-picture clip on V2 over the deleted range) left the gap open; the clean single-track case closes it. Worth deciding whether that is intended.
6. In one interrupted run an extra empty track (V5) appeared on the timeline. Probably from my driver's stray click; not reproduced.
7. Autosave and the recovery lock live in `%LOCALAPPDATA%\Dyumant Labs\CineLens\Autosave` (Qt ignores a changed LOCALAPPDATA), so tests in normal mode use the real folder.

Fixed and checked by driving the app: finding 1 (wheel over number fields). In Effect Controls the wheel now scrolls the panel and
leaves Rotation, Opacity and Blend mode alone; after clicking into Rotation the wheel changes it (0 to 2 deg).

Finding 2 fixed too: the Transition section now sits right under Motion / Opacity / Blend mode (above Stabilizer), so it is
visible without scrolling past the heavy effects. Checked with two clips back to back: "Transition (at the cut before this clip)" shows Type and Length.

Third driven round (after the two fixes above), all by mouse and keyboard on two shaky clips:
- **Rolling (N)**: dragging a cut left makes the left clip shorter and the right one longer; the outer edges and total length stay put.
- **Slip (Y)**: dragging inside a clip keeps its place and length and shows a different part of the source (picture and stabilizer analysis change).
- **Rate Stretch (R)**: dragging a 4 s clip's edge in to 2.5 s labels it "[160%]" and the sequence shortens to 6:15; the Speed dialog agrees (160 %, 00:00:02:15).
- **Reverse speed** (Ctrl+R, tick Reverse): label becomes "[-160%]", it plays to the end of the clip and the app stays responsive.
- **Auto Reframe**: "Follow the subject" analyses 120 frames and shows its note (noise footage has no real subject, so this only proves it runs).
- Clean close: "Unsaved changes" > Discard exits and leaves the autosave folder empty.

Open note 5 resolved: keeping the gap is deliberate (a test covers it), because closing it would cut footage out of the other track's clip.
Ripple Delete now says so in the status bar ("The gap stayed open: another track still has a clip there...") instead of staying silent.
Self-test: 0 failures. Not yet re-checked by driving the app.

Not checked by hand: the Stabilizer analysis progress bar and Cancel (the 120-frame analysis finished instantly and is cached), Reverse speed
direction by eye (the test clip is noise), Auto Reframe on real footage with a person, and a project made in the Reels / vertical format.
