param(
    [Parameter(Mandatory)][string]$Output,
    [string]$Revision = 'HEAD'
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path "$PSScriptRoot/..").Path
$archive = [IO.Path]::GetFullPath($Output)
$tool = "$repo/.tools/vcpkg"
$baseline = (Get-Content "$repo/vcpkg.json" -Raw | ConvertFrom-Json).'builtin-baseline'
if ((git -C $tool rev-parse HEAD) -ne $baseline) { throw 'Run bootstrap-vcpkg-local.ps1 first.' }
& "$repo/android/scripts/prepare-ultrahdr.ps1"

# A binary cache hit does not guarantee a source download. Resolve both manifests
# in fresh install trees and collect only archives used by the pinned ports.
function Get-PortSources($triplet, $manifest, $overlays) {
    $log = Join-Path $work "$triplet.log"
    & "$tool/vcpkg.exe" install --only-downloads "--triplet=$triplet" "--x-manifest-root=$manifest" @overlays `
        "--x-install-root=$work/$triplet" "--x-buildtrees-root=$work/trees" "--x-packages-root=$work/packages" *> $log
    if ($LASTEXITCODE) { Get-Content $log | Write-Host; throw "Source download failed for $triplet" }
    foreach ($line in Get-Content $log) {
        if ($line -match '^-- Extracting source (.+)$') { (Get-Item -LiteralPath $Matches[1]).FullName }
    }
}
function Write-SourceArchive {
    $windows = @(Get-PortSources 'x64-windows' $repo @("--overlay-ports=$repo/ports-overlay"))
    $android = @(Get-PortSources 'arm64-android-hdr' "$repo/android" @(
        "--overlay-triplets=$repo/android/triplets", "--overlay-ports=$repo/android/ports-overlay",
        "--overlay-ports=$repo/ports-overlay/aom", "--overlay-ports=$repo/ports-overlay/x265",
        "--overlay-ports=$repo/ports-overlay/libheif", "--overlay-ports=$repo/ports-overlay/libavif"))
    $ports = @($windows + $android | Sort-Object -Unique)
    if ($windows.Count -eq 0 -or $android.Count -eq 0) {
        throw 'No source archives found for a target. Review the vcpkg extraction logs.'
    }
    git -C $repo archive --format=zip "--output=$archive" $Revision
    if ($LASTEXITCODE) { throw 'Could not archive HDR Bridge.' }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::Open($archive, 'Update')
    try {
        $uhdrPath = "$work/libultrahdr.tar.gz"
        git -C "$repo/.tools/libultrahdr" archive --format=tar.gz "--output=$uhdrPath" HEAD
        if ($LASTEXITCODE) { throw 'Could not archive libultrahdr.' }
        [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $uhdrPath, 'sources/libultrahdr.tar.gz', 'NoCompression') | Out-Null
        foreach ($path in $ports) {
            $entry = 'sources/downloads/' + [IO.Path]::GetFileName($path)
            [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $path, $entry, 'NoCompression') | Out-Null
        }
    } finally {
        $zip.Dispose()
    }
}

$temp = (Resolve-Path -LiteralPath ([IO.Path]::GetTempPath())).Path.TrimEnd('\')
$work = New-Item -ItemType Directory -Path (Join-Path $temp ("hb-" + [guid]::NewGuid().ToString('N').Substring(0, 10)))
try {
    Write-SourceArchive
} finally {
    $target = Get-Item -LiteralPath $work.FullName
    if ($target.Parent.FullName -eq $temp -and $target.Name -match '^hb-[0-9a-f]{10}$' -and
        !($target.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        Remove-Item -LiteralPath $target.FullName -Recurse -Force
    }
}
