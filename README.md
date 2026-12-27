# HDR Bridge

HDR Bridge is a local HDR still-image converter for Windows, Android and the Web. It normalizes direct PQ/HLG, linear and gain-map images to a Rec.2020 working image (PQ16 by default, with optional linear FP32 on Windows and Android), then writes direct HDR and gain-map output formats. HDR reconstruction and color transforms are calculated in linear light.

Files are processed on the device. HDR previews use native display paths on supported systems.

## Supported inputs

All platforms share the C++ core and support these principal HDR input families:

- direct PQ or HLG HEIF/HIF, Panasonic HSP, AVIF, PNG, TIFF and JPEG XL;
- Apple Adaptive HDR HEIC/JPEG, ISO `tmap` HEIF/HEIC, and OPPO trailing-`jxrs` HEIC;
- ISO Ultra HDR JPEG and Adobe HDR Gain Map XMP JPEG, including mono and RGB gain maps;
- gain-map AVIF, JPEG XL (`jhgm`) and TIFF;
- FP16 scRGB JPEG XR.

Windows and Android also accept OpenEXR and SDR still images, including JPEG/JFIF, WebP, GIF and BMP. Animated WebP and GIF inputs use the first frame.

## Windows application

Available outputs:

- Ultra HDR JPEG;
- 16-bit HDR PNG in PQ or HLG;
- 10-bit 4:4:4 HDR AVIF in PQ or HLG;
- RGB gain-map AVIF;
- 16-bit JPEG XL in PQ or HLG;
- RGB gain-map JPEG XL;
- 16-bit PQ HDR TIFF with optional lossless Deflate compression;
- FP16 linear scRGB JPEG XR;
- FP16 or FP32 linear OpenEXR;
- embedded gain-map extraction to the original payload where possible, or PNG, TIFF and JPEG images.

Optional Frame overlay (blurred border, camera logo and caption) and luminance adjustment (target peak/multiplier, midtone follow, color boost) apply to standard outputs.

See [output formats](docs/OUTPUT_FORMATS.md) for controls and defaults.

The Inspector reports the encoded source representation, metadata, gain-map components and reconstructed HDR separately. The task queue is sequential so large images do not accumulate in memory; tasks retain independent settings, status and progress, and a bad or unsupported file does not stop the rest of the queue.

Download the Windows x64 installer or portable ZIP from [GitHub Releases](https://github.com/RockLithium/hdrbridge/releases). The package also includes `hdrbridge-cli.exe` for command-line inspection, conversion and verification; see the [CLI guide](docs/CLI.md). The installer supports in-place upgrades. Both builds are unsigned; Windows may show a SmartScreen or unknown-publisher warning.

Click **HDR Bridge** to open **Settings** for language, appearance, working format, update checks and third-party licenses. Right-click one or more files in **FILES** and choose **Interpret Image** to override the input color space; images with gain maps and CMYK images are skipped. **Apply** updates the preview, Inspector and queued tasks using those files, and a confirmed source replacement resets the override to Auto.

The desktop checks for updates in the background; click the version beside the title or use **Settings** to check manually. Updates are downloaded and verified before opening the installer, with confirmation before download and installation. Updates never interrupt active conversions: if a conversion queue is running, installation waits until you click the version label after the queue finishes. Updating from a portable copy runs the standard installer rather than replacing the portable folder in place.

## Web application

The browser version lives in [`web/`](web/) and is built independently from the desktop application. It runs the portable HDR core in a Web Worker, includes links to the Windows and Android releases, and supports the same principal direct-HDR and gain-map input families. Browser outputs are Ultra HDR JPEG, HDR PNG, HDR AVIF, JPEG XL, direct HDR TIFF and FP16 scRGB JPEG XR. AVIF and JPEG XL support direct PQ/HLG and ISO gain-map output. Files remain on the device.

## Android application

The native [Android application](android/README.md) brings the shared C++ core to ARM64 devices running Android 8.0 or later, with an English/Simplified Chinese interface, a file library, per-task output settings and a sequential conversion queue. Signed release APKs are published on [GitHub Releases](https://github.com/RockLithium/hdrbridge/releases); tap the version beside the title to check for verified Android updates. Native Edit & Preview uses the shared decoder and requires Android 14 or later, an HDR display and a compatible graphics surface. See the Android guide for usage and platform limitations.

## Build on Windows

Requirements and reproducible build commands are in [docs/BUILDING.md](docs/BUILDING.md). A typical Release build is:

```powershell
.\scripts\bootstrap-vcpkg-local.ps1
cmake --preset windows-release
cmake --build --preset windows-release
ctest --test-dir build-vs -C Release --output-on-failure
```

Run `build-vs\bin\Release\hdrbridge.exe` or `build-vs\bin\Release\hdrbridge-cli.exe --help`.

## Documentation

- [Output formats](docs/OUTPUT_FORMATS.md) — representation and controls
- [Color pipeline](docs/COLOR_PIPELINE.md) — PQ, HLG and gain-map processing
- [Conversion fidelity](docs/CONVERSION_FIDELITY.md) — fidelity versus lossless encoding
- [Metadata](docs/METADATA.md) — source inspection and output preservation
- [Architecture](docs/ARCHITECTURE.md) — desktop/core/Web/Android boundaries
- [CLI guide](docs/CLI.md) — command-line usage and scripting

## Privacy and fixtures

Conversion is local. Camera originals, private fixtures and generated test outputs are not part of this repository or its releases. The ignore rules also exclude common camera/HDR image extensions as a safeguard.

## License

Project source is licensed under Apache-2.0. Third-party components retain their own licenses; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
