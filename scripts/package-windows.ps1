param(
    [string]$BuildDirectory = (Join-Path $PSScriptRoot "..\build-vs\bin\Release"),
    [string]$Version = (Get-Content -LiteralPath (Join-Path $PSScriptRoot "..\VERSION") -First 1).Trim(),
    [string]$Destination = (Join-Path $PSScriptRoot "..\dist\HDRBridge-v$Version-Windows-x64")
)

$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$distRoot = Join-Path $repo "dist"
$resolvedParent = [System.IO.Path]::GetFullPath((Split-Path -Parent $Destination))
if ($resolvedParent -ne [System.IO.Path]::GetFullPath($distRoot)) {
    throw "Package destination must be a direct child of $distRoot"
}
if (Test-Path -LiteralPath $Destination) {
    [System.IO.Directory]::Delete([System.IO.Path]::GetFullPath($Destination), $true)
}
[System.IO.Directory]::CreateDirectory($Destination) | Out-Null
[System.IO.Directory]::CreateDirectory((Join-Path $Destination "licenses")) | Out-Null

Copy-Item -LiteralPath (Join-Path $BuildDirectory "hdrbridge.exe") -Destination $Destination
New-Item -ItemType Directory -Path (Join-Path $Destination "bin") | Out-Null
Copy-Item -LiteralPath (Join-Path $BuildDirectory "bin\hdrbridge.exe") -Destination (Join-Path $Destination "bin")
Copy-Item -LiteralPath (Join-Path $repo "docs/CLI.md") -Destination $Destination
& cmake "-Druntime_dir=$BuildDirectory" "-DCMAKE_INSTALL_PREFIX=$Destination" -P "$repo/cmake/WindowsRuntime.cmake" | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'Could not stage Windows runtime files' }
foreach ($required in 'platforms\qwindows.dll','qml\QtQuick\qmldir','Qt6Quick.dll') {
    if (!(Test-Path -LiteralPath (Join-Path $Destination $required))) { throw "Missing Qt runtime file $required" }
}
New-Item -ItemType Directory -Force -Path (Join-Path $Destination 'assets') | Out-Null
foreach ($resource in 'fonts','frame-logos') {
    Copy-Item -LiteralPath (Join-Path $repo "assets/$resource") -Destination (Join-Path $Destination 'assets') -Recurse
}
Copy-Item -LiteralPath (Join-Path $repo 'third_party/stb/LICENSE') -Destination (Join-Path $Destination 'licenses/stb.txt')
Copy-Item -LiteralPath (Join-Path $repo 'third_party/nanosvg/LICENSE.txt') -Destination (Join-Path $Destination 'licenses/nanosvg.txt')
Copy-Item -LiteralPath (Join-Path $repo 'assets/fonts/Roboto-LICENSE.txt') -Destination (Join-Path $Destination 'licenses/Roboto.txt')

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path -LiteralPath $vswhere)) { throw "vswhere.exe not found" }
$vsInstall = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsInstall) { throw "Visual Studio C++ workload not found" }
$crtRoot = Join-Path $vsInstall "VC\Redist\MSVC"
$crt = Get-ChildItem -LiteralPath $crtRoot -Directory | Sort-Object Name -Descending |
    ForEach-Object { Get-ChildItem -LiteralPath (Join-Path $_.FullName "x64") -Directory -Filter "Microsoft.VC*.CRT" -ErrorAction SilentlyContinue } |
    Sort-Object Name -Descending | Select-Object -First 1 -ExpandProperty FullName
if (-not $crt) { throw "Visual C++ x64 runtime payload not found" }
Get-ChildItem -LiteralPath $crt -Filter "*.dll" | Copy-Item -Destination $Destination

Copy-Item -LiteralPath (Join-Path $repo "LICENSE") -Destination (Join-Path $Destination "licenses\HDRBridge-LICENSE.txt")
& "$PSScriptRoot/package-license.ps1" -Directory (Join-Path $Destination 'licenses') -Version $Version

@"

This Windows build includes replaceable Qt 6.10.2 DLLs and plugins under
the GNU Lesser General Public License version 3. See LGPL-3.0.txt and
GPL-3.0.txt. Qt runtime sources are in sources/qt/ in the release source
archive. Upstream sources for qtbase, qtdeclarative and qtsvg are also at
https://download.qt.io/archive/qt/6.10/6.10.2/submodules/
"@ | Add-Content -Encoding UTF8 -LiteralPath (Join-Path $Destination 'licenses\HDRBridge-Source.txt')

foreach ($package in "libheif", "x265", "libavif", "libyuv", "libde265", "libjxl", "libjpeg-turbo", "brotli", "highway", "lcms", "openexr", "imath", "libdeflate", "openjph", "giflib", "libwebp", "libpng", "expat", "tiff", "zlib", "liblzma", "aom", "nlohmann-json") {
    $copyright = Join-Path $repo "vcpkg_installed\x64-windows\share\$package\copyright"
    if (Test-Path -LiteralPath $copyright) {
        Copy-Item -LiteralPath $copyright -Destination (Join-Path $Destination "licenses\$package.txt")
    }
}
$jsonFallback = Join-Path $repo "third_party\licenses\nlohmann-json.txt"
if (-not (Test-Path -LiteralPath (Join-Path $Destination "licenses\nlohmann-json.txt"))) {
    Copy-Item -LiteralPath $jsonFallback -Destination (Join-Path $Destination "licenses\nlohmann-json.txt")
}
$buildRoot = Split-Path -Parent (Split-Path -Parent (Resolve-Path -LiteralPath $BuildDirectory).Path)
$uhdrRoot = @(
    (Join-Path $repo ".tools\libultrahdr"),
    (Join-Path $buildRoot "_deps\libultrahdr-src")
) | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if ($uhdrRoot) {
    Get-ChildItem -LiteralPath $uhdrRoot -Filter "LICENSE*" | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $Destination ("licenses\libultrahdr-" + $_.Name + ".txt"))
    }
}

@"
HDR Bridge v$Version - portable Windows x64

Drag one photo onto hdrbridge.exe to open the viewer. Scroll to browse,
Ctrl+scroll to zoom and Ctrl+Enter to toggle details. Press F11 for full
screen or Ctrl+E to edit that photo. In Edit, scroll to zoom. Save a copy
with Ctrl+Shift+S. Alt+Left returns to the original and discards the edits.
Ctrl-click Edit to open the full workspace directly.
In the viewer, Delete asks before moving the original to the Recycle Bin.
Launching without a file restores the last Media or Edit page.

In Media, browse folders and drag files to the media pool or press Ctrl+I
to add them. Space opens a full-screen preview. Double-click a photo to
edit it. Per-photo edits are stored in memory. Turning Frame off clears
custom captions and resets frame settings, while preserving luminance
adjustments. Removing a photo from the pool or closing the application
discards its edits.

Choose Export now or add tasks to the queue and select Start all. Output
defaults to the source folder. Existing names are automatically numbered.
Details shows file, color and gain-map information. Right-click a task to
edit its settings or run it individually. Activity shows conversion and
verification results.

HDR Bridge displays FP16 scRGB thumbnails and previews on supported HDR
displays. Edit includes luminance adjustments, photo frame preview, RGB
scopes and a color sampler. Click HDR Bridge to open Settings.

Primary outputs:
- Ultra HDR JPEG
- RGB16 PQ/HLG PNG
- 10-bit or 12-bit PQ/HLG AVIF or HEIF (.hif)
- RGB gain-map AVIF (10/12-bit) or HEIF (.heic, 8/10/12-bit)
- RGB16 PQ/HLG JPEG XL
- RGB gain-map JPEG XL
- RGB16 PQ TIFF
- FP16 linear scRGB JPEG XR
- FP16 or FP32 linear OpenEXR
- Embedded Gain Map extraction (original, PNG, TIFF or JPEG)

AVIF and HEIF support 4:4:4, 4:2:2 and 4:2:0. Both default to 10-bit
4:4:4 except gain-map HEIC, which defaults to 10-bit 4:2:0.

Optional Photo Frame (Outer, Inset, Bar or Overlay) and luminance adjustment
(target peak/multiplier, midtone follow, color boost) apply to standard outputs.

For command-line inspection, conversion and verification, run .\bin\hdrbridge.exe --help.
See CLI.md for usage and examples.

HDR Bridge source is Apache-2.0 (licenses/HDRBridge-LICENSE.txt). This build
with x265 is distributed under GPLv3; see licenses/GPL-3.0.txt,
licenses/HDRBridge-Source.txt and THIRD_PARTY_NOTICES.md for the terms,
third-party licenses and corresponding source.

The application is unsigned. Windows may show a SmartScreen or unknown-
publisher warning.
"@ | Set-Content -Encoding UTF8 (Join-Path $Destination "README.txt")

$zip = "$Destination.zip"
if (Test-Path -LiteralPath $zip) { [System.IO.File]::Delete($zip) }
Compress-Archive -LiteralPath $Destination -DestinationPath $zip -CompressionLevel Optimal
Write-Host "Portable directory: $Destination"
Write-Host "Archive: $zip"
