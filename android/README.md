# HDR Bridge for Android

Native Android interface to the shared HDR Bridge C++ core. Requires ARM64 and Android 8.0 or later. Image conversion is local. Network access is used only to check and download application updates from GitHub.

## Gallery

Browse **Photos** or **Albums**, or use **Folders** → **Add folder** to open a directory through Android's file picker. This also works for supported images missing from the system gallery, such as EXR, JPEG XR and HSP. Long-press a folder shortcut and choose **Remove from folders** to remove the shortcut without deleting files.

Tap a photo to view it. On Android 14 or later with an HDR display, the gallery shows HDR thumbnails and full-screen photos; earlier Android versions and SDR displays browse in SDR. Zoom in to load the full-resolution image on demand and see detail in the visible area. Conversions always read the source file, even when a thumbnail is cached.

**Details** shows file and camera information when available. Expand **Source Inspector** for the encoded format, color information and gain map. Use **Edit** on supported HDR devices. For a batch, long-press a thumbnail and select more images. Under **Export**, choose **Queue** to run the tasks later or **Export** to start the batch.

### Collection

Use **Folders** → **Collection** to gather photos from different locations for repeated exports. Open a photo or select several and choose **More** → **Add to collection**. **System picker** lets you pick images even when Android does not recognize their type. HDR Bridge checks file headers, skips unsupported or unreadable files and opens the collection if any images were accepted. Opening an image from another app leaves the collection unchanged.

The collection remembers references across launches without copying the files. Originals must remain accessible. Each thumbnail shows the entire photo with its filename below. The collection's **More** menu lets you sort independently by order added (default), name, date taken or date modified. **Remove** when viewing or selecting items and **Clear collection** in the menu leave original files and queued tasks intact.

### Sorting and navigation

The top **More** menu remembers one sort order for **Photos**, **Albums** and **Folders**. Both orders show the newest items first, with folders listed before files.

| Sort order | Date used |
|---|---|
| **Date taken** (default) | Capture time from Android's media index. If missing, the app uses the earliest known date the file was modified or added to the library. |
| **Date modified** | The later of the file's modification date and the date it was added to the library. An older photo imported today appears with today's files. |

Local folders use indexed dates when available. Other document providers may supply only a modification time, so both orders can look the same. Album covers follow the selected order and Camera stays pinned. In **Photos** and open albums, **Show dates** groups photos by the selected date and dragging the scroll handle shows the date. Double-tap the active tab to scroll back to the top.

Pinch in to fit more photos per row or spread two fingers to enlarge them. **Photos**, open albums, folder contents and **Collection** share the same grid size. Portrait offers 3 (default), 4 or 5 photos per row, and landscape doubles those counts.

Under **Settings** → **General**, **Thumbnail cache** controls the on-device cache (1 GiB by default). **Clear thumbnails** leaves originals and queued tasks intact.

### Copying and moving originals

Open a photo or select several, then choose **More** → **Copy to…** or **Move to…**. These actions transfer the original files without applying edits or export settings. In **Collection**, or when another app opens an image in HDR Bridge, only **Copy to…** is available for transfers.

- On Android 10 or later, choose an album, **New album** or **Other folder…**. Earlier versions use the system folder picker. The picker also opens for the entire selection if any file has no extension or Android cannot identify its extension as an image type.
- Before committing a new file, HDR Bridge checks that the destination keeps the source extension when one is present.
- When a copy or move needs original MediaStore bytes (including GPS metadata), Android may ask for photo-location access; denying it cancels the batch before any files change. Moving between albums on the same storage volume normally updates the path directly, though Android may still ask to confirm file changes.
- When a move requires copying, HDR Bridge verifies the destination's size and SHA-256 digest and rechecks the source before deleting it. **Copied with original retained** means the copy exists and the original was kept. Check both locations before retrying.

**Delete** outside the collection affects the actual file. For eligible media on Android 11 and later, deleted items go to **Albums** → **Trash**, where you can restore or permanently delete them (Android typically removes trashed items after 30 days). For other files, permanent deletion requires confirmation, write access and a document provider that supports deletion. If a selection mixes both kinds of files, delete each group separately.

## Tasks

Tap the queue icon at the top of the gallery to open **Tasks**. Each task stores its own output settings. **Start all** converts pending tasks sequentially and becomes **Stop** while running. Completed and failed tasks are not repeated automatically. Each task card includes a direct remove button (`×`), and its menu provides explicit restart, status reset, settings/name editing, reordering, file opening and removal. Use **Edit settings** for output options or **Edit & Preview** for luminance and frame preview. **Remove all** clears an idle queue.

Files without a gain map are skipped when extracting gain maps; standard outputs also accept SDR inputs. A decode or conversion error affects only that task. Cancellation takes effect at codec checkpoints. Tasks survive activity recreation but are not restored after the app process exits.

## Output

Output representations and controls are listed in [Output formats](../docs/OUTPUT_FORMATS.md). Output controls include gamut, PQ/HLG or gain-map representation, AVIF/HEIF bit depth and chroma sampling, gain-map size/channels, OpenEXR precision, quality/compression, EXIF/XMP and filename suffix where applicable.

**Frame** is available as a toggle on standard outputs (excluding Extract Gain Map). Enabling it clears and disables both source EXIF/XMP checkboxes. Disabling it restores their previous selections. Gain-map outputs frame the SDR/HDR pair and recompute the gain map. Default Frame preferences are shared between **Settings** and the preview, while queued tasks keep their own copies.

Tap the output path to select a folder. The folder grant, per-format parameters and suffixes are saved. Default suffixes update automatically when switching options, while manually edited suffixes are preserved until **Reset settings** or **Reset format** restores defaults. **Reset settings** in **Export** restores all output formats to their defaults after confirmation without clearing the selected folder or queued tasks.

Tap **HDR Bridge** to open **Settings** for language (English, Spanish, French, Russian, Japanese or Simplified Chinese), appearance, working format, scope resolution, SDR base generation, Photo Frame defaults, update checks and third-party licenses. **Reset settings** here restores the Settings tabs to their defaults. Settings changes take effect immediately.

In **Edit & Preview**, tap the filename to override the input color space. Color-space overrides are unavailable for images with gain maps and CMYK images. The preview refreshes after a short delay, and a decode failure restores the previous interpretation. Each task keeps the input color space selected when queued; changing it while editing a task affects only that task once you save. A confirmed source change resets it to Auto, while evicting the cached copy alone keeps the selection.

The same menu lets you switch **Working format** while the queue is idle, including for gain-map and CMYK images. After the preview renders successfully, the app saves the new format in **Settings** → **Processing**. This setting applies to future previews and conversions, including tasks already waiting in the queue.

Filenames use the source base name, optional suffix and format-controlled extension. Existing names are automatically numbered. Saving uses Android's document provider; the app cannot assume write access beside an imported document.

## HDR preview

The HDR editor uses the shared HDR decoder and requires Android 14 or later, an HDR display and a compatible native graphics surface. It opens full-screen, decodes only when opened, preserves the decoded session and framing across rotation and configuration changes, and supports pinch zoom, elastic panning, animated double-tap zoom/reset, hold-to-compare, luminance/color boost controls, scopes, color sampler and Frame preview. The editor has no SDR simulation mode.

The preview uses `RGBA16F` textures in PQ16 mode and linear Rec.2020 `RGBA32F` textures in Linear FP32 mode. It splits oversized images into tiles and builds progressively smaller mipmap levels when memory allows. If GPU mipmap generation fails, the preview falls back to CPU generation. Limited memory may reduce the number of available mipmap levels.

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
