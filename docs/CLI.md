# HDR Bridge CLI

Run `hdrbridge-cli.exe` from the Windows installation or extracted portable folder. Keep it beside the DLLs and the `assets` directory. The CLI runs with the caller's permissions and processes one file per invocation. It uses its own defaults, independent of saved desktop settings.

## Quick start

These PowerShell examples assume the current directory contains the executable.

```powershell
.\hdrbridge-cli.exe --version
.\hdrbridge-cli.exe --help
.\hdrbridge-cli.exe inspect "IMG 001.HIF"
.\hdrbridge-cli.exe convert "IMG 001.HIF" output.png
.\hdrbridge-cli.exe verify output.png png --icc
```

`convert` creates missing output directories and refuses to replace an existing file unless you pass `--overwrite`. The input and output must be distinct. Use a separate destination folder for batches.

## Output formats

`convert <input> <output> [--format=<format>]` infers the format from the output extension, ignoring its case. An explicit format takes precedence. Use the matching extension so other applications recognize the file. Unknown extensions require an explicit format.

| Format | Extensions | Output | Legacy mode |
| --- | --- | --- | --- |
| `jpeg` | `.jpg`, `.jpeg` | Ultra HDR JPEG | `ultrahdr` |
| `png` | `.png` | RGB16 PQ or HLG | `png-pq16` |
| `avif` | `.avif` | 10-bit PQ or HLG, or RGB gain map | `avif-pq10` |
| `jxl` | `.jxl` | RGB16 PQ or HLG, or RGB gain map | `jxl-pq16` |
| `tiff` | `.tif`, `.tiff` | RGB16 PQ | `tiff-pq16` |
| `jxr` | `.jxr` | FP16 linear scRGB | `jxr-scrgb-fp16` |
| `exr` | `.exr` | FP16 or FP32 linear RGB/RGBA | `exr` |

Existing scripts can keep using `--mode=<legacy mode>`. The JSON result retains the legacy mode identifier. Specify the transfer and representation separately. Scripts that previously relied on implicit JPEG XL output should use `--format=jxl` or a `.jxl` filename.

- `--representation=direct|gainmap` selects the AVIF or JPEG XL representation. Both default to direct HDR.
- `--transfer=pq|hlg` applies only to direct PNG, AVIF, JPEG XL and TIFF output. PQ is the default and the only option for TIFF.
- `--gamut=rec2020|p3` selects Rec.2020 or Display P3 where supported. Direct PQ/HLG defaults to Rec.2020. Gain-map output defaults to P3. JPEG XR uses scRGB.
- `--quality=1..100` applies to JPEG, AVIF, lossy JPEG XL and lossy JPEG XR. It defaults to 90 for JPEG XL and 95 otherwise. For JPEG XL and JPEG XR, specify `--lossy` to enable quality control. JPEG XL supports `--effort=1..10` and AVIF supports `--avif-speed=0..9`.
- `--gainmap-scale=1|2|4` sets full, half or quarter resolution per dimension. Ultra HDR supports `--single-channel-gainmap` or the default `--rgb-gainmap`. AVIF and JPEG XL use RGB maps. Use `--base-quality=0..100` and `--gainmap-quality=0..100` for separate Ultra HDR JPEG quality settings. For gain-map AVIF or lossy gain-map JPEG XL, use `--quality` for the base and `--gainmap-quality` for the map.
- PNG accepts `--png-compression=1..9` and `--no-icc`. Only PQ PNG with an embedded ICC profile accepts `--png-icc-name=<description>`. TIFF accepts either `--tiff-compression=1..9` or `--tiff-uncompressed`.
- OpenEXR accepts `--gamut=rec2020|aces|acescg|p3|prophoto|srgb`, `--exr-precision=fp16|fp32` and either `--exr-compression=1..9` or `--exr-uncompressed`. Defaults are linear Rec.2020, FP16 and ZIP level 4.

```powershell
.\hdrbridge-cli.exe convert screenshot.jxr hdr.avif --representation=gainmap --gainmap-scale=2
.\hdrbridge-cli.exe verify hdr.avif avif --representation=gainmap --gainmap-scale=2
.\hdrbridge-cli.exe convert hdr.avif map.png --format=gainmap-extract --gainmap-format=png
```

Extraction requires `--format=gainmap-extract`. Choose `--gainmap-format=original|png|tiff|jpeg`. The default `original` copies an available encoded map and requires its matching extension. For a decoded map use `.png` or `.tif`. Check `gainMapDefaultExportExtension` with `inspect`. Extraction accepts only the format selector, `--gainmap-format` and `--overwrite`. When re-encoding the map with `--gainmap-format=jpeg`, you can also specify either `--quality` or `--base-quality`.

## Input and adjustments

`inspect <input>` and `convert` accept `--working=pq16|fp32`. The default PQ16 working image clips Rec.2020 channels to 0–10000 nits. Linear FP32 retains signed and extended values until output constraints apply, at twice the RGB storage cost.

Use `--input-space=<preset>` to override both primaries and transfer, or `--input-gamut` and `--input-transfer` to set them separately. Run `--help` for exact names. Values are case-sensitive and applied in argument order. Both default to Auto. Overrides apply after range and YCbCr decoding. Gain-map and CMYK sources do not support manual interpretation. Some ICC profiles require a full override.

```powershell
.\hdrbridge-cli.exe inspect sample.png "--input-space=Rec.2020 HLG"
.\hdrbridge-cli.exe convert sample.png hdr.jxl --working=fp32 --input-gamut=p3-d65 --input-transfer=linear203
.\hdrbridge-cli.exe convert log.exr linear.exr --input-space=ACEScct --working=fp32 --gamut=acescg --exr-precision=fp32
.\hdrbridge-cli.exe convert photo.HIF bright.jpg --luma-mult=2 --luma-color-boost=0.5
```

Brightness defaults to identity. Specify `--luma-nits=0..10000` or `--luma-mult=0..50` to select the corresponding mode automatically. If both targets are supplied, use `--luma-mode=nits` or `--luma-mode=mult` to select one, or `--luma-mode=identity` to bypass both. An explicit mode must match a single supplied target. The target applies to the reference luminance. Brighter highlights may survive a zero target. `--luma-midtone=0.05..0.95` defaults to 0.5. `--luma-color-boost=0..1` defaults to zero and only applies when brightening.

## Metadata and frames

Use `--no-exif` and `--no-xmp` independently to disable copying source metadata where supported. Encoders may still generate required output metadata.

`--photo-frame` uses the bundled font and camera logos. Override the font with `--frame-font=<path>` or select a logo directory with `--frame-logos=<directory>` using the bundled naming convention, such as `canon-w.svg`. A custom font defaults to logo discovery near that font. The frame can use source metadata for its captions even though framed exports omit source EXIF and XMP. Setting the first caption replaces the automatic logo line.

```powershell
.\hdrbridge-cli.exe convert photo.HIF framed.png --photo-frame "--frame-caption1=My camera" "--frame-caption2=50 mm"
```

## Verification and scripting

`verify <output> <format>` reopens an HDR output and checks its representation. It has no source pixels for a fidelity comparison. Optional checks include `--representation=direct|gainmap`, `--gainmap-scale=1|2|4` for Ultra HDR and gain-map AVIF/JXL, and `--icc` or `--no-icc` for PNG.

Commands write one UTF-8 JSON document to stdout. Progress and error messages go to stderr. Help and version output are plain text. Exit code 0 indicates success, 1 an operation or verification failure, and 2 an invalid argument or unsupported combination of options. Repeating an option is an error even if the values match. Check the exit code before using results. Exceptions return `success: false`, an `error` message and a `category` of `usage` or `operation`. A completed verification reports `passed`.

```powershell
$cli = (Resolve-Path .\hdrbridge-cli.exe).Path
Get-ChildItem .\input -File -Filter *.HIF | ForEach-Object {
    $out = Join-Path .\output ($_.BaseName + '.png')
    $json = & $cli convert $_.FullName $out
    if ($LASTEXITCODE -ne 0) { throw ($json -join [Environment]::NewLine) }
    ($json | ConvertFrom-Json).outputPath
}
```
