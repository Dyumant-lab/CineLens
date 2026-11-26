# Builds a Release version of CineLens and packs it as a portable zip.
# Usage: powershell -File tools\package.ps1      Result: dist\CineLens-<version>-win64.zip
# Needs the same toolchain as build.bat (D:\dev). Nothing here touches the normal build\ folder.
param(
    [string]$Toolchain = 'D:\dev',
    [switch]$SkipInstaller
)
$ErrorActionPreference = 'Stop'
$app = Split-Path -Parent $PSScriptRoot            # windows-app
$root = Split-Path -Parent $app                    # CineLens
$buildDir = Join-Path $app 'build-release'

$version = (Select-String -Path (Join-Path $app 'CMakeLists.txt') -Pattern 'project\(CineLens VERSION ([0-9.]+)').Matches[0].Groups[1].Value
Write-Host "Packaging CineLens $version"

# The version shown in the program's file properties lives in the resource file; it must match CMake's.
$rc = Get-Content (Join-Path $app 'resources\cinelens.rc') -Raw
if ($rc -notmatch ('CL_VER_STR "' + [regex]::Escape($version) + '\.0"')) {
    throw "resources\cinelens.rc has a different version than CMakeLists.txt ($version). Update CL_VER_NUM and CL_VER_STR."
}

$vcvars = Join-Path $Toolchain 'VSBuildTools\VC\Auxiliary\Build\vcvars64.bat'
$env:PATH = "$Toolchain\cmake\bin;$Toolchain\ninja;$env:PATH"
$cfg = "call `"$vcvars`" >nul && cmake -S `"$app`" -B `"$buildDir`" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=$Toolchain/Qt/6.11.3/msvc2022_64 && cmake --build `"$buildDir`""
cmd /c $cfg
if ($LASTEXITCODE -ne 0) { throw 'Release build failed' }

$name = "CineLens-$version-win64"
$stage = Join-Path $root "dist\$name"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force $stage | Out-Null

# The program, its DLLs and the Qt plugin folders. The self-test and build leftovers stay behind.
Copy-Item (Join-Path $buildDir 'CineLens.exe') $stage
Get-ChildItem $buildDir -Filter *.dll | Copy-Item -Destination $stage
foreach ($d in 'platforms', 'styles', 'imageformats', 'iconengines', 'tls', 'networkinformation', 'generic') {
    $p = Join-Path $buildDir $d
    if (Test-Path $p) { Copy-Item $p $stage -Recurse }
}

# Visual C++ runtime, so the zip runs on a PC without Visual Studio.
$crt = Get-ChildItem (Join-Path $Toolchain 'VSBuildTools\VC\Redist\MSVC') -Recurse -Directory -Filter 'Microsoft.VC*.CRT' |
       Where-Object { $_.FullName -match '\\x64\\' } | Sort-Object FullName | Select-Object -Last 1
if ($crt) { Get-ChildItem $crt.FullName -Filter *.dll | Copy-Item -Destination $stage }
else { Write-Warning 'Visual C++ runtime not found; the zip needs the VC++ redistributable installed.' }

Copy-Item (Join-Path $root 'LICENSE') $stage
Copy-Item (Join-Path $root 'THIRD-PARTY-NOTICES.txt') $stage
@"
CineLens $version

Start CineLens.exe. No installation is needed; delete the folder to remove it.
CineLens is free software (GNU GPL v3). Source code and licences: see LICENSE and THIRD-PARTY-NOTICES.txt.
"@ | Set-Content -Encoding UTF8 (Join-Path $stage 'README.txt')

$zip = Join-Path $root "dist\$name.zip"
if (Test-Path $zip) { Remove-Item $zip }
# .NET zip with a few retries: antivirus scanners sometimes hold a freshly copied DLL for a moment.
Add-Type -AssemblyName System.IO.Compression.FileSystem
for ($try = 1; ; $try++) {
    try {
        [System.IO.Compression.ZipFile]::CreateFromDirectory($stage, $zip, [System.IO.Compression.CompressionLevel]::Optimal, $true)
        break
    } catch {
        if ($try -ge 5) { throw }
        if (Test-Path $zip) { Remove-Item $zip }
        Start-Sleep -Seconds 3
    }
}
$mb = [math]::Round((Get-Item $zip).Length / 1MB, 1)
Write-Host "Done: $zip ($mb MB)"

# The installer (Inno Setup): the same staged files plus Start menu entries, an uninstaller and the .cinelens file type.
$outputs = @($zip)
if (-not $SkipInstaller) {
    $iscc = @("$Toolchain\InnoSetup\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe") |
            Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $iscc) { throw 'Inno Setup 6 not found (winget install JRSoftware.InnoSetup). Use -SkipInstaller for the zip only.' }
    $distDir = Join-Path $root 'dist'
    & $iscc "/DAppVersion=$version" "/DStageDir=$stage" "/DOutputDir=$distDir" (Join-Path $PSScriptRoot 'installer.iss')
    if ($LASTEXITCODE -ne 0) { throw 'Installer build failed' }
    $setup = Join-Path $distDir "$name-setup.exe"
    $outputs += $setup
    Write-Host ("Done: $setup (" + [math]::Round((Get-Item $setup).Length / 1MB, 1) + ' MB)')
}

# SHA-256 of each file for the download page.
$sums = $outputs | ForEach-Object { '{0}  {1}' -f (Get-FileHash $_ -Algorithm SHA256).Hash.ToLower(), (Split-Path $_ -Leaf) }
$sums | Set-Content -Encoding ascii (Join-Path $root "dist\$name-SHA256.txt")
$sums | ForEach-Object { Write-Host $_ }
