# HDR Bridge

HDR Bridge is a local HDR photo viewer, editor and converter for Windows and Android, with a browser-based converter.

View HDR photos natively, convert between direct HDR and gain-map formats, adjust peak luminance or export 16-bit and floating-point files from HDR and SDR sources.

## Download

| Platform | Get HDR Bridge | Guide |
| --- | --- | --- |
| Windows x64 | [Installer (.exe) or portable ZIP](https://github.com/RockLithium/hdrbridge/releases/latest) | [Windows](docs/WINDOWS.md) · [CLI](docs/CLI.md) |
| Android 8.0+ · ARM64 | [Signed APK](https://github.com/RockLithium/hdrbridge/releases/latest) | [Android](android/README.md) |
| Web | [Open in browser](https://rocklithium.github.io/hdrbridge/) | [Web](web/README.md) |

On Android, **Edit & Preview** requires Android 14 or later, an HDR display and a compatible graphics surface.

## Features

- **Windows and Android** support HDR viewing, luminance and color boost adjustments, [Photo Frame](docs/OUTPUT_FORMATS.md#frame-photo-frame) and batch conversion.
- **Web** converts one HDR image at a time in your browser.

All three versions process files locally. HDR previews use native display paths on supported systems.

The shared C++ core normalizes direct PQ/HLG, linear and gain-map images to a Rec.2020 working image (PQ16 by default, with optional linear FP32 on Windows and Android), then writes direct HDR and gain-map output formats. HDR reconstruction and color transforms are calculated in linear light.

## Supported inputs

All three versions support the following HDR input families.

- Direct PQ or HLG HEIF/HIF, Panasonic HSP, AVIF, PNG, TIFF and JPEG XL
- Apple Adaptive HDR HEIC/JPEG, ISO `tmap` HEIF/HEIC and OPPO trailing-`jxrs` HEIC
- ISO Ultra HDR JPEG and Adobe HDR Gain Map XMP JPEG, including mono and RGB gain maps
- Gain-map AVIF, JPEG XL (`jhgm`) and TIFF
- FP16 scRGB JPEG XR

Windows and Android also accept OpenEXR and SDR still images, including JPEG/JFIF, WebP, GIF and BMP. Animated WebP and GIF inputs use the first frame.

## Supported outputs

All three versions can export the following formats.

- Ultra HDR JPEG
- 16-bit HDR PNG in PQ or HLG
- HDR AVIF in PQ or HLG, or RGB gain-map AVIF
- 16-bit JPEG XL in PQ or HLG, or RGB gain-map JPEG XL
- 16-bit PQ HDR TIFF with optional lossless Deflate compression
- FP16 linear scRGB JPEG XR

Windows and Android also support the following outputs.

- 10-bit or 12-bit HDR HIF in PQ or HLG
- 8-bit, 10-bit or 12-bit RGB gain-map HEIC
- FP16 or FP32 linear OpenEXR
- Embedded gain-map extraction in the original format where possible, or as PNG, TIFF or JPEG

For AVIF, Windows and Android offer 10-bit and 12-bit output. See [Output formats](docs/OUTPUT_FORMATS.md) for controls and defaults.

## Windows application

Open a photo from File Explorer to view it in its own window. Choose **Edit** to adjust the photo and save a copy. From the editor, choose **Open in workspace** to continue with the same adjustments and export settings.

Launch HDR Bridge without a file to browse folders, collect photos in the **Media pool** and export a batch. The [Windows guide](docs/WINDOWS.md) covers the viewer, keyboard shortcuts, editing and the task queue. Both Windows builds include the [CLI](docs/CLI.md).

## Android application

Browse **Photos** and **Albums**, or use **Folders** for images missing from the system gallery. Gather photos from multiple locations in [Collection](android/README.md#collection). From another app, open a photo with HDR Bridge or share multiple photos with it. Choose **Export** to convert photos immediately or [queue them](android/README.md#tasks) with per-task settings.

On Android 14 or later with an HDR display, the [gallery](android/README.md#gallery) shows HDR thumbnails and full-screen photos. Zoom in for full-resolution detail or open [Edit & Preview](android/README.md#hdr-preview) to adjust the photo.

## Web application

[HDR Bridge Web](https://rocklithium.github.io/hdrbridge/) accepts HDR inputs only. It runs the shared core in a Web Worker and uses the browser's native image preview where supported. You can still download a converted file if the browser cannot display it. See the [Web guide](web/README.md) for details.

## Documentation

- [Output formats](docs/OUTPUT_FORMATS.md) — representation and controls
- [Color pipeline](docs/COLOR_PIPELINE.md) — PQ, HLG and gain-map processing
- [Conversion fidelity](docs/CONVERSION_FIDELITY.md) — fidelity versus lossless encoding
- [Metadata](docs/METADATA.md) — source inspection and output preservation
- [Architecture](docs/ARCHITECTURE.md) — desktop/core/Web/Android boundaries
- [CLI guide](docs/CLI.md) — command-line usage and scripting

## Build on Windows

Requirements (including Qt 6.10 via `Qt6_ROOT`) and reproducible build commands are in [docs/BUILDING.md](docs/BUILDING.md). To build and test a Release configuration, run the following commands from the repository root.

```powershell
.\scripts\bootstrap-vcpkg-local.ps1
cmake --preset windows-release
cmake --build --preset windows-release
ctest --test-dir build-vs -C Release --output-on-failure
```

Run `build-vs\bin\Release\hdrbridge.exe` or `build-vs\bin\Release\bin\hdrbridge.exe --help`.

## Privacy and fixtures

Conversion is local. Camera originals, private fixtures and generated test outputs are not part of this repository or its releases. The ignore rules also exclude common camera/HDR image extensions as a safeguard.

## License

Project source is licensed under Apache-2.0. Windows and Android builds with x265 are distributed under GPLv3 as combined works. Third-party components retain their own licenses; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
