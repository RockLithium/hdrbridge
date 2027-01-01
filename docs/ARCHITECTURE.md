# Architecture

HDR Bridge has a shared core and independent platform interfaces:

```text
desktop/       Qt Quick Windows interface and native platform helpers
localization/  shared and platform-specific Windows and Android UI strings
core/          C++ HDR inspection, reconstruction, conversion and verification
web/           browser UI, Worker and WASM adapters
android/       native Android UI, JNI and platform adapters
```

The desktop UI calls the C++ core directly without an intermediate 8-bit UI buffer. The Windows CLI exposes the same inspection, conversion and verification operations as JSON.

Each row in the localization catalogs contains the English key followed by the Spanish, French, Russian, Japanese and Simplified Chinese translations, in that order. Gradle combines `shared.json` and `android.json` at build time for Android, while the Windows Qt Quick app embeds the JSON catalogs as resources and merges them at runtime. Windows loads `shared.json`, `windows.json` and `quick.json` in that order. Later entries override earlier translations of the same key.

Photo Frame applies shared layouts, camera logos and captions across standard outputs on Windows and Android, pairing unframed SDR/HDR rasters for gain-map outputs. Desktop and Android share the compositor, SVG renderer and `stb_truetype` font rasterizer (for both export and preview caption masks), falling back to DirectWrite on Windows and system fonts on Android for missing glyphs. Fonts and logo sources are packaged as runtime assets.

The Web UI calls the portable core through a C/WASM boundary:

```text
Web UI -> Web Worker -> codec adapter -> Rec.2020/PQ RGB16 working image -> encoder
```

The worker and WebAssembly core are loaded only after the user selects a file. Separate single-threaded and pthread modules are built. A same-origin service worker establishes cross-origin isolation on static hosting when supported; it may reload the page once before user interaction. Isolated browsers use the threaded module, with a single-threaded fallback if isolation or threaded initialization is unavailable.

The native Android application builds the existing C++ core through JNI, independently of the Windows desktop and Web interfaces. Android uses a user-selected document tree for output and an app-private intermediate for conversion; it streams verified results to the document provider. Its optional HDR preview uses the shared decoder and native HDR surfaces on Android 14 or later. A dedicated graphics thread owns surface resources; decoding begins when the preview activity opens, while configuration changes preserve the decoded session and re-bind display HDR headroom listeners when the active display changes. Update checking, SHA-256 and certificate-pin verification, and `PackageInstaller` handoff run in the Java layer outside the conversion core. The Android app targets ARM64 and Android 8.0 or later. See the [Android guide](../android/README.md) for build and platform details.

The Android gallery keeps display thumbnails separate from conversion inputs. The viewer can decode the full image on demand and render the visible region. Sorting and date headings use the media index where available. Thumbnail cache revisions use file size, modification time and, when available on Android 11 or later, the MediaStore generation. For a move that requires copying, the app verifies the destination against the copied bytes using length and SHA-256. Before deleting the source, it rechecks the source name and any available size and modification time.

## C++ core modules

The public conversion API lives in [hdrbridge_core.h](../core/include/hdrbridge_core.h). The implementation stays in a single core linked into each platform target. [HdrBridgeCoreSources.cmake](../cmake/HdrBridgeCoreSources.cmake) lists the shared sources for Windows, Android and both WASM builds. It includes Photo Frame on Windows and Android and the WIC helpers on Windows.

| Module under `core/src/` | Responsibility |
| --- | --- |
| `operations/` | Public Inspect, Convert, Preview and Verify entry points, plus Gain Map Extract orchestration. Owns output selection, progress, cancellation checkpoints and commit order. |
| `canonical/` | Working raster type, input dispatch, orientation handoff and single-source cache. |
| `codecs/` | Per-format input, encoding and readback checks. Gain-map container parsing, reconstruction and extraction live in `codecs/gainmap/`, with separate adapters for HEIF/HEIC, JPEG, AVIF, JPEG XL and TIFF. |
| `color/` | Transfer functions, gamut transforms, ICC/CICP interpretation, SDR/CMYK input expansion, luminance mapping, and linear FP16 scRGB packing. |
| `image/` | Orientation, straight alpha compositing, resampling and luminance measurement. Preview resampling combines linear-light interpolation directly into the FP16 or FP32 preview buffer. |
| `photo_frame/` | Composition, camera captions and logos, applied across standard output paths (paired SDR/HDR for gain-map outputs). |
| `metadata/` | EXIF payload parsing and preparation, plus source metadata status. Container-specific reads and writes stay with their codecs. |
| `diagnostics/` and `infrastructure/` | Result JSON and checksums, file and revision helpers, worker scheduling, progress and cancellation primitives, and staged writes. |

Operations dispatch through the canonical cache and call the codecs directly. The working-image type is independent of cache state, so a codec can fill a raster without depending on the cache or a public operation. Codecs share color, image and metadata helpers through small internal headers. The cached raster owns its RGB, optional alpha and metadata buffers. Readers share it as `shared_ptr<const DecodedImage>`; a conversion detaches and moves the cached buffers when it is the sole reader and needs to modify or replace them, and otherwise copies or allocates its own.

## Core model

`inspect` reads the encoded source representation and metadata. `convert` decodes or reconstructs HDR in linear light where needed, then caches a correctly oriented Rec.2020 image in PQ16 or linear FP32. The cache key includes the source revision, input interpretation and working format. PQ16 output paths decode PQ to linear light when another gamut, transfer or linear output is needed, while linear FP32 feeds direct and scRGB outputs directly and quantizes to PQ16 before gain-map encoding. `verify` reopens the result and checks its target representation.

The cache holds one source raster. Inspector paths that require full PNG/JXL/JXR/WebP/GIF/BMP decoding share it with preview and conversion; concurrent cache misses are serialized. Windows invalidation checks source path, size, write time, file identity and filesystem change time. The decoder avoids reuse when a reliable revision is unavailable. Qt image keys include the path, size, write time, input interpretation, working format and refresh counter. F5 reloads the listing and checks overrides and edits against the full source revision. Removing or clearing sources discards matching cache entries and prevents in-flight decodes from refilling them. Android shares a reference-counted staged snapshot across inspection, preview and conversion, re-staging and retiring the previous copy when provider size, modification time or MediaStore generation changes, deleting retired or unreferenced snapshots once readers close, and skipping queued inspections after removal. The Web adapter keeps the staged input across operations, compares its actual bytes and invalidates the cache before replacing it. Different output settings reuse the same source raster unless a conversion with exclusive access detaches it for in-place alpha compositing, luminance mapping or FP32-to-PQ16 gain-map preparation. Detaching lowers peak memory but may require re-decoding on a subsequent export.

Worker budgets use the detected logical thread count, falling back to four when detection is unavailable. Small pixel jobs can use fewer workers; scalar WASM stays on its calling thread. Tiled HEIF decoding shares the budget across tiles instead of starting a full codec pool inside every tile. Threaded WASM also divides the AVIF decoding budget across the live base, alpha, gain-map or tile codec contexts. Single-image AVIF encoding releases codec workers between items and uses the detected budget. Direct HEIF/AVIF/HSP HLG processing retains full-pixel transfer-error checks with per-worker reductions.

Parallel execution preserves the per-pixel formulas, precision and quantization. Diagnostic floating-point sums can differ in their least-significant digits because of reduction order, and codec scheduling can change compressed bitstream bytes. Thread budgets apply where the codec exposes a control; PNG/TIFF Deflate and the Windows JPEG XR codec retain their existing threading behavior and compression settings. PQ-to-linear paths reuse a shared double-precision PQ lookup table, and gamut conversions share Rec.709/P3/Rec.2020 matrices. Bounded preview resizing combines linear-light interpolation and alpha compositing directly into the FP16 or FP32 preview buffer, avoiding an intermediate PQ16 raster. Native Windows and Android previews retain full resolution and build 1/2-stepped linear-light mipmap levels (using compute shaders for opaque single-texture previews, with CPU fallback). For oversized images, Windows splits textures into tiles with 16-pixel internal padding and GPU-generated mipmaps, while Android uses one-texel seam overlaps and keeps already-uploaded levels if another level fails.

Direct PQ, direct HLG, Panasonic HSP, ISO Ultra HDR, Apple Adaptive HDR, ISO `tmap` HEIF/HEIC, OPPO `jxrs` HEIC, gain-map AVIF, gain-map JPEG XL (`jhgm`) and gain-map TIFF assets have separate input adapters. They share color and HDR mathematics only after reconstruction. Camera brand is not used as a transfer-function proxy.

For core filesystem outputs, each output reserves its own temporary sibling file, verifies it, then commits on the same filesystem. Conversion and gain-map extraction reject targets that resolve to the source file before work begins and again before commit. Overwriting replaces the existing file without deleting it first; no-overwrite commits refuse an existing target. Failed or cancelled operations before commit preserve the previous target and remove only their own temporary file. Cancellation is checked again immediately before commit.

AVIF, HEIC and JPEG XL gain-map verification checks the map dimensions and RGB channels. During conversion, Windows and the CLI also measure reconstruction error across the full raster for these formats, Ultra HDR and direct AVIF/HIF. Android and Web skip this diagnostic. Extraction verifies the written bytes and image header without another full decode.

Windows and Android share the [scope sampling rules](COLOR_PIPELINE.md#scopes-and-color-sampler) in `core/include/hdr_rgb_scope.h`, using deterministic jitter on reduced grids so sample positions stay fixed during adjustments. The histogram uses 1024 bins per channel and the waveform uses a 1024 × 1024 grid per channel. Android uses OpenGL ES 3.1 compute shaders. Both platforms can count samples on the CPU if GPU computation fails. The color sampler reads the decoded preview raster directly.

On Windows, Direct3D 11 compute shaders run on the Qt render thread, reusing level zero of opaque preview textures or uploading straight pixels through a reusable texture of up to 1024 × 1024 pixels for transparent or not-yet-uploaded images, with non-blocking bin readback polling. A worker renders the scope panel at its final physical size—mapping the smoothed 1024-bin histogram and the 1024 × 1024 waveform to the inner plot area—and Qt Quick displays the finished panel pixel-aligned without mipmaps.

## Desktop shell

A single supported file starts an independent viewer. It requests the current image immediately and scans sibling filenames on a worker. The viewer and workspace share the same Qt Quick image, zoom controls and inspection report. Edit loads the single-photo layout in the same window and reparents the live image, keeping the decoded pixels and tiles. Returning to the viewer discards that layout and its draft. Opening the workspace expands the layout in place with the current adjustments and export options. Ctrl-clicking Edit opens the workspace directly. Viewer geometry is saved separately from the workspace. Only the workspace starts automatic update checks.

The Windows app stores preferences under `HKCU\Software\HDR Bridge\HDR Bridge`. On first launch, it imports compatible settings from the previous desktop release, and fills in window geometry, pane layout and any remaining preferences from the earlier Quick beta (ignoring the beta's output folder and overwrite policy when released output settings exist).

File transfers run on a dedicated worker, separate from directory scans. Shell copies and moves use a single-threaded COM apartment. On exit, the desktop requests cancellation of pending imports, preview and thumbnail decoding, and update requests. It waits for active workers to finish before releasing their resources.

The desktop posts each completed task's verification and timing to Activity immediately. The end-of-batch message contains the counts.

Update checking, downloads and coordination with other instances run on a background worker. The Windows installer writes the installation scope to `installed.dat` beside the executable; without this marker, background checks only update the version indicator and manual checks offer to open the release page. For installed copies, a downloaded installer is verified against the Release SHA-256 and checked again before launch. After any required elevation, it validates the target directory, signals the initiating window and waits for it to exit before replacing files and restarting HDR Bridge. The desktop uses Windows Restart Manager to identify processes using the installed executables and requests a coordinated exit from idle windows of the same installation. A running CLI or a window with an active operation, an open dialog, a task being edited or a full-screen preview blocks the update. Once all windows and CLI runs are idle, click the version label to retry.

## Platform boundaries

HEIF/AVIF, JPEG/JPEG XL, PNG, TIFF, ICC and Ultra HDR processing use portable libraries. Windows and Android also use OpenEXR for linear input and output. Windows JPEG XR uses WIC; Android and Web use jxrlib for FP16 linear scRGB encoding. Platform-specific code handles file access, presentation and task scheduling.

## Testing

Synthetic end-to-end tests independently decode exported pixels and check lossless equality or format-specific error tolerances, including orientation, ICC and gain-map cases.
