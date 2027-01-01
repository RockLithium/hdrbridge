# Output formats

Compression controls affect encoding size and quality. Gamut and transfer settings determine the target color representation. Without Photo Frame, PNG, JPEG XR and OpenEXR preserve alpha. Other outputs composite straight alpha over black in linear light.

## Ultra HDR JPEG

An SDR JPEG base plus ISO gain map. The target peak is estimated automatically from the final HDR image before encoding. Gain-map resolution is 1/4, 1/2 or full (default). Channels are mono or true per-channel RGB (default). The quality slider controls both JPEG encoders and defaults to 95. Ordinary JPEG readers display the SDR base. Ultra HDR is not a lossless HDR master format.

HDR Bridge downsizes oversized source images in linear light to fit the 65,500-pixel limit per side, but export fails if a frame pushes the result beyond that limit.

## HDR PNG

RGB16 (or RGBA16 with alpha) with Rec.2020/PQ by default, optional Display P3/PQ, Rec.2020/HLG or Display P3/HLG. PQ PNG writes cICP `9/16/0/1` and the production `Rec.2100 PQ` ICC; Display P3/PQ uses the corresponding primaries. HLG writes cICP `9/18/0/1` or `12/18/0/1` without a PQ ICC. PNG Deflate is lossless for the target RGB16/RGBA16 buffer.

## HDR AVIF

10-bit or 12-bit PQ or HLG using AV1, with Rec.2020 by default and optional Display P3; PQ is the default. ISO gain-map AVIF is an alternate representation with Display P3 (default) or Rec.2020 SDR bases and a full-resolution RGB gain map by default. Both representations default to 10-bit 4:4:4 at quality 95. On Windows and Android, 10-bit or 12-bit depth and 4:4:4, 4:2:2 or 4:2:0 chroma sampling are selectable and remembered separately for direct HDR and gain maps (shared between base and map).

## HDR HEIF

Available on Windows and Android. Direct HIF uses HEVC in PQ (default) or HLG with Rec.2020 (default) or Display P3, defaulting to 10-bit 4:4:4. Gain-map HEIC pairs an SDR base with a full-resolution RGB gain map and an ISO `tmap` item, defaulting to Display P3 and 10-bit 4:2:0.

HEIF quality defaults to 90. Bit depth (10-bit or 12-bit, plus 8-bit for gain-map HEIC) and chroma sampling (4:4:4, 4:2:2 or 4:2:0) apply to both layers and are remembered separately for direct HDR and gain maps. For both AVIF and HEIF, the [CLI](CLI.md) supports independent 8-bit, 10-bit or 12-bit depths for the SDR base and gain map, plus encoder speed controls. HEIF also offers tiling controls.

At 4:2:2 and 4:2:0, HEIF automatically tiles any layer with either dimension above 4096 pixels; at 4:4:4, it keeps a single image unless the layer exceeds the x265 single-image limit (about 142.6 MP after padding; see [CLI](CLI.md#output-formats)). Because some viewers reject 4:4:4 grids or oversized single images, try 4:2:2 or 4:2:0 if a large 4:4:4 file fails to open. Support for 12-bit HEIF and very large full-resolution gain maps also varies.

## JPEG XL

RGB16 PQ or HLG. Both transfers support Rec.2020 and Display P3. Native structured color encoding is used. Lossless mode is verified against the RGB16 encoder input. Lossy compression defaults to quality 95 for both direct HDR and gain maps. ISO gain-map output is also available with Display P3 (default) or Rec.2020 SDR bases. Gain-map JPEG XL uses a true RGB map only and defaults to full resolution; mono output is intentionally unavailable.

## Direct HDR TIFF

RGB16 PQ with Rec.2020 or Display P3, Deflate compression and normalized metadata. Its HDR-aware ICC carries CICP `9/16/0/1` for Rec.2020/PQ or `12/16/0/1` for Display P3/PQ. The image is stored in an application-compatible large-strip layout. Deflate without prediction is the default and is lossless for the target RGB16 buffer; uncompressed output is optional.

## FP16 scRGB JPEG XR

Linear scRGB FP16, encoded through Windows WIC on Windows (or jxrlib on Web and Android), with 1.0 representing 80 nits. It does not expose PQ/HLG or gamut selectors. On Windows, lossless mode is verified against the FP16 encoder representation.

## OpenEXR

Linear RGB or premultiplied RGBA on Windows and Android, with 1.0 representing 203 nits. Supported gamuts are Linear Rec.2020 (default), ACES (AP0), ACEScg (AP1), Linear Display P3, Linear ProPhoto RGB and Linear sRGB. Both FP16 (default) and FP32 support lossless ZIP (Deflate, level 4 by default) or uncompressed output. Output precision is independent of the working format; retaining negative Rec.2020 components and highlights above 10000 nits through conversion requires **Linear FP32** in **Settings**.

## Gain Map extraction

Exports the embedded gain-map image without reconstructing the HDR master. Original is the default: JPEG keeps its compressed scan data without re-encoding while removing parent-container metadata, OPPO `jxrs` HEIC exports its embedded JPEG payload, JPEG XL is copied byte-for-byte, TIFF remains TIFF, and auxiliary AVIF/HEIC items that are not independently usable fall back to lossless PNG. PNG and TIFF preserve decoded 16-bit samples; JPEG is an optional lossy 8-bit export. A three-channel gain map remains one RGB image; a mono map remains single-channel.

## Frame (Photo Frame)

Available on all standard image outputs (disabled for Gain Map extraction) on Windows and Android. For gain-map outputs (Ultra HDR JPEG, gain-map AVIF/HEIC/JXL), the unframed SDR/HDR pair is framed with shared geometry and the gain map is recomputed from the framed pair.

Four layouts are available: **Outer** (default, captions below the photo) and **Inset** (captions inside the photo), both with a blurred (default), white or charcoal background; **Bar** (a single bottom strip with a white (default), charcoal, light blur or dark blur background); and **Overlay** (captions over the bottom of the photo without expanding the canvas). Each style remembers its background (where applicable) and whether to show the camera and shooting parameters. On Windows and Android, **Settings → Photo Frame** and the standard **Edit** preview share the default style, background and field choices, excluding the frame toggle, custom captions and queued-task edits.

Automatic captions read camera fields from EXIF and fill gaps from ordinary XMP when available (skipping gain-map XMP packets); matching logos replace the manufacturer name, repeated brand prefixes are stripped, and missing fields and units are omitted. A custom camera caption replaces the logo and model. Captions use Roboto Bold with system font fallback for missing characters, so fallback appearance can vary by device.

For a single photo, enabling Frame clears and disables both source metadata checkboxes, and turning it off restores their previous selections. With no visible caption content, Outer and Inset keep the border, while Bar and Overlay leave the image undecorated and still omit source EXIF and XMP.

In the Windows Media pool, a dash in **Frame** means only some selected photos have frames, and a dash in **EXIF** or **XMP** means copying applies to the unframed photos only. If **EXIF** or **XMP** is disabled because the focused photo is framed, right-click an unframed photo in the selection and press **Esc** to focus it without changing the selection.

## Luminance adjustment

Windows and Android support optional luminance mapping (target peak nits or multiplier, midtone follow `0.05–0.95`, color boost `0–100%`) before encoding. Identity (`1.00×`) is a passthrough.

## Naming and output safety

The format (and representation for HEIF) controls the extension. Windows and Android store output parameters independently per format and preserve direct (`PQ`/`HLG`) and gain-map color gamuts separately across toggles. Default suffixes update automatically when switching output formats, transfer/gain-map or bit-depth options where applicable, while manually edited suffixes are preserved across option changes.

The Windows workspace saves beside the source by default and offers a persistent custom folder, editable base name and suffix, auto-numbering or explicit overwrite. The [single-photo editor](WINDOWS.md#single-photo-editing) uses the Windows **Save as…** dialog to choose the filename and location. Android writes to a user-selected document folder with auto-numbering, and Web downloads the converted file.

Local file outputs write and verify a temporary file before committing the final path. Auto-numbering is resolved immediately before each queued task starts, so duplicate queue entries and reruns cannot collide with outputs produced earlier in the same or a previous run. The source file itself is never a valid overwrite target.
