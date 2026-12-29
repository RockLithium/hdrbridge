# Building HDR Bridge

## Release source

Each Windows and Android release includes `HDRBridge-v<version>-Source.zip` alongside the binaries. It contains the tagged project, build scripts, patches and native dependency sources. GitHub's automatic source archives contain only the project tree.

`sources/manifest.json` lists the native sources used by each build. Before publication, the release workflow checks the bundled archives against the SHA-512 digests or Git revisions recorded by vcpkg and checks the libultrahdr revision used on each platform.

Extract the release archive into a short path. To reuse the included dependency downloads, run `$env:VCPKG_DOWNLOADS = (Resolve-Path .\sources\downloads).Path` in PowerShell before following the platform instructions below. The build scripts fetch the pinned vcpkg and libultrahdr Git revisions; a source snapshot of libultrahdr is included in `sources/libultrahdr.tar.gz`. The build still needs the platform toolchains and network access for build tools.

## Windows

Requirements: Windows 11 x64, Visual Studio with MSVC x64 and the Windows SDK (`CMakePresets.json` targets `Visual Studio 18 2026`; for earlier versions, configure with `cmake -S . -B build-vs -A x64` and the vcpkg toolchain variables), CMake 3.25+, Git and PowerShell.

From a Developer PowerShell in the repository root:

```powershell
.\scripts\bootstrap-vcpkg-local.ps1
cmake --preset windows-release
cmake --build --preset windows-release
```

The GUI is `build-vs\bin\Release\hdrbridge.exe` and the CLI is `build-vs\bin\Release\bin\hdrbridge.exe`. Test executables are excluded from the Windows distribution.

To create a portable package:

```powershell
.\scripts\package-windows.ps1
```

The archive contains `hdrbridge.exe`, `bin\hdrbridge.exe`, `CLI.md`, `hdrbridge-console.dll`, shared runtime DLLs, assets and license texts.

The Windows installer records the paths and hashes of installed files. When moving an installation, it removes unchanged package files from the old folder and leaves user files in place; older installations without this record may leave files behind.

## Android

Build on a Windows host with JDK 17+, Android SDK platform 36, build-tools 35.0.0, NDK 30.0.16248370 and SDK CMake 3.31.6. Gradle 8.13 is supplied through the repository wrapper.

```powershell
.\scripts\build-android.ps1 -Sdk <sdk-directory> -Java <jdk-directory> -RebuildDependencies
```

Omit `-RebuildDependencies` when using an installed dependency set; `-Gradle` selects an alternative Gradle executable. Native library configuration is documented in [Android dependencies](../android/DEPENDENCIES.md).

The script prepares dependencies and resources, builds the optimized `preview` variant, runs lint and JVM tests, and verifies the APK signature, 16 KB ZIP alignment and packaged assets. Development outputs are `android/dist/HDRBridge-v<version>-Android-arm64-preview.apk` and `SHA256SUMS.txt`.

The preview variant uses a development signing key; `android/.local-signing/debug.keystore` overrides the default debug key. For production builds, invoke `.\android\scripts\build.ps1` directly with `-Configuration Release` and optionally `-SigningProperties <private-properties-file>` (`scripts/build-android.ps1` wraps preview builds only). Production outputs are `HDRBridge-v<version>-Android-arm64.apk`, `SHA256SUMS.txt` and `SHA256SUMS-Android.txt`, verified against the pinned release certificate. See [Android signing](../android/signing/README.md) for key storage and CI configuration (`.github/workflows/android-build.yml` and `.github/workflows/android-release.yml`). SDK paths, private signing files, build trees and caches are ignored by Git.

## Web

Web build commands and module configuration are in [web/README.md](../web/README.md).

## Tests

Windows CTest covers transfer math, orientation, naming, caching, output transactions, format and CLI round trips, Photo Frame rendering, preview tiling/mipmap resampling and metadata. Most test fixtures are generated at runtime.

```powershell
ctest --test-dir build-vs -C Release --output-on-failure
```

Android option/workspace tests and lint:

```powershell
.\android\gradlew.bat -p android :app:testPreviewUnitTest :app:lintPreview
```

Web request-cancellation and version-stamping tests:

```powershell
node --test web/tests/*.test.mjs
```

## Versions and dependencies

The root `VERSION` supplies the CMake project versions, desktop label and file resources, Android package version, assembled Web page version and release links, and output Software tags. Library versions are pinned through the vcpkg baseline, manifests, overlays and the Ultra HDR source revision.

`cmake/PatchUltraHdr.cmake` configures the Ultra HDR dimension limit of 65,500 pixels per axis and checked buffer-size arithmetic. Available memory can impose a lower practical limit.

| Component | Purpose |
| --- | --- |
| libheif + libde265 + x265 | HEIF/HIF/HEIC parsing, HEVC decode and Windows/Android HEVC encode |
| libavif + libaom | AVIF decode and encode |
| libjxl | JPEG XL |
| libultrahdr + libjpeg-turbo | Ultra HDR and JPEG |
| libpng + zlib | PNG |
| libwebp + giflib | WebP and GIF input on Windows and Android |
| libtiff + liblzma | TIFF |
| Little CMS | ICC handling |
| Expat | XMP parsing across Windows, Android and Web |
| WIC / jxrlib | JPEG XR, depending on platform |
| OpenEXR + Imath + libdeflate + OpenJPH | OpenEXR on Windows and Android |
| stb_truetype + NanoSVG | Photo Frame font and SVG rasterization |

## Runtime resources and licenses

Windows and Android packages include `assets/fonts/` and `assets/frame-logos/`, including original SVG sources and their notices. Package scripts also collect the combined-work notice and third-party license texts. See [Third-party notices](../THIRD_PARTY_NOTICES.md) for licenses and [Android third-party materials](../android/THIRD_PARTY.md) for static-library source and linking requirements.
