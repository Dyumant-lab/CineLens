// Everything the page says lives here. Each claim comes from docs/FEATURES.md and docs/STATUS.md:
// features are covered by automated tests and the numbers are measured. No claim without a test.

export const features = [
  {
    group: 'Editing',
    rows: [
      ['Timeline', 'Multi-track video and audio. Selection, Ripple, Rolling, Slip, Rate Stretch, Razor, Pen and Type tools. Linked clips, snapping, lock, hide, mute and solo, undo and redo.'],
      ['Cuts', 'Video cuts land on the frame and audio cuts on the sample, checked on real films and on phone and camera footage.'],
      ['Speed', '1% to 10,000%, reverse and speed ramps. Pitch-preserving stretch or tape-style varispeed per clip. Frame blending and optical-flow slow motion.'],
      ['Workflow', 'Markers, Insert and Overwrite, Lift and Extract between In and Out marks, J / K / L shuttle, proxies for heavy footage.'],
      ['Titles', 'Fonts, outline, shadow and background box. Real text shaping, so Hindi and other complex scripts render correctly. SRT captions burn in on export.'],
      ['Projects', 'Autosave every minute, crash recovery, relinking of moved media, offline placeholders. Project files are plain JSON.'],
    ],
  },
  {
    group: 'Picture',
    rows: [
      ['Colour', 'Correction controls, .cube LUTs with tetrahedral interpolation, and master, red, green and blue curves with a graph editor.'],
      ['Scopes', 'Waveform, RGB parade, vectorscope and histogram beside the viewer.'],
      ['Compositing', 'Nine blend modes, keyframed opacity, position, scale and volume, PNG transparency, optional linear-light mixing, chroma key.'],
      ['Transitions', 'Cross dissolve, dip to black, dip to white and wipes, with adjustable length.'],
      ['Motion', 'A stabiliser with smoothing and auto-scale, one-point tracking that bakes editable keyframes, and auto reframe for vertical video.'],
      ['HDR', 'HDR10 and HLG footage in, HDR10 and HLG files out, with the mastering metadata set.'],
    ],
  },
  {
    group: 'Audio',
    rows: [
      ['Loudness', 'Normalise to -14 LUFS (online video), -16 (podcasts) or -23 (EBU R128 broadcast) per ITU-R BS.1770-4.'],
      ['Limiter', 'A four-times oversampled true-peak limiter keeps peaks under -1 dBTP. Sound that stays below the ceiling passes bit for bit.'],
      ['Clean-up', 'Per-clip equaliser with a graph editor, and noise reduction that learns the noise from the clip itself.'],
      ['Fades', 'Edge fades on any clip and keyframed volume.'],
    ],
  },
]

export const pipeline = [
  ['Decode', 'Source frames are read on the CPU by default, which measured faster than GPU decoding on the test PC. GPU decoding is a menu option.'],
  ['Pass through', 'A frame you did not touch is not re-processed. For 4:2:0 delivery formats the result is bit-identical to encoding the source directly with FFmpeg.'],
  ['Composite', 'Everything else is mixed in 32-bit float RGB, in Rec.709 gamma space or optionally in linear light.'],
  ['Dither', 'Error-diffusion dithering down to the output bit depth, so gradients and skies do not band.'],
  ['Encode', 'ProRes, DNxHR, H.264, H.265, AV1 and FFV1 on the CPU. H.264 and H.265 can also use an NVIDIA graphics card.'],
  ['Tag', 'Primaries, transfer, matrix, range and chroma siting are written correctly: BT.709 for SDR, BT.2020 for HDR10 and HLG.'],
]

export const formats = [
  ['ProRes 422 HQ', '10-bit 4:2:2', 'Fixed quality', 'Master'],
  ['ProRes 4444', '10-bit 4:4:4 with alpha', 'Fixed quality', 'Master with transparency'],
  ['DNxHR HQX', '10-bit 4:2:2', 'Fixed quality', 'Master for Avid and broadcast'],
  ['H.264', '8-bit 4:2:0', 'Constant quality or bit rate', 'Delivery, social'],
  ['H.265 / HEVC', '10-bit 4:2:0', 'Constant quality or bit rate', 'Smaller delivery files'],
  ['AV1', '10-bit 4:2:0', 'Constant quality or bit rate', 'Smallest files'],
  ['HDR10, HLG', '10-bit, BT.2020', 'Constant quality', 'HDR delivery'],
  ['FFV1 with FLAC', 'Lossless', 'Lossless', 'Archive'],
]

export const checks = [
  ['Engine self-test', '520 checks, 0 failures', 'Frame and sample accuracy, every export preset, editing tools, colour, LUTs, curves, scopes, audio effects, stabiliser, tracking, HDR, frame-rate conversion.'],
  ['Graphics card against CPU', '50 of 50 agree', 'Fifty preview frames drawn by the CPU and by the graphics card are compared.'],
  ['Real footage', '34 files, 0 failures', 'Three Blender films and 31 phone, camera and odd-format variants: seeking, colour against FFmpeg, audio jumps, export length and sync, memory over a long run.'],
  ['By hand', 'Three rounds', 'The real app driven with mouse and keyboard; results are recorded in the project docs.'],
]

export const measured = [
  ['Target bit rate', 'A target of 800 kbit/s produced 781; 2,400 produced 2,355, within 3%.'],
  ['Loudness', 'The exported file lands within 0.05 LU of the chosen target, and it measures what the dialog reports.'],
  ['True peak', 'A signal with peaks near +9 dBFS leaves the limiter at -1.03 dBTP, checked with an independent 32x oversampling measure.'],
  ['HDR10', 'A PQ 58% clip exported as HDR10 decodes at luma code 572.00; the source is 572.'],
  ['Size estimate', 'The estimate of an export is within 2% to 4% of the real file size. Time is within 5% to 36%, high for x264 on short samples.'],
  ['Known limits', 'MPEG-PS files can be one frame off, MKV timing is accurate to 1 ms, and AC-3 audio carries its own dither. All three are listed in the docs.'],
]

export const shots = [
  {
    id: 'editor',
    src: './shots/editor.png',
    alt: 'CineLens main window: Effect Controls, viewer, waveform scope and a four-track timeline',
    caption: 'Fig. 1. Effect Controls, viewer, waveform and a multi-track timeline in one window.',
  },
  {
    id: 'scopes',
    src: './shots/scopes.png',
    alt: 'CineLens showing an RGB parade scope next to the viewer',
    caption: 'Fig. 2. RGB parade beside the viewer. Waveform, vectorscope and histogram are one click away.',
  },
  {
    id: 'export',
    src: './shots/export.png',
    alt: 'CineLens Export dialog with format, encoder, size, rate control, loudness and a size and time estimate',
    caption: 'Fig. 3. Export: choose the CPU or GPU encoder, then estimate the size and time from your own timeline.',
  },
]

export const status = {
  done: [
    'Multi-track editor, speed, titles, compositing',
    'Colour, LUTs, curves, scopes',
    'Stabiliser, tracking, auto reframe',
    'Audio EQ, noise reduction, loudness, true-peak limiter',
    'HDR10 and HLG in and out',
    'Project save, autosave, crash recovery',
    'GPU preview compositing',
    'Export encoder choice and size estimate',
    'Windows installer and portable zip',
  ],
  now: [
    'Hand-testing the newest panels',
    'Export-quality audit against reference encodes',
    'Interface improvement round',
    'Testing the installer on more PCs',
    'Code signing',
  ],
  next: [
    'Source monitor with its own In and Out',
    'Export queue',
    'Speech-to-text captions, Hindi included',
    'Multiple and nested sequences',
    'Masks, crop, blur, sharpen',
    'Screen recording',
  ],
}

export const faq = [
  ['Is CineLens free?', 'Yes. It is open source under the GNU GPL v3. There is no subscription, watermark or account.'],
  ['Where do I download it?', 'In the Download section above: an installer and a portable zip, each with its SHA-256 checksum. This is an early 0.1 release.'],
  ['Why does Windows warn me when I run the installer?', 'The installer is not code-signed yet, so Windows SmartScreen shows "unknown publisher". That is not a verdict that anything is wrong with it. You can compare the file with the checksum on this page, read the source code, and scan it on VirusTotal. Signing is planned.'],
  ['Which systems does it run on?', 'Windows 10 and 11, 64-bit. Other platforms are on the longer-term list; the first goal is to finish each feature properly on one.'],
  ['Do I need a powerful graphics card?', 'No. Editing and export work on the CPU. An NVIDIA card adds optional fast H.264 and H.265 encoding and a GPU-assisted preview for heavy effects. On the test PC the GPU encoder made a larger file than the CPU encoder at the same setting, so the CPU is the default for final exports.'],
  ['How does it compare with Kdenlive, Shotcut or DaVinci Resolve?', 'Those are more mature and have far more features. CineLens puts export quality and a Premiere-style workflow ahead of a long feature list. It started in October 2026.'],
  ['What is missing?', 'Speech-to-text captions, screen recording, multiple and nested sequences, masks, and an export queue. They are listed under Roadmap.'],
  ['Why GPL?', 'It allows the best open encoders, x264, x265 and Rubber Band, to be built in, and it keeps the editor free for everyone who uses it.'],
]

// Where the source code is published (a link, or null while there is none). The GPL entitles everyone who receives
// the program to the source, so set this before the downloads go live.
export const sourceUrl = null

// A VirusTotal report for the current release (a link, or null). Add it after scanning the files.
export const scanUrl = null

export const builtWith =['Qt 6', 'FFmpeg', 'x264', 'x265', 'SVT-AV1', 'Rubber Band', 'HarfBuzz']
