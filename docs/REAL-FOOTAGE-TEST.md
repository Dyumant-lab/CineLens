# Real-footage test

Synthetic clips (the ones `cinelens_selftest` uses) are exact but too clean. Real films and phone-style files break
editors in other ways: untagged colours, B-frames, priming packets, odd containers. `cinelens_realtest` checks CineLens
on those.

## The footage (kept out of the repository)

Three real films from the Blender Foundation, licensed CC BY 3.0 (credit: "(c) Blender Foundation | www.blender.org"):

| File | Why it is useful |
|---|---|
| `tears_of_steel_720p.mov` | 1280x534 cinema crop, untagged, MP3 at 44.1 kHz (found two real bugs) |
| `sintel_trailer-1080p.mp4` | 1080p24, AAC, strong colour |
| `bbb_sunflower_1080p_60fps_normal.mp4` | 1080p60, long GOP, MP3 + AC-3 5.1 tracks |

Download (about 750 MB) into `D:\CineLens-Media\real`:

```
https://download.blender.org/demo/movies/ToS/tears_of_steel_720p.mov
https://download.blender.org/durian/trailer/sintel_trailer-1080p.mp4
https://download.blender.org/demo/movies/BBB/bbb_sunflower_1080p_60fps_normal.mp4.zip   (unzip it)
```

Then build the awkward variants (31 files, 8 s each, from the Sintel trailer):

```
tools\make-real-variants.ps1 -Source D:\CineLens-Media\real\sintel_trailer-1080p.mp4 -OutDir D:\CineLens-Media\real-variants
```

Picture: variable frame rate, 23.976 / 25 / 29.97 / 59.94 fps, 1918x1078, vertical 1080x1920, cinema 1920x800, PAL SD,
UHD, long GOP, all-intra, interlaced, 10-bit HEVC, HLG-tagged HEVC, VP9, ProRes, MPEG-2, a rotation flag.
Sound: mono 44.1 kHz, 5.1, MP3 at 22.05 and 44.1 kHz, Opus, AC-3 at 32 kHz, 8 kHz, 96 kHz FLAC, a late start,
AVCHD (H.264 + AC-3 in MPEG-TS), DVB (MPEG-2 + MP2), AVI (MPEG-4 + MP3), motion-JPEG with PCM.
(AAC is written with `-aac_pns 0`: FFmpeg's noise substitution decodes differently after any jump, in every player.)

## Running it

```
build-release\cinelens_realtest.exe <media-dir> <work-dir> D:\dev\ffmpeg\bin\ffmpeg.exe [--quick] [--soak <seconds>]
```

`--quick` skips the export. `--soak 240` instead drives the preview renderer for four minutes over all clips (random
jumps and runs of frames, with a half-size, 70 % opaque, Multiply, graded layer on top) and reports memory growth.

## What is checked, per file

1. **Probe**: size, rate, codec, rotation, sound found.
2. **Seeking**: 90 random jumps and 40 steps backwards give exactly the pictures that playing on gives. Decode speed is printed.
3. **Scrubbing speed**: time to the picture after a jump to a random place (slowest 5 % must be under 700 ms).
4. **Colour**: CineLens' picture against an independent decode by `ffmpeg.exe` (PSNR above 36 dB; real footage gives 40-75 dB).
   A wrong matrix or range gives under 30 dB. Skipped for variable frame rate, rotated and non-square-pixel files.
5. **Sound**: 120 random jumps plus the first three seconds block by block (each as a jump from the far end) must give the
   sound that playing on gives. Differences are sorted into: exact, a timing offset (Matroska rounds to 1 ms; limit 1 ms),
   codec noise (AC-3 dither, 28-40 dB below the sound), or a real fault.
6. **Export** of 4 s from the middle (H.264): frame count, size, Rec.709 tags, sound starts with the picture, sound and picture
   have the same length, exported picture against the source picture (PSNR above 34 dB; measured 43-65 dB).

## Results on 2026-10-18

34 files, 0 failures. One documented limit: MPEG program streams (`.mpg`), where libavformat itself puts the first sound
after a jump a frame off. Scrubbing: 150 ms typical (slowest 300 ms) on 1080p60, 74 ms on 1080p24.

Soak (`--soak 300`, three real films, random jumps and runs of frames, graded Multiply layer on top): 12 942 frames, slowest
433 ms, memory flat at 1482 MB over the second half (+0 MB). Memory steps up once per clip when its decoder is first opened,
so growth is measured only after every clip has been touched.

Bugs this test found, now fixed (details in `STATUS.md`): untagged cinema-crop HD decoded with the SD colour matrix;
44.1 kHz sound not exact after a jump; the first ~500 samples of AAC wrong after a jump back to the start.
