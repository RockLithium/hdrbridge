# HDR Bridge for Android

Native Android interface to the shared HDR Bridge C++ core. Requires ARM64 and Android 8.0 or later. Image conversion is local. Network access is used only to check and download application updates from GitHub.

## Files and tasks

On **FILES**, choose output settings, add images and select **Add to queue**. Each task stores its own settings. File rows show the source format, dimensions and bit depth; **Edit & Preview** opens the native HDR editor/preview, **Inspect** opens source metadata and **Delete** removes that file from the list.

On **TASKS**, **Start all** converts pending tasks sequentially and becomes **Stop** while running. Completed and failed tasks are not repeated automatically. Each task card includes a direct remove button (`×`), and its menu provides explicit restart, status reset, settings/name editing, reordering, file opening and removal. Use **Edit settings** for output options or **Edit & Preview** for luminance and frame preview. **Remove all** clears an idle queue.

Files without a gain map are skipped when extracting gain maps; standard outputs also accept SDR inputs. A decode or conversion error affects only that task. Cancellation takes effect at codec checkpoints. Tasks survive activity recreation but are not restored after the app process exits.

## Output

Output representations and controls are listed in [Output formats](../docs/OUTPUT_FORMATS.md). Output controls include gamut, PQ/HLG or gain-map representation, AVIF/HEIF bit depth and chroma sampling, gain-map size/channels, OpenEXR precision, quality/compression, EXIF/XMP and filename suffix where applicable.

**Frame** is available as a toggle on standard outputs (excluding Extract Gain Map). Enabling it clears and disables both source EXIF/XMP checkboxes. Disabling it restores their previous selections. Gain-map outputs frame the SDR/HDR pair and recompute the gain map. Default Frame preferences are shared between **Settings** and the preview, while queued tasks keep their own copies.

Tap the output path to select a folder. The folder grant, per-format parameters and suffixes are saved. Default suffixes update automatically when switching options, while manually edited suffixes are preserved until **Reset settings** or **Reset format** restores defaults. On **FILES**, **Reset settings** restores all output formats to their defaults after confirmation without clearing the selected folder or queued tasks. Tap **HDR Bridge** to open **Settings** for language (English, Spanish, French, Russian, Japanese or Simplified Chinese), appearance, working format, scope resolution, SDR base generation, Photo Frame defaults, update checks, third-party licenses and **Reset settings** (restores the Settings tabs before saving).

In **Edit & Preview**, tap the filename to override the input color space. This option is unavailable for images with gain maps and CMYK images. Selections apply immediately to the source and queued tasks using it, and refresh the preview after a short delay; a decode failure reverts to the previous interpretation. A confirmed source change resets it to Auto, while evicting the cached copy alone keeps the selection.

Filenames use the source base name, optional suffix and format-controlled extension. Existing names are automatically numbered. Saving uses Android's document provider; the app cannot assume write access beside an imported document.

## HDR preview

Preview uses the shared HDR decoder and requires Android 14 or later, an HDR display and a compatible native graphics surface. It opens full-screen, decodes only when opened, preserves the decoded session and framing across rotation and configuration changes, and supports pinch zoom, elastic panning, animated double-tap zoom/reset, hold-to-compare, luminance/color boost controls, scopes, color sampler and Frame preview. Preview uploads `RGBA16F` textures in PQ16 mode or `RGBA32F` linear Rec.2020 textures in Linear FP32 mode, splitting oversized images into tiles with 1/2-stepped mipmaps when memory permits and keeping the levels already uploaded if another mip level fails to allocate or upload. Unsupported devices do not receive an SDR simulation.

Tap the photo to show or hide the controls. Tap **Frame** to toggle the active style. Long-press **Frame** to change the style, background, field visibility or per-image captions.

Tap the histogram/eyedropper button to show or hide the graph, then tap the graph to cycle through the RGB histogram, waveform and luminance curve.

Long-press the same toolbar button to turn the [color sampler](../docs/COLOR_PIPELINE.md#scopes-and-color-sampler) on or off independently of the graph. Drag the crosshair to sample a pixel with the magnifier. The point stays on that pixel as you pan, zoom or adjust the image. Hold elsewhere on the photo to compare the original and its readings. Tap the readout to move the point back to the center of the visible area.

## Platform limitations

JPEG XR uses jxrlib. Some FP16 streams it encodes cannot be read by its own decoder, so those outputs lack the full pixel readback available through Windows WIC.

## Updates

The app checks for a stable Android release in the background while open, reusing successful results for up to an hour. Tap the version beside **HDR Bridge** or use **Settings** to check manually, download an update or install it. Updates are verified against the release checksum, package identity, version and pinned signing certificate before opening the system installer. Output settings and the selected folder remain in place.

Android may ask you to allow installation from HDR Bridge or confirm an update. Installation waits until conversion and inspection are idle; it does not stop an active batch. A missing Android release or a network error does not affect conversion. APKs can also be downloaded and installed manually.

Production keys and release automation are described in [Android signing](signing/README.md).

## Build

See [Building HDR Bridge](../docs/BUILDING.md#android) for toolchain requirements and build commands, [native dependencies](DEPENDENCIES.md) for library configuration, and [third-party materials](THIRD_PARTY.md) for license and source locations.
