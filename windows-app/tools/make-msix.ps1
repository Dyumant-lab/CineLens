# Builds an MSIX package for the Microsoft Store from the staged release folder made by package.ps1.
# Usage:
#   powershell -File tools\make-msix.ps1 -IdentityName "<Package/Identity/Name>" -Publisher "CN=<GUID>" -PublisherDisplayName "<name>"
# Take the three values from Partner Center > CineLens > Product management > Product identity.
# Without them the script uses obvious PLACEHOLDER values: good for a local test build, REJECTED by the Store.
# Result: dist\CineLens-<version>-win64.msix  (unsigned; the Store signs it on upload).
# Add -SelfSign to also sign it with a throw-away certificate (matching -Publisher) for a local install test.
param(
    [string]$IdentityName = 'PLACEHOLDER.CineLens',
    [string]$Publisher = 'CN=PLACEHOLDER',
    [string]$PublisherDisplayName = 'Dyumant Technology and Solutions LLP',
    [switch]$SelfSign
)
$ErrorActionPreference = 'Stop'
$app = Split-Path -Parent $PSScriptRoot
$root = Split-Path -Parent $app
$version = (Select-String -Path (Join-Path $app 'CMakeLists.txt') -Pattern 'project\(CineLens VERSION ([0-9.]+)').Matches[0].Groups[1].Value
$msixVersion = "$version.0"                       # Store rule: 4 parts, the last must be 0
$stageSrc = Join-Path $root "dist\CineLens-$version-win64"
if (-not (Test-Path (Join-Path $stageSrc 'CineLens.exe'))) { throw "Run tools\package.ps1 first ($stageSrc is missing)." }

$sdk = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Directory | Where-Object { $_.Name -match '^10\.' } |
       Sort-Object Name -Descending | ForEach-Object { Join-Path $_.FullName 'x64' } |
       Where-Object { Test-Path (Join-Path $_ 'makeappx.exe') } | Select-Object -First 1
if (-not $sdk) { throw 'Windows SDK makeappx.exe not found.' }

$work = Join-Path $root 'dist\msix-layout'
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
New-Item -ItemType Directory -Force $work | Out-Null
Copy-Item "$stageSrc\*" $work -Recurse -Exclude 'README.txt'   # README.txt talks about "no installation"; not for the package

# ---- logos, drawn from the app icon (largest image in the .ico)
Add-Type -AssemblyName System.Drawing
$assets = Join-Path $work 'Assets'; New-Item -ItemType Directory -Force $assets | Out-Null
# Read the .ico by hand: System.Drawing.Icon cannot decode the PNG-compressed 256 px image.
$bytes = [System.IO.File]::ReadAllBytes((Join-Path $app 'resources\cinelens.ico'))
$count = [BitConverter]::ToUInt16($bytes, 4); $best = $null
for ($i = 0; $i -lt $count; $i++) {
    $o = 6 + 16 * $i; $w = $bytes[$o]; if ($w -eq 0) { $w = 256 }
    $size = [BitConverter]::ToUInt32($bytes, $o + 8); $off = [BitConverter]::ToUInt32($bytes, $o + 12)
    $isPng = ($bytes[$off] -eq 0x89 -and $bytes[$off + 1] -eq 0x50)
    if ($isPng -and (-not $best -or $w -gt $best.w)) { $best = @{ w = $w; off = $off; size = $size } }
}
if (-not $best) { throw 'No PNG image inside cinelens.ico' }
$ms = New-Object System.IO.MemoryStream(, $bytes[$best.off..($best.off + $best.size - 1)])
$src = New-Object System.Drawing.Bitmap($ms)
function New-Logo([string]$file, [int]$w, [int]$h, [int]$iconSize) {
    $bmp = New-Object System.Drawing.Bitmap($w, $h, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.Clear([System.Drawing.Color]::Transparent)
    $g.InterpolationMode = 'HighQualityBicubic'; $g.SmoothingMode = 'HighQuality'; $g.PixelOffsetMode = 'HighQuality'
    $g.DrawImage($src, [int](($w - $iconSize) / 2), [int](($h - $iconSize) / 2), $iconSize, $iconSize)
    $g.Dispose(); $bmp.Save((Join-Path $assets $file), [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
}
New-Logo 'StoreLogo.png' 50 50 50
New-Logo 'Square44x44Logo.png' 44 44 44
New-Logo 'Square44x44Logo.targetsize-44.png' 44 44 44
New-Logo 'Square44x44Logo.targetsize-256.png' 256 256 256
New-Logo 'Square150x150Logo.png' 150 150 110
New-Logo 'Wide310x150Logo.png' 310 150 120
New-Logo 'Square310x310Logo.png' 310 310 230
$src.Dispose(); $ms.Dispose()

# ---- manifest
$manifest = @"
<?xml version="1.0" encoding="utf-8"?>
<Package xmlns="http://schemas.microsoft.com/appx/manifest/foundation/windows10"
         xmlns:uap="http://schemas.microsoft.com/appx/manifest/uap/windows10"
         xmlns:rescap="http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities"
         IgnorableNamespaces="uap rescap">
  <Identity Name="$IdentityName" Publisher="$Publisher" Version="$msixVersion" ProcessorArchitecture="x64" />
  <Properties>
    <DisplayName>CineLens</DisplayName>
    <PublisherDisplayName>$PublisherDisplayName</PublisherDisplayName>
    <Logo>Assets\StoreLogo.png</Logo>
  </Properties>
  <Dependencies>
    <TargetDeviceFamily Name="Windows.Desktop" MinVersion="10.0.17763.0" MaxVersionTested="10.0.26100.0" />
  </Dependencies>
  <Resources>
    <Resource Language="en-us" />
  </Resources>
  <Applications>
    <Application Id="CineLens" Executable="CineLens.exe" EntryPoint="Windows.FullTrustApplication">
      <uap:VisualElements DisplayName="CineLens"
                          Description="Open-source (GPL-3.0) video editor for Windows, built for top-tier export quality."
                          BackgroundColor="transparent"
                          Square150x150Logo="Assets\Square150x150Logo.png"
                          Square44x44Logo="Assets\Square44x44Logo.png">
        <uap:DefaultTile Wide310x150Logo="Assets\Wide310x150Logo.png" Square310x310Logo="Assets\Square310x310Logo.png" />
      </uap:VisualElements>
      <Extensions>
        <uap:Extension Category="windows.fileTypeAssociation">
          <uap:FileTypeAssociation Name="cinelensproject">
            <uap:DisplayName>CineLens project</uap:DisplayName>
            <uap:SupportedFileTypes><uap:FileType>.cinelens</uap:FileType></uap:SupportedFileTypes>
          </uap:FileTypeAssociation>
        </uap:Extension>
      </Extensions>
    </Application>
  </Applications>
  <Capabilities>
    <rescap:Capability Name="runFullTrust" />
  </Capabilities>
</Package>
"@
Set-Content -Path (Join-Path $work 'AppxManifest.xml') -Value $manifest -Encoding UTF8

$out = Join-Path $root "dist\CineLens-$version-win64.msix"
if (Test-Path $out) { Remove-Item $out }
& (Join-Path $sdk 'makeappx.exe') pack /d $work /p $out /o
if ($LASTEXITCODE -ne 0) { throw 'makeappx failed' }

if ($SelfSign) {
    $cert = New-SelfSignedCertificate -Type Custom -Subject $Publisher -KeyUsage DigitalSignature -FriendlyName 'CineLens test' `
        -CertStoreLocation 'Cert:\CurrentUser\My' -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
    & (Join-Path $sdk 'signtool.exe') sign /fd SHA256 /sha1 $cert.Thumbprint $out
    if ($LASTEXITCODE -ne 0) { throw 'signtool failed' }
    $cer = Join-Path $root 'dist\CineLens-test.cer'
    Export-Certificate -Cert $cert -FilePath $cer | Out-Null
    Write-Host "Self-signed for testing only. To install: import $cer into 'Trusted People' (as administrator), then double-click the .msix."
}
Write-Host ("Done: $out (" + [math]::Round((Get-Item $out).Length / 1MB, 1) + ' MB)')
if ($IdentityName -like 'PLACEHOLDER*' -or $Publisher -eq 'CN=PLACEHOLDER') { Write-Warning 'Placeholder identity: the Store will reject this package. Re-run with the Partner Center values.' }
