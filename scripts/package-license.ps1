param(
    [Parameter(Mandatory)][string]$Directory,
    [string]$Version = (Get-Content -LiteralPath "$PSScriptRoot/../VERSION" -First 1).Trim()
)
$ErrorActionPreference = 'Stop'
Copy-Item -LiteralPath "$PSScriptRoot/../third_party/licenses/GPL-3.0.txt" -Destination $Directory -Force
@"
HDR Bridge v$Version for Windows and Android

The combined binaries with x265 are distributed under the GNU General
Public License version 3. See GPL-3.0.txt for the terms and warranty disclaimer.
HDR Bridge's own source remains available under Apache-2.0. Individual
components retain their respective licenses.

Corresponding source for this release, including native dependencies,
patches and build scripts, is available free of charge at
https://github.com/RockLithium/hdrbridge/releases/download/v$Version/HDRBridge-v$Version-Source.zip

See docs/BUILDING.md and android/DEPENDENCIES.md in the archive.
"@ | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $Directory 'HDRBridge-Source.txt')
