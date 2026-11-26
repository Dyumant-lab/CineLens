# Generates the clips used by cinelens_selftest.
# Usage: powershell -File tools\make-test-media.ps1 [-Out D:\CineLens-Media\test]
param(
    [string]$Out = 'D:\CineLens-Media\test',
    [string]$FFmpeg = 'D:\dev\ffmpeg\bin\ffmpeg.exe'
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null

function Run([string[]]$ffArgs) {
    & $FFmpeg -hide_banner -loglevel error -y @ffArgs
    if ($LASTEXITCODE -ne 0) { throw "ffmpeg failed: $ffArgs" }
}

# Frame-index clips: luma of frame N is (N*7) % 256. Lossless H.264 with B-frames and
# 48-frame GOPs, so seeking has to decode through reordered frames.
foreach ($r in @(@{n = '25fps'; rate = '25'}, @{n = '2997fps'; rate = '30000/1001'})) {
    Run @('-f', 'lavfi', '-i', "nullsrc=s=320x240:r=$($r.rate):d=12,format=yuv420p,geq=lum='mod(N*7,256)':cb=128:cr=128",
          '-c:v', 'libx264', '-qp', '0', '-g', '48', '-bf', '3', '-pix_fmt', 'yuv420p', "$Out\index_$($r.n)_h264.mp4")
}

# Audio ramps: sample n is (n % 1000) / 1000.
Run @('-f', 'lavfi', '-i', "aevalsrc='mod(n,1000)/1000':s=48000:d=10", '-c:a', 'pcm_f32le', "$Out\ramp_48k.wav")
Run @('-f', 'lavfi', '-i', 'testsrc2=size=640x360:rate=25:duration=10', '-f', 'lavfi', '-i', "aevalsrc='mod(n,1000)/1000':s=48000:d=10",
      '-c:v', 'libx264', '-crf', '20', '-pix_fmt', 'yuv420p', '-c:a', 'pcm_f32le', "$Out\ramp_48k_with_video.mov")

# Beep train for speed tests: a 20 ms 1 kHz beep at the start of every second.
Run @('-f', 'lavfi', '-i', "aevalsrc='if(lt(mod(t,1),0.02),0.8*sin(2*PI*1000*t),0)':s=48000:d=10:c=stereo", '-c:a', 'pcm_f32le', "$Out\beeps_48k.wav")

# Solid colours for blend tests, and a left-red/right-blue clip tagged as rotated like phone video.
foreach ($col in 'red', 'blue') {
    Run @('-f', 'lavfi', '-i', "color=$($col):s=320x240:r=30:d=3", '-vf', 'format=gbrp,zscale=tin=709:pin=709:min=gbr:rin=full:m=709:t=709:p=709:r=limited,format=yuv444p', '-c:v', 'libx264', '-qp', '0',
          '-color_primaries', 'bt709', '-color_trc', 'bt709', '-colorspace', 'bt709', "$Out\$($col)_320x240.mp4")
}
Run @('-f', 'lavfi', '-i', 'color=red:s=160x240:r=30:d=3', '-f', 'lavfi', '-i', 'color=blue:s=160x240:r=30:d=3',
      '-filter_complex', '[0][1]hstack,format=yuv420p', '-c:v', 'libx264', '-crf', '10', "$Out\redleft_blueright_320x240.mp4")
Run @('-display_rotation', '-90', '-i', "$Out\redleft_blueright_320x240.mp4", '-c', 'copy', "$Out\rotated_cw90.mp4")
Run @('-display_rotation', '90', '-i', "$Out\redleft_blueright_320x240.mp4", '-c', 'copy', "$Out\rotated_ccw90.mp4")

# Realistic source: 1080p 29.97 H.264 with stereo AAC.
Run @('-f', 'lavfi', '-i', 'testsrc2=size=1920x1080:rate=30000/1001:duration=6', '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=48000:duration=6',
      '-c:v', 'libx264', '-preset', 'medium', '-crf', '12', '-pix_fmt', 'yuv420p', '-color_primaries', 'bt709', '-color_trc', 'bt709',
      '-colorspace', 'bt709', '-c:a', 'aac', '-b:a', '256k', '-ac', '2', "$Out\src_1080p2997_h264.mp4")

# 10-bit 4:2:2 ProRes source for measuring pipeline transparency.
Run @('-f', 'lavfi', '-i', 'testsrc2=size=1920x1080:rate=25:duration=4', '-f', 'lavfi', '-i', 'sine=frequency=1000:sample_rate=48000:duration=4',
      '-vf', 'format=yuv422p10le', '-c:v', 'prores_ks', '-profile:v', 'hq', '-color_primaries', 'bt709', '-color_trc', 'bt709',
      '-colorspace', 'bt709', '-c:a', 'pcm_s24le', "$Out\src_1080p25_prores422.mov")

# Green screen: left half pure green (the "screen"), right half pure red (the "subject").
Run @('-f', 'lavfi', '-i', 'color=lime:s=160x240:r=30:d=3', '-f', 'lavfi', '-i', 'color=red:s=160x240:r=30:d=3',
      '-filter_complex', '[0][1]hstack,format=gbrp,zscale=tin=709:pin=709:min=gbr:rin=full:m=709:t=709:p=709:r=limited,format=yuv444p',
      '-c:v', 'libx264', '-qp', '0', '-color_primaries', 'bt709', '-color_trc', 'bt709', '-colorspace', 'bt709', "$Out\greenscreen_320x240.mp4")

# Still pictures: a PNG that is opaque green on its left half and transparent on its right half,
# and a plain blue JPEG.
Run @('-f', 'lavfi', '-i', "color=c=lime:s=320x240,format=rgba,geq=r='r(X,Y)':g='g(X,Y)':b='b(X,Y)':a='if(lt(X,160),255,0)'",
      '-frames:v', '1', "$Out\still_halfalpha.png")
Run @('-f', 'lavfi', '-i', 'color=c=blue:s=320x240', '-frames:v', '1', '-q:v', '1', "$Out\still_blue.jpg")

# A palette PNG (pal8) with a transparent palette entry: the right half must stay clear.
# (A plain -pix_fmt pal8 would drop the alpha: build the palette with a reserved transparent entry.)
Run @('-i', "$Out\still_halfalpha.png", '-vf', 'split[a][b];[a]palettegen=reserve_transparent=1[p];[b][p]paletteuse=alpha_threshold=128',
      '-frames:v', '1', "$Out\still_pal8alpha.png")

# A JPEG stored landscape (left red, right blue, 240x160) with the EXIF orientation "rotate 90 clockwise to view" (6),
# as phones write photos. Shown correctly it is 160x240 with red on top and blue below. The EXIF block is
# spliced in right after the JPEG start marker.
Run @('-f', 'lavfi', '-i', "color=c=red:s=240x160,format=rgb24,geq=r='if(lt(X,120),255,0)':g=0:b='if(lt(X,120),0,255)'",
      '-frames:v', '1', '-q:v', '1', "$Out\still_plain_lr.jpg")
$jpegBytes = [System.IO.File]::ReadAllBytes("$Out\still_plain_lr.jpg")
$exif = [byte[]](0xFF, 0xE1, 0x00, 0x22, 0x45, 0x78, 0x69, 0x66, 0x00, 0x00,       # APP1 "Exif"
                 0x49, 0x49, 0x2A, 0x00, 0x08, 0x00, 0x00, 0x00,                   # TIFF header, little endian, IFD at 8
                 0x01, 0x00, 0x12, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, # 1 entry: Orientation = 6
                 0x00, 0x00, 0x00, 0x00)                                           # no next IFD
$withExif = New-Object byte[] ($jpegBytes.Length + $exif.Length)
[Array]::Copy($jpegBytes, 0, $withExif, 0, 2)
[Array]::Copy($exif, 0, $withExif, 2, $exif.Length)
[Array]::Copy($jpegBytes, 2, $withExif, 2 + $exif.Length, $jpegBytes.Length - 2)
[System.IO.File]::WriteAllBytes("$Out\still_exif6.jpg", $withExif)
Remove-Item "$Out\still_plain_lr.jpg"

Write-Host "Test media written to $Out"
