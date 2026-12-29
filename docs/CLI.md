# HDR Bridge CLI

Run `.\bin\hdrbridge.exe` from the Windows installation or extracted portable folder. The executable at the root opens the desktop app. Keep the folder structure intact so the CLI can load the shared DLLs and Frame assets. The CLI runs with the caller's permissions and processes one file per invocation. It uses its own defaults, independent of saved desktop settings.

## Quick start

Select **Add HDR Bridge CLI to PATH** during installation (off by default) to use `hdrbridge` in a new terminal. The installer adds `bin` to the system PATH for all-user installations or the user PATH for current-user installations. Rerun the installer to change this choice or move the installation. The installer updates or removes only the PATH entry it added.

In Command Prompt, use `.\bin\hdrbridge.exe` inside the installation folder because the desktop executable in the current directory takes precedence over PATH.

These PowerShell examples run from the installation or portable folder.

```powershell
.\bin\hdrbridge.exe --version
.\bin\hdrbridge.exe --help
.\bin\hdrbridge.exe inspect "IMG 001.HIF"
.\bin\hdrbridge.exe convert "IMG 001.HIF" output.png
.\bin\hdrbridge.exe verify output.png png --icc
```

`convert` creates missing output directories and refuses to replace an existing file unless you pass `--overwrite`. The input and output must be distinct. Use a separate destination folder for batches.

## Output formats

`convert <input> <output> [--format=<format>]` infers the format from the output extension, ignoring its case. An explicit format takes precedence. Use the matching extension so other applications recognize the file. Unknown extensions require an explicit format.

| Format | Extensions | Output | Legacy mode |
| --- | --- | --- | --- |
| `jpeg` | `.jpg`, `.jpeg` | Ultra HDR JPEG | `ultrahdr` |
| `png` | `.png` | RGB16 PQ or HLG | `png-pq16` |
| `avif` | `.avif` | PQ or HLG, or RGB gain map | `avif-pq10` |
| `heif` | `.hif`, `.heif`, `.heic` | PQ or HLG (`.hif`, `.heif`), or RGB gain map (`.heic`) | `heif-pq10` |
| `jxl` | `.jxl` | RGB16 PQ or HLG, or RGB gain map | `jxl-pq16` |
| `tiff` | `.tif`, `.tiff` | RGB16 PQ | `tiff-pq16` |
| `jxr` | `.jxr` | FP16 linear scRGB | `jxr-scrgb-fp16` |
| `exr` | `.exr` | FP16 or FP32 linear RGB/RGBA | `exr` |

Existing scripts can keep using `--mode=<legacy mode>`. The JSON result retains the legacy mode identifier. Specify the transfer and representation separately. Scripts that previously relied on implicit JPEG XL output should use `--format=jxl` or a `.jxl` filename.

- `--representation=direct|gainmap` selects the AVIF, HEIF or JPEG XL representation. HEIF defaults to a gain map for `.heic` and direct HDR otherwise. An explicit representation overrides this choice. AVIF and JPEG XL default to direct HDR.
- `--transfer=pq|hlg` applies only to direct PNG, AVIF, HEIF, JPEG XL and TIFF output. PQ is the default and the only option for TIFF.
- `--gamut=rec2020|p3` selects Rec.2020 or Display P3 where supported. Direct PQ/HLG defaults to Rec.2020. Gain-map output defaults to P3. JPEG XR uses scRGB.
- `--quality=1..100` applies to JPEG, AVIF, HEIF, lossy JPEG XL and lossy JPEG XR. It defaults to 90 for HEIF and 95 otherwise. For JPEG XL and JPEG XR, specify `--lossy` to enable quality control. JPEG XL supports `--effort=1..10`, AVIF supports `--avif-speed=0..9` (default 6), and HEIF supports `--heif-speed=0..9` (default 5, fast; 0–9 map to placebo, veryslow, slower, slow, medium, fast, faster, veryfast, superfast and ultrafast).
- `--bit-depth=10|12` (or `8|10|12` for gain-map output, default 10), `--gainmap-bit-depth=8|10|12` (default: base depth) and `--chroma=420|422|444` apply to AVIF and HEIF. Chroma applies to both layers and defaults to 444, except 420 for gain-map HEIC.
- `--heif-grid` and `--no-heif-grid` control HEIF grid tiling (evaluated separately for the base and gain map). Without either flag, 4:2:0 and 4:2:2 tile layers when either dimension exceeds 4096 pixels, while 4:4:4 tiles only above the x265 single-image limit of 142,606,336 pixels (after padding each dimension to an even size of at least 64). `--heif-grid` applies the 4096-pixel threshold to 4:4:4 as well; `--no-heif-grid` disables tiling for all layers and fails above that limit.
- `--sdr-base=adaptive|reinhard` selects the tone curve for generated SDR bases (default `adaptive`). Add `--preserve-sdr-base` to keep the original SDR appearance for SDR and SDR-base gain-map inputs. Both options apply only to gain-map outputs.
- `--gainmap-scale=1|2|4` sets full, half or quarter resolution per dimension. Ultra HDR supports `--single-channel-gainmap` or the default `--rgb-gainmap`. AVIF, HEIF and JPEG XL use RGB maps. For lossy gain-map outputs, `--quality` sets both layer qualities; use `--gainmap-quality=0..100` to override the map quality and, for Ultra HDR JPEG, `--base-quality=0..100` to override the base quality.
- PNG accepts `--png-compression=1..9` and `--no-icc`. Only PQ PNG with an embedded ICC profile accepts `--png-icc-name=<description>`. TIFF accepts either `--tiff-compression=1..9` or `--tiff-uncompressed`.
- OpenEXR accepts `--gamut=rec2020|aces|acescg|p3|prophoto|srgb`, `--exr-precision=fp16|fp32` and either `--exr-compression=1..9` or `--exr-uncompressed`. Defaults are linear Rec.2020, FP16 and ZIP level 4.

```powershell
.\bin\hdrbridge.exe convert screenshot.jxr hdr.avif --representation=gainmap --gainmap-scale=2
.\bin\hdrbridge.exe convert screenshot.jxr hdr.hif
.\bin\hdrbridge.exe convert screenshot.jxr adaptive.heic --gainmap-scale=2
.\bin\hdrbridge.exe verify hdr.avif avif --representation=gainmap --gainmap-scale=2
.\bin\hdrbridge.exe convert hdr.avif map.png --format=gainmap-extract --gainmap-format=png
```

Extraction requires `--format=gainmap-extract`. Choose `--gainmap-format=original|png|tiff|jpeg`. The default `original` copies an available encoded map and requires its matching extension. For a decoded map use `.png` or `.tif`. Check `gainMapDefaultExportExtension` with `inspect`. Extraction accepts only the format selector, `--gainmap-format` and `--overwrite`. When re-encoding the map with `--gainmap-format=jpeg`, you can also specify either `--quality` or `--base-quality`.

## Input and adjustments

`inspect <input>` and `convert` accept `--working=pq16|fp32`. The default PQ16 working image clips Rec.2020 channels to 0–10000 nits. Linear FP32 retains signed and extended values until output constraints apply, at twice the RGB storage cost.

Use `--input-space=<preset>` to override both primaries and transfer, or `--input-gamut` and `--input-transfer` to set them separately. Run `--help` for exact names. Values are case-sensitive and applied in argument order. Both default to Auto. Overrides apply after range and YCbCr decoding. Gain-map and CMYK sources do not support manual interpretation. Some ICC profiles require a full override. See the [color pipeline](COLOR_PIPELINE.md) for camera log details.

```powershell
.\bin\hdrbridge.exe inspect sample.png "--input-space=Rec.2020 HLG"
.\bin\hdrbridge.exe convert frame.png hdr.png "--input-space=S-Gamut3.Cine / S-Log3" --working=fp32
.\bin\hdrbridge.exe convert sample.png hdr.jxl --working=fp32 --input-gamut=p3-d65 --input-transfer=linear203
.\bin\hdrbridge.exe convert log.exr linear.exr --input-space=ACEScct --working=fp32 --gamut=acescg --exr-precision=fp32
.\bin\hdrbridge.exe convert photo.HIF bright.jpg --luma-mult=2 --luma-color-boost=0.5
```

Brightness defaults to identity. Specify `--luma-nits=0..10000` or `--luma-mult=0..50` to select the corresponding mode automatically. If both targets are supplied, use `--luma-mode=nits` or `--luma-mode=mult` to select one, or `--luma-mode=identity` to bypass both. An explicit mode must match a single supplied target. The target applies to the reference luminance. Brighter highlights may survive a zero target. `--luma-midtone=0.05..0.95` defaults to 0.5. `--luma-color-boost=0..1` defaults to zero and only applies when brightening.

## Metadata and frames

Use `--no-exif` and `--no-xmp` independently to disable copying source metadata where supported. Ultra HDR JPEG copies ordinary single-segment XMP and skips Extended XMP or source gain-map packets. Encoders may still generate required output metadata.

`--photo-frame` uses the bundled font and camera logos, with Windows font fallback for missing characters. Override the font with `--frame-font=<path>` or select a logo directory with `--frame-logos=<directory>` using the bundled naming convention, such as `canon-w.svg` (a custom font defaults to logo discovery near that font). With `--photo-frame`, choose a layout with `--frame-style=outer|inset|bar|overlay`: `outer` (default) and `inset` accept `--frame-background=blur|white|charcoal`, `bar` accepts `white` (default), `charcoal`, `light` or `dark`, and `overlay` takes no background.

`--frame-caption1` replaces the automatic camera name and logo, and `--frame-caption2` replaces the shooting parameters; empty or omitted captions read source EXIF with ordinary XMP fallback when available. Use `--no-frame-camera` or `--no-frame-parameters` to hide the corresponding caption, including custom text. Enabling `--photo-frame` omits source EXIF and XMP even when `bar` or `overlay` skips decoration because both captions are missing.

```powershell
.\bin\hdrbridge.exe convert photo.HIF framed.png --photo-frame "--frame-caption1=My camera" "--frame-caption2=50 mm"
```

## Verification and scripting

`verify <output> <format>` reopens an HDR output and checks its representation. It has no source pixels for a fidelity comparison. Optional checks include `--representation=direct|gainmap`, `--gainmap-scale=1|2|4` for Ultra HDR and gain-map AVIF/HEIC/JXL, and `--icc` or `--no-icc` for PNG.

Commands write one UTF-8 JSON document to stdout. Progress and error messages go to stderr. Help and version output are plain text. Exit code 0 indicates success, 1 an operation or verification failure, and 2 an invalid argument or unsupported combination of options. Repeating an option is an error even if the values match. Check the exit code before using results. Exceptions return `success: false`, an `error` message and a `category` of `usage` or `operation`. A completed verification reports `passed`.

```powershell
$cli = (Resolve-Path .\bin\hdrbridge.exe).Path
Get-ChildItem .\input -File -Filter *.HIF | ForEach-Object {
    $out = Join-Path .\output ($_.BaseName + '.png')
    $json = & $cli convert $_.FullName $out
    if ($LASTEXITCODE -ne 0) { throw ($json -join [Environment]::NewLine) }
    ($json | ConvertFrom-Json).outputPath
}
```
