# CineLens: features that exist today

Everything here is implemented in the source as of 2026-10-17. Items marked (tested) are covered by
`cinelens_selftest`.

## Projects

- New Project dialog: name, save folder, frame size, frame rate, and what to do with clips that don't
  match (Fit = black bars, Fill = crop). Start screen lists recent projects.
- Save / Save As / Open / Open Recent. File format: `.cinelens` (JSON), written atomically.
- Autosave every 60 s with crash recovery (`session.lock`).
- Moved media: the app looks for it next to the project; missing files show as offline placeholders.
- Sequence Settings: change frame size and frame rate later. Clips keep their timing in seconds and
  Motion positions scale with the frame size.
- A new sequence starts with 3 video tracks (V1-V3) and 3 audio tracks (A1-A3). Tracks can be added
  and deleted (right-click a track header). The first video clip sets resolution and frame rate if the
  sequence is not configured yet.

## Media

- Import (Ctrl+I) of video and audio files through FFmpeg.
- Still images: PNG, JPG, BMP, TIFF, WebP. A picture lands on the timeline as a 5-second clip that can be
  stretched to any length, has no audio, and does not change the sequence frame rate. Untagged pictures are
  read as sRGB (Rec.709 primaries). PNG / WebP transparency is honoured in preview and export (a picture
  with alpha is blended over what is below it, with or without the alpha export presets). (tested)
- Media bin with thumbnails, plus a media info panel: container, codec, profile, bit depth, colour
  description, bit rates, size, creation time, device.
- Probing: variable-frame-rate phone footage is snapped to a nominal rate, pixel aspect ratio is
  applied, phone rotation (0/90/180/270) is applied so clips show upright.

## Timeline editing (Premiere-style)

Frame-accurate video cuts, sample-accurate audio cuts. Positions are whole frames (tested).

| Tool | Key | What it does |
|---|---|---|
| Selection | V | Select, move (also to other tracks), trim edges; box-select by dragging empty space |
| Track Select Forward | A | Select every clip from the click onwards (Shift: this track only) |
| Ripple Edit | B | Trim an edge, later clips follow |
| Rolling Edit | N | Move a cut between two clips |
| Rate Stretch | R | Drag an edge to change speed so the same material fills the new length |
| Razor | C | Cut a clip (Shift: all tracks) |
| Slip | Y | Change which part of the source a clip shows |
| Pen | P | Opacity / volume lines and keyframes (click adds, drag moves, Alt+click deletes) |
| Hand | H | Scroll the timeline |
| Zoom | Z | Click zoom in, Alt+click zoom out |
| Type | T | Click a video track to add a title |

Other editing features:

- Split at playhead (Ctrl+K), Delete, Ripple Delete (Shift+Delete).
- Linked video+audio clips that select, move and trim together; Ctrl+L unlinks / links;
  Alt+click ignores the link. J/L-cut style offsets are possible by unlinking.
- Snapping (S) on / off, remembered between sessions.
- Track lock, hide (video), mute and solo (audio).
- Select All, Deselect, Undo (Ctrl+Z), Redo (Ctrl+Y / Ctrl+Shift+Z).
- Zoom in / out / fit (`=`, `-`, Shift+Z, Ctrl+wheel); Shift+wheel scrolls tracks.
- Audio waveforms drawn on clips.
- Right-click clip menu: speed, fade in / out, link, split, delete, ripple delete.

## Markers, insert / overwrite, lift / extract

- **Markers** (Sequence > Markers): **M** adds a flag on the ruler at the playhead (M again on a marker opens it: name, colour,
  delete). Double-click a flag to edit it; right-click the ruler for Add / Edit / Colour / Delete / Delete All. Shift+M and
  Ctrl+Shift+M jump to the next / previous marker; Ctrl+Alt+M deletes the marker at the playhead. Six colours, a name shown
  beside the flag, and clips snap to markers. Saved in the project, follow a frame-rate change, and move with the footage on
  insert and extract. (tested)
- **Insert (,)** puts the clip selected in the Media tab at the playhead and pushes everything after it later by exactly its
  length on every unlocked track: a clip under the playhead is cut in two (each half stays linked to its own audio), markers
  after it move too. **Overwrite (.)** covers what is there instead. Both put the picture on the lowest unlocked video track
  and the sound on the lowest unlocked audio track, select the new clips and move the playhead to their end. (tested)
- **Lift (;)** removes what is between the In and Out marks and leaves a gap; **Extract (')** removes it and closes the gap on
  every unlocked track (locked tracks are left alone). Markers inside the range are removed. The In and Out marks are cleared
  afterwards. (tested)
- Not yet: a source monitor with its own In / Out (the whole clip is always used), choosing target tracks, 4-point edits.

## Speed

- Speed / Duration dialog (Ctrl+R): 1% to 10000%, type either speed or duration.
- "Maintain audio pitch" uses Rubber Band time-stretching; unticked gives tape-style varispeed.
- Optional ripple, so later clips move to make room.
- Audio time-stretch checked for seam quality (tested): chunk restarts are grid-aligned, no beeps at 2x.
- **Reverse speed:** tick "Reverse speed" in the same dialog. Picture and sound play backwards, frame for frame
  (reversed frame k is forward frame N-1-k, tested), at any speed, with or without pitch preservation. Splits,
  trims and slips keep working on reversed clips; "[-100%]" shows on the clip. Reversing twice restores the clip.
  The decoder caches the frames of a keyframe group so backwards playback does not re-decode a group per frame.
- **Audio edge fades:** every audio clip gets a 5 ms fade at its edges so cuts do not click. No fade is applied
  where a clip only continues the one before it (a split), so split clips stay sample-exact.

## Audio quality (measured)

- **Seeking in compressed audio (AAC, MP3...):** after a jump the reader lands about 0.4 s early and throws away the
  first two frames, because those are decoded without the frame before them. 60 fresh seeks and 60 jumps on one
  reader match a sequential read sample for sample. (tested)
- **Sample-rate conversion:** sources that are not 48 kHz (44.1 kHz music, 32 kHz camera audio) go through a long
  sharp filter (128 taps, 33-bit precision, Kaiser beta 14). A pure 1, 8, 15 and 19 kHz tone read from a 44.1 kHz file
  stays within 141 dB of an ideal sine at 48 kHz, which is the limit of 32-bit float. The defaults managed only
  45 dB at 19 kHz. (tested)

## HDR footage (PQ / HLG) in an SDR timeline

- iPhone and many cameras record HLG (or PQ) in BT.2020. Before this, such footage came out about 34 % too bright
  and clipped (measured: HLG 75 % and PQ 58 %, both defined as SDR reference white, rendered at 1.34 instead of 1.0).
- Now, following ITU-R BT.2408: the exact EOTF (PQ: absolute nits; HLG: inverse OETF with the BT.2100 system gamma
  1.2 for a 1000 nit display), scaled so 203 nits is 1.0, then a primaries matrix to Rec.709 (BT.2020, P3-D65 or
  Rec.709 sources). Colours outside the Rec.709 gamut are desaturated towards their own luminance, so hue is kept
  instead of each channel clipping separately. Highlights are rolled off above 70 % with a continuous slope at the
  knee, so everything up to 1000 nits fits under 1.0 instead of clipping; below the knee nothing changes. Reference
  white ends up at 0.85 linear (code 0.923, about 92 % signal): the price of keeping the highlights.
- Export and the viewer use the same code (float planes for export, 8-bit for the viewer; the viewer matches the
  export within 2 of 255). A Full HD frame converts in about 22 ms on 8 threads. HDR frames are never passed
  through untouched. (tested against independent PQ / HLG / Rec.709 formulas: greys within 0.0003, the 70 % knee has
  slope 1.0000 either side, 1000 nits lands exactly on 1.0, HLG 75 % and PQ 58 % come out the same, ramps are
  monotone, wide-gamut green stays inside 0..1 with its hue, real HDR-tagged files render at the value the standard
  gives to 0.0001.)
- **Reference white at 100 %** (Sequence Settings > "HDR clips: reference white at 100 %", off by default): instead of
  the roll-off, diffuse white lands exactly on 100 % and everything brighter clips (a very bright colour desaturates
  towards white, hue kept). Brighter midtones, no highlight headroom. Just below white it is 0.914 against 0.891 for the
  roll-off; below the knee both agree; HLG 75 % and PQ 58 % come out at 1.0000; ramps stay monotone. Export and viewer.
  (tested)
- Not yet: Dolby Vision, and tone mapping that adapts to each clip's actual peak.

## HDR export (HDR10 and HLG presets)

- Two presets: **HDR10** (H.265 10-bit, PQ, BT.2020, with mastering-display and MaxCLL metadata both in the
  bitstream and the MP4 container) and **HLG** (H.265 10-bit, BT.2020). Both tag the file BT.2020 / PQ or HLG / BT.2020
  non-constant luminance, limited range.
- When an HDR preset is chosen, PQ / HLG clips keep their highlights up to 1000 nits (no roll-off) and everything is
  composited in the extended working space; SDR clips are placed at reference white, 203 nits (BT.2408: PQ 58 %,
  HLG 75 %), Rec.709 primaries converted to BT.2020. HLG goes through the inverse of the BT.2100 system gamma
  (1000 nit display). zimg then only does matrix, range, depth and error-diffusion dithering. Nothing is passed
  through untouched in an HDR export.
- Tested exactly (HDR10 / HLG exports decoded again): a PQ 58 % clip exported as HDR10 comes out at luma code 572.00
  (572 in the source); HLG 75 % and HLG 50 % clips exported as HLG come out at 721.00 and 502.00 (identical to the
  source codes); an HLG 75 % clip in an HDR10 file lands at PQ 58 %; SDR white (235) lands at 203 nits (PQ) and HLG
  75 %; SDR mid grey lands at the nits Rec.709 gives it (about 44). The conversion back and forth returns greys,
  highlights above SDR white and six saturated colours to within 0.004. A Full HD frame converts in about 30 ms.
- Not yet: HDR AV1 / NVENC presets, an HDR preview in the viewer (it shows the SDR conversion), Dolby Vision.

## Frame-rate conversion (measured)

- A clip whose frame rate differs from the timeline shows, at every timeline frame, the source frame nearest in time
  (the same method as other editors' default "frame sampling"; blending and optical flow are options below). Checked on 237 frames of a 25 fps
  clip in a 29.97 fps timeline and 165 frames of a 29.97 fps clip in a 25 fps timeline: every frame is the one the
  arithmetic says, zero wrong. (tested)

## Stabilizer (Effect Controls > Stabilizer, video clips)

- Steadies shaky footage. Turn on "Stabilize" and the camera motion of the file is analysed in the background (a progress
  bar, Cancel); after that the sliders work instantly. Controls: Smoothness (0-100; 50 averages about half a second of
  movement, 100 is close to a tripod), Method (position, rotation and scale, or position only) and Auto-scale (zoom in
  just enough that no border shows). The panel reports the largest correction and the zoom it needs.
- How it works: corners are picked on a grid (the whole picture votes), tracked with a pyramidal Lucas-Kanade tracker
  and checked by tracking back; a similarity transform (shift, rotation, zoom) is fitted with RANSAC and refined on
  the inliers. The motion is accumulated into a camera path, a Gaussian-smoothed copy is the path the camera should have
  taken, and each frame is moved by the difference with bicubic resampling in the float pipeline (bilinear in the
  viewer). Corner strength is judged against the typical corner, not the strongest, so one sharp edge in the picture
  (a car, a logo) cannot take over the tracker: this was found and fixed by the moving-object test.
- The analysis belongs to the source file, not the clip (trims, speed and reverse still work), is cached on disk
  (%LOCALAPPDATA%/CineLens/stabilize) and works on upright pictures, so rotated phone footage is correct. Runs before
  key, LUT, colour and curves. Not yet: rolling-shutter correction, a stabilised-crop preview of the borders, and
  a hand test of the panel.
- Measured (tested): with noise and a moving object in the picture the tracker finds frame-to-frame shift to 0.036 px,
  rotation to 0.0002 rad and zoom to 0.0002; every frame is tracked with confidence 0.9 or more; a steady camera is
  left alone (0.03 px); on synthetic hand shake it removes 95 % of the jitter and keeps the pan (position-only mode too,
  and it never rotates or zooms); auto-scale is exactly tight (every corner covered, one touching); the warp moves a
  plane by 12.5 px right and 4 px down with zero error and zooms 2x exactly; on a real H.264 file of a texture filmed
  with a known shake path, the motion found matches the path to 0.044 px, and rendered through the editor the shake drops
  by 89 %. Speed: about 12 ms per 480x270 analysis frame; a real 720p file analyses at about 66 frames per second
  including decoding.

## Auto Reframe (Effect Controls > Auto Reframe, video clips)

- For landscape footage in a vertical or square frame: the picture fills the frame and slides to keep the subject in
  view. Turn on "Follow the subject" (the file is analysed once in the background, with a progress bar and Cancel;
  cached on disk like the stabiliser's analysis). Motion: Steady (holds still, slow), Normal, Quick (follows closely).
- **What the subject is:** whatever moves and stands out. Every frame is reduced to a small grid and scored by local
  contrast (a centre-surround difference of two blurs) plus motion (the change from the previous frame with the
  average change removed, so a camera pan does not light up everything), with a gentle preference for the middle;
  the strongest blob's centre of mass is the subject. **There is no face or object recognition** (no models are
  bundled), so a person standing still among moving traffic, or several equal subjects, can pull it the wrong way.
  When nothing moves, only something that clearly stands out may pull the frame: texture noise cannot make it wander.
- **The path:** frames with a doubtful subject keep the last good position, outliers go through a median filter, the
  path is smoothed (sigma 1.2 / 0.6 / 0.25 s for Steady / Normal / Quick), and a dead zone (12 / 7 / 3 % of the width)
  makes the frame hold still until the subject has moved a real distance and then ease after it, like a camera
  operator. The picture is placed with the subject at the centre of the frame but never so far that its own edge shows.
  Works with trims, speed and reverse (the analysis belongs to the file), rotated phone footage, and the export and viewer.
- Tested: the placement maths (centred, brought to the middle, stopped at both edges); on a synthetic scene (a moving disc
  with a bright static distraction) the finder is within 6 % of the width in 85 of 85 frames, and the path stays within
  15.6 / 7.9 / 3.3 % of the width of the subject for Steady / Normal / Quick with almost no jitter; a scene where nothing
  moves keeps the frame completely still (range 0.00 %); on a real file (a bright box crossing a textured picture) in a
  vertical 1080x1920 frame the box is in view in 100 % of the frames with auto reframe against 57 % without, in the editor
  and in the viewer.
- Not yet: face and person detection (needs a model), several subjects, zoom-to-fit-the-subject, and hand-checking
  on real footage of people.

## Motion keyframes, rotation and speed ramps

- **Keyframes for Position, Scale and Rotation.** Each has an "Animate" checkbox in Effect Controls > Motion: on, every
  change you make is a keyframe at the playhead; off removes the keys and keeps the value you see. Buttons < and > jump
  the playhead to the previous / next keyframe, + Key adds a key at the playhead (keeping the value there), - Key deletes
  the keys there. The Interpolation choice sets how the value travels from the key at the playhead to the next: Linear,
  Ease in and out, Ease in, Ease out or Hold. Titles move and scale with keyframes too (they are not rotated).
- Keyframes follow their picture through editing: a split continues exactly where the first half stopped, trimming the
  front moves them with the picture, changing the speed or the frame rate squeezes / stretches them, a different frame size
  scales the position keys. Old projects open unchanged (a plain number while not animated). (tested)
- **Rotation:** turns a video clip clockwise about the centre of its picture, any angle, animatable. The layer is resampled
  bicubic in the export (bilinear in the viewer) with anti-aliased edges (coverage of each edge pixel, so slanted
  borders are smooth). Tested: 90 degrees is 240 wide and 320 tall exactly, 180 fills the frame as before, 45 degrees shows
  the background in the corners, a full 360 degree turn through the resampler changes nothing (difference 0.000000), the
  slanted edges are blended pixels (108 along the border), a keyframed turn rotates over time, the viewer agrees.
- Tested easing: linear / smooth / ease-in / ease-out / hold give 50 / 50 / 25 / 75 / 0 half way, smooth is 15.625 a quarter
  of the way, exact at the keys, no overshoot; a keyframed position moves the picture to the pixel (left edge found at
  0 / 40 / 80 / 120 / 157 where 0 / 40 / 80 / 120 / 157 was expected); ease in and out moves it 25 px a quarter of the way
  where linear would be 40; a keyframed scale gives the exact width.
- **Speed ramps** (Effect Controls > Speed > "Speed ramp", animatable): a multiplier on the clip's speed over time. The
  picture follows the exact integral of the curve (the source time of frame n is the area under the ramp), so a ramp from
  1x to 3x over 50 frames puts frame 50 at source frame 100. It uses the Between frames choice, so a slow part can be
  smooth with Optical flow. Cutting a ramped clip in two plays exactly as before (the second half carries on at the speed
  where the first stopped, difference 0.00000), trimming the start keeps every frame on its picture, a ramp down to 25 % on
  a base speed of 200 % covers exactly 50 source frames in 40, changing the clip's speed squeezes the ramp keys with it.
  70 rendered frames of a ramp show exactly the source at the integrated position (worst error 0.0006). **The sound keeps its
  constant speed** (ramping sound would need a different engine), so a ramped clip with sound drifts out of sync with its
  own audio: unlink and handle the audio separately. (tested)
- Not yet: a keyframe lane on the timeline for these properties (keyframes are edited in Effect Controls), bezier handles,
  anchor point, motion paths drawn in the viewer, speed ramps for sound.

## Motion tracking (Effect Controls > Motion Tracking)

- Follow a spot on footage and attach a title or picture to it. Select the footage, press **Track a point...**, click the
  spot in the viewer (at the frame where it is clearest; it is followed both forwards and backwards from there, through
  the whole clip, with a progress bar and Cancel). Then select a title or picture clip, put the playhead where it sits
  right, and press **Attach to tracked point**: its Position gets keyframes that keep it where it is, relative to the
  point, at the playhead. The keys are thinned (a straight-line move needs 2 keys) and editable afterwards, like any keys.
- How it works: the point is followed frame to frame with a pyramidal Lucas-Kanade tracker on a 31 px window and each
  step is checked by tracking back; each position is then refined against the point's look at the start (no drift), and when
  the look has changed too much the reference is replaced. A point that is hidden or leaves the picture is reported lost
  (held in place, 0 % confidence) and searched for again against its last look; the panel says how much was followed.
  Placement of the footage (fit / fill, scale, position keys) is taken into account, so the title lands on the right pixel.
- Tested (synthetic camera that shifts, turns and zooms over 80 frames, point chosen in the middle): mean error 0.13 px, worst
  0.31 px at 480 px wide, 1 ms per frame; covered for 7 frames: all 7 reported lost, found again within 0.25 px; a point that
  leaves the picture is held, not thrown around; the attached title keeps its distance from the point to 0.04 px on
  every frame and has not moved at the frame it was attached on.
- Not yet: tracking rotation and scale of the spot (it follows the position only), several points at once, a marker for the
  tracked point drawn in the viewer, footage that is also stabilised, reframed or rotated (track and attach work on the
  picture as placed by Motion), keeping the track after you close the app (the keys it made are saved).

## Linear-light blending (Sequence Settings > "Blend layers in linear light")

- Opacity, dissolves, blend modes and soft edges mix the light itself instead of gamma-encoded numbers (the default,
  as in most editors, is off). A 50 % mix of pure red over blue is signal 0.705 on each, not 0.5; a cross dissolve at
  the cut mixes the light too. Opaque clips are unaffected. Saved in the project, used by export and the viewer
  (the viewer mixes per pixel in float with tables: 179 of 255 against the export's 180).
- The conversion is the exact Rec.709 curve and its inverse (tables for 0..1, the formula above 1 so HDR highlights
  survive, mirrored below 0 so out-of-gamut values survive): gamma to light and back returns every value (error below
  0.000002). A Full HD frame converts both ways in 9 ms. (tested)

## Between frames: sampling, blending, optical flow (Effect Controls > Speed > "Between frames")

- Slow motion and frame-rate conversion need pictures at times that fall between two source frames. A per-clip choice:
  **Frame sampling** (the nearest frame: repeats frames, the default), **Frame blending** (a mix of both neighbours by
  how far the time has moved on) and **Optical flow** (the picture rebuilt from the motion between the frames). All
  work in export and viewer, with HDR clips, the stabiliser and linear-light mixing (flow in gamma). A clip using
  either is rendered, never passed through. Old projects with "smooth motion" open as frame blending.
- Frame blending (tested): at 50 % speed every in-between frame is exactly the average of the two source frames (0
  wrong of 160) while frames on a source frame stay that frame; 25 fps material on a 29.97 fps timeline: all 140
  frames are the weighted mix of their neighbours (worst error 0.0006); with linear-light blending on the mix is of
  the light; the viewer shows the blend (128 between 255 and 0). Without blending the in-between frames are repeats.
- **Optical flow:** dense pyramidal Lucas-Kanade flow between the two frames in both directions (on luma, at most
  960 px wide; 480 in the viewer), carried to the in-between time (the faster pixel wins a collision), both frames
  warped there with bicubic resampling and mixed; where the two warped pictures disagree (something revealed or
  hidden) the nearer frame is kept instead of a ghost. The flow of a pair is kept, so several in-between frames of
  one pair cost one estimate. Measured against the analytically exact in-between picture (tested): a texture moving
  7.3 px per frame 94 dB (a plain blend 40 dB), a quarter of the way 98 dB, a 0.8 px drift 92 dB, a 24 px pan 72 dB (blend
  29 dB), a 1.5 degree turn with zoom 78 dB (blend 45 dB), an object moving over a static background 53 dB (blend 41 dB),
  1 % sensor noise 45 dB; a still scene stays exactly still; time 0 and 1 give the frames themselves. On real footage
  (a shaky shot with every other frame removed, the removed frames as the truth): nearest frame 24.9 dB, blending
  26.4 dB, optical flow 28.4 dB; in the viewer 27.9 dB with blending against 32.7 dB with flow. Speed: flow of a Full
  HD pair 180 ms (a persistent thread pool: starting threads for every pass cost more than the maths), the in-between
  frame 150 ms; 640x360 76 ms.
- Not yet: flow-based frame-rate conversion presets, and hand-checking it on fast action and on hands, hair and water
  (flow methods warp fine detail where motion is complex: that is why it is a choice and not the default).

## Video effects (Effect Controls tab)

- Motion: Position X / Y, Scale, **Rotation**, Frame mode (Fit / Fill), reset. See "Motion keyframes" below.
- Opacity 0-100% with keyframes.
- 9 blend modes: Normal, Multiply, Screen, Overlay, Soft Light, Add, Darken, Lighten, Difference.
- **Colour** (Effect Controls > Colour): exposure (stops, in linear light), contrast, saturation, temperature,
  tint, Reset. Applied in the 32-bit float pipeline for export and on the 8-bit layer for preview (tested to match).
  A corrected clip is rendered, never passed through.
- **LUTs** (Effect Controls > LUT): load a `.cube` file (1D or 3D, any size, with DOMAIN_MIN / DOMAIN_MAX),
  set the intensity 0-100 % and choose where it runs: before the colour correction (camera log -> Rec.709
  LUTs) or after it (creative looks). 3D tables use tetrahedral interpolation (error 0.0002 on a 33-point
  x-squared table, exact for linear tables, no colour cast on the grey axis). The file is re-read when it
  changes on disk; a missing or broken file leaves the picture alone and the panel says why. Same result in
  preview and export. (tested)
- **Curves** (Effect Controls > Curves): Master, Red, Green and Blue tone curves, edited on a graph (click to add
  a point, drag to move, double-click or right-click to remove, arrow keys nudge, Reset this curve / Reset all).
  Curves are monotone cubic (PCHIP): they pass exactly through your points and never overshoot or dip between
  them. The graph and the renderer use the same maths; the render uses a 4097-entry table accurate to 2e-6. The
  channel curves run first, then the master curve, after the LUT and the colour correction. Values above 1.0
  keep their distance from the edge instead of being clipped. (tested)
- **Chroma key** (Effect Controls > Chroma Key): key colour (Green / Blue buttons or any colour), similarity,
  smoothness, spill removal. Distance is measured in Cb/Cr so shadows on the screen matter little. Keys before
  colour correction. Works in export and preview. (tested)
- Fade in / fade out buttons for opacity and for volume (1 second, added as editable keyframes).
- Volume in dB with keyframes (-96 dB = silence).

## Noise reduction (Effect Controls > Noise Reduction, audio clips)

- Turns down steady noise (hiss, hum, fans, air conditioning, room tone). Controls: On, Reduction (0-40 dB, 10-15 dB
  sounds natural) and Sensitivity (-10 to +10 dB: more negative keeps more of the sound).
- The noise is learned automatically from the quietest moments of the clip (the quietest 15 % of frames at every
  frequency; a clip over 90 s is sampled in 30 pieces of 3 s). It works best when the clip has a few gaps; a
  non-stop tone (a held note, a hum under everything) counts as noise, which is what removes mains hum.
- A frequency-domain Wiener filter: 2048-point frames, 75 % overlap, sqrt-Hann windows. The signal-to-noise ratio is
  estimated "decision-directed" (Ephraim and Malah), which avoids the warbling "musical noise" of plain spectral
  subtraction. Both channels share one gain, so the stereo image does not move. Runs before the equalizer and the
  volume. Delay 43 ms, removed in the mixer. After a seek it warms up on the sound just before (8192 samples).
- Checked on synthetic material with known answers (tested): the profile of white noise is within 0.5 dB of the true
  noise power; noise alone drops by exactly the set amount (6.0 / 12.0 / 24.0 dB); a 1 kHz tone in noise keeps its
  level to 0.004 dB and its signal-to-noise ratio improves by 16 dB; the gaps between spoken-like bursts drop by
  15 dB and the error inside the bursts falls by 8 dB; mains hum under bursts drops by 20 dB; a clean recording is
  changed by less than 0.0003; with 0 dB of reduction the sound comes out unchanged (1e-5); left / right balance is
  exact; chunked and one-pass processing are bit-identical; in the mixer a seek matches continuous playback to
  within 1 % of the level; volume is applied after the effect.
- Learning the noise runs when a clip is first played or exported (under a second for a long clip), and again if the
  clip's sound changes (speed, trim). Not yet: a "capture noise from a selection" button, a display of the learned
  noise level, and a hand test of the panel.

## Audio equalizer (Effect Controls > Equalizer, audio clips)

- Six bands per clip: high-pass (cuts rumble), low shelf, two bells, high shelf, low-pass. Each has frequency
  (20 Hz - 20 kHz), gain (-18 to +18 dB, shelves and bells) and Q (0.1 - 10), and does nothing until switched on.
- A response graph with one dot per band: drag sideways for frequency, up / down for gain, scroll over a dot for
  Q, right-click to switch a band off / on. The curve is computed from the exact filter coefficients, so it shows
  what you hear. Number boxes below the graph give exact values; Reset puts everything back.
- Filters are RBJ biquads in 64-bit float. The filter memory carries across playback chunks (no clicks) and is
  warmed up on the half second before a seek, so jumping into a clip sounds like playing up to it. Runs before
  volume and fades, per clip. A clip with nothing active is untouched, bit for bit. Saved in the project file.
  (tested: response at the centre frequency, corner frequencies, shelves, a sine through the filter vs the
  curve, chunked vs one pass bit-identical, +12 dB in the mixer, seek vs playing up to it.)
- Not yet: no spectrum analyser behind the curve; dragging on the graph has not been tried by hand.

## Scopes

View > Scopes (Ctrl+Alt+S) opens a panel beside the viewer that measures the picture the viewer shows, live
while you play or adjust colour. Pick the scope in the drop-down:

- **Waveform:** brightness (Rec.709 luma) of every column of the picture, 0-100 % scale with the legal
  16-235 range marked.
- **RGB Parade:** the red, green and blue waveforms side by side, to see colour balance and clipping.
- **Vectorscope:** colour on the Cb / Cr plane with 75 % targets for R, Yl, G, Cy, B, Mg and the skin-tone
  line. Grey sits exactly in the centre; the targets and the trace are placed by the same function.
- **Histogram:** red, green, blue (overlaid) and luma levels.

All four are tested against exact expected values (a ramp draws a perfect diagonal, pure red lands in the bin
the graticule predicts, every pixel is counted once). A full HD picture is measured in about 40 ms. The scopes
read the viewer's own 8-bit picture, so they include its rounding; they are for judging, not for measuring
export values to the last bit.

## Transitions

- Cross Dissolve, Dip to Black, Dip to White, Wipe Right, Wipe Left.
- Edit > Add Transition (default 1 second, centred on the cut between two touching video clips).
- Effect Controls > Transition section (appears for a clip that follows a touching clip): change the type,
  remove it, and set the length from 0.1 to 10 seconds. A note explains when it was shortened or is not shown.
- Works between a video and a picture (pictures have unlimited spare footage).
- Needs spare footage on both clips; the transition shortens itself to what is available, and is
  ignored if the clips stop touching.
- Shown on the timeline with its name. Frames inside a transition never use the pass-through path.
  Saved in the project file. (tested)

## Titles

- New Title (Ctrl+T) at the playhead, or the Type tool on a track.
- Editable in Effect Controls: text, font, size, bold, italic, colour, outline (width + colour),
  drop shadow, background box, alignment, centre X / Y, placement presets.
- Sizes are fractions of the frame, so a title looks the same at any resolution.
- Qt rasterizer with HarfBuzz shaping, so Hindi / Devanagari renders correctly.
- Titles take opacity, blend mode, transitions, fades and keyframes like any video clip.
- **Captions:** File > Import Captions (SRT) places every cue as a title clip on a new track "CC" at the top
  (bottom-centre, with a background box; edit text and style like any title). Reads UTF-8 (incl. Hindi), CRLF,
  "," or "." milliseconds, strips `<i>` / `{\an8}` markers, trims overlaps. Captions are burned in on export.
  (tested) There is no speech-to-text yet.

## Playback

- **J / K / L:** J plays backwards, K stops, L plays forwards; press J or L again for 2x, 4x, 8x. At 1x forwards the sound plays
  as usual. At every other speed (and backwards) the picture follows a clock and there is **no sound**, and the frames the
  decoder cannot keep up with are skipped. Backwards playback of long-GOP footage is as fast as scrubbing back (see Known limits
  in STATUS.md); use proxies for smooth reverse.
- Space play / pause, Left / Right step a frame, Shift+Left / Right jump 1 second, Home / End.
- Audio device clock is the master clock; if decoding falls behind, frames are skipped so picture
  never drifts from sound.
- Stereo level meter, timecode and duration display.
- CPU decoding by default (measured faster on the target PC); "Use GPU Decoding" is a Playback menu option.
- **Proxies:** Playback > Create Proxies for Large Clips makes a 540p, intra-only H.264 copy of every clip taller
  than 720 px in the background (kept in the app's local data folder, one per file). Playback > Use Proxies plays
  and scrubs those copies; every frame keeps its time and the colours match the original (tested). Export always
  reads the originals. Proxies carry no sound; sound always comes from the original.
- View > Safe Margins and Social Zones: action-safe (93 %) and title-safe (90 %) guides, plus shaded zones that
  Reels / Shorts / TikTok cover with their own buttons on vertical frames.
- Format presets for YouTube 4K / HD, Reels / Shorts (9:16), Instagram Square and Portrait, Cinema.

## GPU preview (Playback > Use GPU Compositing)

While you play or scrub, frames with real work in them are drawn on the graphics card instead of the CPU: scaling and
YUV-to-RGB conversion (8 and 10 bit, Rec.709 / 601 / 2020 matrices, limited and full range), colour correction, .cube LUTs
(1D and 3D), curves, chroma key, frame blending, stabiliser warp, rotation, opacity, all nine blend modes (also in linear
light), transitions (dissolve, wipes, dips), titles and the file's own rotation. The CPU still opens the files and plans
the frame (`PreviewRenderer::plan`); the GPU draws it (`src/gpu/GpuPreview`, OpenGL 3.3, off-screen, read back into the
same image the viewer already shows, so scopes and screenshots are unchanged).

- Plain clips (one layer, no effects) stay on the CPU: nothing to compute, and it is faster there.
- HDR sources, optical flow, pictures with alpha (PNG, ProRes 4444) and other pixel formats are prepared on the CPU and
  handed to the GPU as finished layers, so nothing is ever left out of the picture.
- If the graphics card or driver cannot do it, the preview quietly stays on the CPU. Export never uses this path.
- On laptops with two graphics cards CineLens asks Windows for the fast one.
- The GPU filters differently from the CPU when it scales (mip-mapped instead of swscale): on flat areas the pictures are
  identical, on one-pixel lines and checkerboards they can differ at the edges.
- Dev options: `--no-gpu-compositing`, `--demo-effects <file.cube>`.

## Export

Export dialog (Ctrl+E) with these presets:

| Preset | Use |
|---|---|
| ProRes 422 HQ (10-bit) | master |
| ProRes 4444 | master with transparency (alpha) |
| DNxHR HQX (10-bit) | master |
| H.264 (x264, CRF 16, slow) | YouTube / social |
| H.265 / HEVC 10-bit (x265, CRF 18) | smaller files |
| AV1 10-bit (SVT-AV1, CRF 22) | smallest files |
| HDR10 (H.265 10-bit, PQ, BT.2020) | HDR delivery (YouTube HDR, TVs, phones) |
| HLG (H.265 10-bit, BT.2020) | HDR that falls back gracefully on SDR screens |
| FFV1 lossless + FLAC | archive |

The NVENC presets (H.264 and H.265 on an NVIDIA graphics card) are not listed on their own: H.264 and H.265 have an
**Encoder** box with CPU (the default: smallest file for a given picture) and GPU (faster, bigger file for the same
quality). The box is greyed out for formats with no GPU encoder (ProRes, DNxHR, FFV1, AV1, HDR10, HLG) and when the PC
cannot run NVENC; the choice is remembered, and a project that remembered an NVENC preset from an older version
comes back as H.264 / H.265 with the GPU encoder.

Export dialog options (all tested):

- **Estimate size and time** (button): encodes three slices of about two seconds spread over the chosen range with the
  chosen preset and options (a timeline of 6 s or less is encoded whole, so the answer is exact), then scales up the
  size and the time. The fixed start-up cost of an export (opening the encoder and the files) is measured with a one-frame
  export and counted once, not once per slice. Loudness work is not included (it adds a short measuring pass). Measured on
  a 24 s timeline at 960x540 against the real export: size +2 % (H.264), +3 % (H.265), +2 % (ProRes), +4 % (NVENC);
  time +36 % (H.264: x264 needs more than 60 frames to get all its threads busy), +20 % (H.265), +5 % (ProRes),
  +8 % (NVENC). The estimate clears when a setting changes. (tested)

- **Range:** whole timeline, or between the In and Out marks (I / O keys, Ctrl+Shift+X clears; shown on the
  ruler; saved in the project). Sound covers the same part.
- **Size:** same as the timeline, 75 / 50 / 25 %, or 3840 / 2560 / 1920 / 1280 / 854 px wide. Positions and
  titles scale with it.
- **Quality:** the CRF / CQ value of x264, x265, SVT-AV1 and NVENC presets is editable (lower = better).
  ProRes, DNxHR and FFV1 have a fixed quality.
- **Rate control:** constant quality (the default, best picture per megabyte) or a **target bit rate** (0.2-400 Mbit/s) for
  deliveries that ask for a rate or a file size; the dialog shows the expected size. One pass: average bit rate with a cap of
  1.5x (H.264 / HEVC / NVENC). Measured on a 6 s clip: 800 kbit/s target -> 781, 2400 -> 2355 (within 3 %). A hard scene can get
  less than it needs; for exact sizes on difficult material a two-pass mode would be needed (not built).
- **Audio bit rate** for the AAC presets: 96 / 128 / 192 / 256 / 320 kbit/s.
- **Loudness:** Off, -14 LUFS (online video), -16 LUFS (podcasts), -23 LUFS (EBU R128 broadcast). The sound is
  measured first (ITU-R BS.1770-4 K-weighting, gated, accurate to 0.01 LU on a reference tone), then brought to the
  target by one constant gain plus the true-peak limiter below. The gain is searched so the loudness AFTER limiting
  lands on the target (within 0.05 LU; the exported file measures what the dialog reports). If reaching the target
  would need more than about 10 dB of limiting, the gain is held back and the dialog says the target was not reached.
- **True-peak limiter** ("Limit peaks to -1 dBTP", always on with a loudness target): peaks are found with 4x
  oversampling (ITU-R BS.1770-4), so peaks between samples that clip a DAC or a codec are caught. Look-ahead design
  (5 ms): the gain a peak needs is found ahead of time, the lowest need over the window is taken and smoothed by a
  moving average of the same length, which guarantees the gain is never above what any peak in the window needs;
  release 150 ms. Both channels share one gain, so the stereo image does not move. Checked by an independent 32x
  oversampling measure: a signal with peaks near +9 dBFS leaves at -1.03 dBTP. Sound that stays under the ceiling
  passes bit-for-bit (only delayed, and the delay is removed). Chunk size makes no difference. (tested)

Quality pipeline (measured, see `windows-app/README.md`):

- Untouched frames take a pass-through path, bit-identical to encoding the source directly with
  FFmpeg for 4:2:0 delivery formats.
- Everything else is composited in 32-bit float RGB, Rec.709 gamma space, with error-diffusion
  dithering to the output depth. Chroma up: spline36; chroma down for 4:2:2 / 4:4:4: point (exact round trip).
- Output tagged BT.709 (primaries, transfer, matrix, limited range, chroma siting) with a `colr` atom in MOV/MP4.
- Progress with cancel; a cancelled or failed export removes the partial file.
- Audio mixed at 48 kHz float (mono sources play on both channels).

## Interface

- Dark theme, custom icon set, left tabs MEDIA / EFFECT CONTROLS, viewer, timeline.
- Help > Keyboard Shortcuts, Help > About.

## Tests

`cinelens_selftest` checks: frame-accurate seeking in random order through B-frames, sample-accurate
audio reads, every export preset (frame count, pixel format, size, colour tags, audio), delete and
ripple delete, editing functions, speed / audio stretch, effects (opacity, blend, keyframes, fades),
transitions.

`cinelens_previewbench <media-dir> [viewerW viewerH]` times every preview effect in milliseconds per frame (CPU path).

`cinelens_gputest <media-dir> [viewerW viewerH]` draws 50 frames both ways, on the CPU and on the graphics card, and compares
them: single layers, every effect, all nine blend modes, linear light, keying, every transition at its start, middle and end,
rotated phone clips, stills, a 4K 10-bit clip, ProRes 4:2:2 and the stabiliser. A scenario passes when the mean difference
is at most 2 / 255 and at most 8 % of pixels differ by more than 12 (hard edges and fine checkerboards filter differently on
the GPU). It also prints CPU and GPU time per frame. Set `CL_DUMP=1` to write the pictures of every scenario as .ppm files.
