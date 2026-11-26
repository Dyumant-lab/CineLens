# Builds awkward-but-realistic variants of real footage for cinelens_realtest.
#
#   tools\make-real-variants.ps1 -Source D:\CineLens-Media\real\sintel_trailer-1080p.mp4 -OutDir D:\CineLens-Media\real-variants
#
# AAC is encoded with -aac_pns 0: FFmpeg's noise substitution makes the decoded noise differ after any seek in every player.
# The source should be real camera-like footage with sound. Each variant is a few seconds long and stresses one
# thing that phones, cameras and editors really produce: variable frame rate, rotation flags, 10-bit HEVC, HLG tags,
# odd sizes, odd frame rates, interlacing, long GOPs, 4K, and unusual audio (mono 44.1 kHz, 5.1, low-bitrate MP3, Opus).
param(
    [Parameter(Mandatory)] [string] $Source,
    [Parameter(Mandatory)] [string] $OutDir,
    [string] $Ffmpeg = "D:\dev\ffmpeg\bin\ffmpeg.exe",
    [double] $Start = 8,
    [double] $Seconds = 8,
    [switch] $Force
)
$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force $OutDir | Out-Null
$in = @("-ss", $Start, "-t", $Seconds, "-i", $Source)

function Make([string]$name, [string[]]$ff) {
    $out = Join-Path $OutDir $name
    if ((Test-Path $out) -and -not $Force) { Write-Host "have  $name"; return }
    Write-Host "make  $name"
    & $Ffmpeg -v error -y @in @ff $out
    if ($LASTEXITCODE -ne 0) { Write-Host "  FAILED: $name" -ForegroundColor Red; Remove-Item $out -ErrorAction SilentlyContinue }
}

$x264 = @("-c:v", "libx264", "-crf", "20", "-preset", "veryfast", "-pix_fmt", "yuv420p")
$aac = @("-c:a", "aac", "-aac_pns", "0", "-b:a", "128k")

# --- picture
Make "vfr_phone.mp4"        ($x264 + @("-vf", "select='gt(random(0)\,0.22)'", "-fps_mode", "vfr") + $aac)
Make "fps_2997.mp4"         ($x264 + @("-vf", "fps=30000/1001") + $aac)
Make "fps_5994.mp4"         ($x264 + @("-vf", "fps=60000/1001") + $aac)
Make "fps_25.mp4"           ($x264 + @("-vf", "fps=25") + $aac)
Make "odd_1918x1078.mp4"    ($x264 + @("-vf", "scale=1918:1078") + $aac)
Make "vertical_1080x1920.mp4" ($x264 + @("-vf", "crop=608:1080,scale=1080:1920") + $aac)
Make "cinema_1920x800.mp4"  ($x264 + @("-vf", "crop=1920:800") + $aac)
Make "sd_720x576_pal.mp4"   ($x264 + @("-vf", "scale=720:576", "-r", "25") + $aac)
Make "uhd_3840x2160.mp4"    (@("-c:v", "libx264", "-crf", "22", "-preset", "veryfast", "-pix_fmt", "yuv420p", "-vf", "scale=3840:2160") + $aac)
Make "longgop_g600.mp4"     ($x264 + @("-g", "600", "-bf", "5") + $aac)
Make "allintra.mp4"         ($x264 + @("-g", "1") + $aac)
Make "interlaced_tff.mp4"   (@("-c:v", "libx264", "-crf", "20", "-preset", "veryfast", "-pix_fmt", "yuv420p", "-vf", "tinterlace=interleave_top", "-flags", "+ilme+ildct", "-top", "1") + $aac)
Make "hevc_10bit.mp4"       (@("-c:v", "libx265", "-crf", "22", "-preset", "veryfast", "-pix_fmt", "yuv420p10le", "-tag:v", "hvc1", "-x265-params", "log-level=error") + $aac)
Make "hevc_hlg_tagged.mp4"  (@("-c:v", "libx265", "-crf", "22", "-preset", "veryfast", "-pix_fmt", "yuv420p10le", "-tag:v", "hvc1", "-x265-params", "log-level=error",
                              "-colorspace", "bt2020nc", "-color_primaries", "bt2020", "-color_trc", "arib-std-b67") + $aac)
Make "vp9.webm"             @("-c:v", "libvpx-vp9", "-crf", "34", "-b:v", "0", "-deadline", "realtime", "-cpu-used", "6", "-c:a", "libopus", "-b:a", "96k")
Make "prores_422.mov"       @("-c:v", "prores_ks", "-profile:v", "2", "-pix_fmt", "yuv422p10le", "-c:a", "pcm_s16le")
Make "mpeg2_ts.mpg"         @("-c:v", "mpeg2video", "-b:v", "8M", "-pix_fmt", "yuv420p", "-c:a", "ac3", "-b:a", "192k")

# --- rotation flag (a phone held upright): copy the streams, only the display matrix changes
$rot = Join-Path $OutDir "rotated_90_flag.mp4"
if (-not (Test-Path $rot)) {
    Write-Host "make  rotated_90_flag.mp4"
    & $Ffmpeg -v error -y -ss $Start -t $Seconds -display_rotation:v 90 -i $Source -c copy $rot
}

# --- sound
Make "audio_mono_44100.mp4"  ($x264 + @("-c:a", "aac", "-aac_pns", "0", "-ac", "1", "-ar", "44100", "-b:a", "64k"))
Make "audio_51.mp4"          ($x264 + @("-af", "pan=5.1|FL=FL|FR=FR|FC=0.7*FL+0.7*FR|LFE=0.3*FL+0.3*FR|BL=FL|BR=FR", "-c:a", "aac", "-aac_pns", "0", "-b:a", "384k"))
Make "audio_mp3_lowrate.mp4" ($x264 + @("-c:a", "libmp3lame", "-ar", "22050", "-b:a", "48k"))
Make "audio_mp3_44100.mp4"   ($x264 + @("-c:a", "libmp3lame", "-ar", "44100", "-b:a", "96k"))
Make "audio_opus.mkv"        ($x264 + @("-c:a", "libopus", "-b:a", "96k"))
Make "audio_ac3_32000.mkv"   ($x264 + @("-c:a", "ac3", "-ar", "32000", "-b:a", "192k"))
# sound that starts 0.42 s after the picture (a container offset, as a camera or screen recorder writes it)
$late = Join-Path $OutDir "audio_late_start.mp4"
if ((-not (Test-Path $late)) -or $Force) {
    Write-Host "make  audio_late_start.mp4"
    & $Ffmpeg -v error -y -ss $Start -t $Seconds -i $Source -itsoffset 0.42 -ss $Start -t $Seconds -i $Source -map 0:v -map 1:a -c:v libx264 -crf 20 -preset veryfast -pix_fmt yuv420p -c:a aac -aac_pns 0 -b:a 128k $late
}
Make "audio_8000.mp4"        ($x264 + @("-c:a", "aac", "-aac_pns", "0", "-ar", "8000", "-b:a", "24k"))
Make "audio_96000.mkv"       ($x264 + @("-c:a", "flac", "-ar", "96000"))
# --- camcorder / older containers (AVCHD is H.264 + AC-3 in MPEG-TS)
Make "avchd_ac3.mts"        @("-c:v", "libx264", "-crf", "20", "-preset", "veryfast", "-pix_fmt", "yuv420p", "-c:a", "ac3", "-b:a", "256k", "-f", "mpegts")
Make "dvb_mp2.ts"           @("-c:v", "mpeg2video", "-b:v", "6M", "-pix_fmt", "yuv420p", "-c:a", "mp2", "-b:a", "192k", "-f", "mpegts")
Make "xvid_mp3.avi"         @("-c:v", "mpeg4", "-q:v", "4", "-pix_fmt", "yuv420p", "-c:a", "libmp3lame", "-b:a", "128k")
Make "dv_like_pcm.mov"      @("-c:v", "mjpeg", "-q:v", "3", "-pix_fmt", "yuvj422p", "-c:a", "pcm_s16le")
Write-Host "done: $OutDir"
