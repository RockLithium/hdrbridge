# HDR Bridge for Windows

Open a photo from File Explorer to view it in its own window. Start HDR Bridge without a file to return to the last workspace page (**Media** or **Edit**) with an empty media pool.

## Installation

Download the Windows x64 installer or portable ZIP from [GitHub Releases](https://github.com/RockLithium/hdrbridge/releases/latest). Both builds are unsigned. Windows may show a SmartScreen or unknown-publisher warning.

- **Installer** adds HDR Bridge to **Open with**, leaves your default app unchanged and supports in-place upgrades. Select **Add HDR Bridge CLI to PATH** to use `hdrbridge` in a new terminal.
- **Portable ZIP** includes the same viewer and workspace. Extract the whole archive, then drag a photo onto the top-level `hdrbridge.exe` to open it.

Both builds include the [command-line interface](CLI.md) at `bin\hdrbridge.exe`.

## Photo viewer

The viewer browses the current folder in natural filename order. An explicitly opened hidden photo appears alongside visible photos. When space permits, the status bar shows the photo type (**SDR**, **HDR** or **HDR gain map**) and the display output (**HDR output** or **SDR output**) separately.

| Action | Shortcut |
| --- | --- |
| Previous or next photo | **Left** or **Right**, or scroll up or down |
| First or last photo | **Home** or **End** |
| Open another photo | **Ctrl+O** |
| Reload the photo and folder | **F5** |
| Zoom around the pointer | **Ctrl+wheel** |
| Switch between Fit and 100% | Double-click the photo or use the bottom toolbar |
| Show or hide Details | **I**, **Ctrl+Enter** or **Alt+Enter** |
| Toggle full screen | **F11** |
| Close Details, exit full screen or close the viewer, in that order | **Esc** |
| Edit the current photo | **Ctrl+E** |
| Open directly in the workspace | Ctrl-click **Edit** |
| Move the original to the Recycle Bin after confirmation | **Delete** |

In **Fit** mode, double-click to zoom to **100%** at the pointer. At any other zoom level, double-click to return to **Fit**. In full screen, move the pointer to the top or bottom edge to reveal the toolbar. The controls stay visible while you hover over them or use the **Edit** menu or quick settings.

The gear button in the viewer and single-photo editor opens **Language**, **Appearance** and **Working format**. Changes take effect immediately. Language and appearance are shared across windows. Switching between **PQ16** and **Linear FP32** changes previews and exports in the current window and sets the default for new windows. Other open windows keep their working format.

In **Details**, choose an **Input color space** preset or set **Color gamut** and **Transfer function** separately. Input color overrides are unavailable for images with gain maps and CMYK images.

The preview and [RGB histogram](COLOR_PIPELINE.md#scopes-and-color-sampler) reflect the current input color interpretation.

After you confirm deletion, the viewer opens the next available photo, or the previous one if none follow. It shows **No images** when the folder is empty. If another application moves or deletes the current photo, press **F5** to continue browsing.

## Single-photo editing

Choose **Edit** or press **Ctrl+E** to adjust the current photo in the same window. Use **Save as…** (**Ctrl+Shift+S**) to save a copy and keep editing. You can replace an existing output after confirmation. The source file is protected.

- **Back to viewer** (**Alt+Left**) discards temporary edits and returns to the original photo.
- **Open in workspace** keeps the current adjustments and export settings and opens the **Edit** page. You can also go directly from the viewer using the **Edit** drop-down menu.

## Media

Open **This PC** to browse drives. Expand folders in the tree, click a path segment to go up or press **Ctrl+L** to type a path. In the folder pane, use the mouse Back and Forward buttons or **Alt+Left** and **Alt+Right** to revisit folders.

Export selected images directly from the folder pane, or drag them into the **Media pool**. Press **Ctrl+I** to add files from other folders. Double-click a photo to open **Edit**, adding it to the pool if needed.

| Action | Shortcut |
| --- | --- |
| Preview the current photo full screen | **Space** |
| Select a range | **Shift+Arrow** |
| Move focus without changing the selection | **Ctrl+Arrow** |
| Select or deselect the focused item | **Ctrl+Space** |
| Copy photos, or cut in the folder pane | **Ctrl+C** or **Ctrl+X** |
| Paste into the active pane | **Ctrl+V** |

Pasting into a folder gives new files unique names on conflict. Pasting into the media pool adds references only. Removing a photo from the pool leaves the original intact. **Move originals to Recycle Bin…** in the folder pane moves files on disk after confirmation. Remove photos from the pool and task queue before moving them or sending them to the Recycle Bin.

The media pool stores edits separately for each photo. **Export from the pool to use those edits.** Selecting the same file in the folder pane uses that pane's own Frame switch and the original luminance. Removing a photo from the pool or closing the app discards its edits.

### Input color space

Right-click one or more photos in a folder or the media pool and choose **Interpret Image**. **Mixed** keeps each file's value until changed. Images with gain maps and CMYK images are skipped. **Apply** updates the preview and Details after validation. Existing tasks keep their input settings.

After replacing a file, press **F5** outside the task editor to refresh the folder and media pool. For each changed source, HDR Bridge resets the override to Auto and clears that photo's temporary edits.

## Edit

Use the wheel to zoom around the pointer, double-click to switch between **Fit** and **100%**, or enter an exact percentage in the zoom box. Hold the left mouse button on the photo to temporarily hide the frame and bypass luminance and color boost adjustments. The selected input color interpretation still applies.

**Details** reports file information, capture metadata, the encoded color signal, the gain map and reconstructed HDR. Select text to copy it, or right-click with no selection and choose **Copy** for the full report.

### Photo Frame

Toggle **Frame** in **Export** or above the preview to apply a frame to the selection. Click the arrow beside the preview button or right-click the button to choose a [style and background](OUTPUT_FORMATS.md#frame-photo-frame). Click the pencil to edit **Camera** and **Parameters**. Select one photo to type custom captions.

Turning **Frame** off clears custom captions and resets the photo's frame settings to the current defaults. Luminance adjustments are preserved.

### Histogram, waveform and color sampler

Click the histogram button to show or hide the graph. Click the graph to switch between the RGB histogram and waveform. **Settings → Processing → Scope resolution** controls [how many photo pixels are measured](COLOR_PIPELINE.md#scopes-and-color-sampler) without changing the graph size.

Turn on the eyedropper to read a pixel under the pointer. Right-click to pin it while adjusting the image. Right-click again or press **Esc** to unpin.

## Export and tasks

Select one photo to set a custom output name, even when the pool contains other photos. Select several to use each source name. **Source folder** saves each result beside its original. To send all results to one folder, click **Choose…**. HDR Bridge remembers the destination on normal exit. See [Output formats](OUTPUT_FORMATS.md) for controls and defaults.

| Command | What it does |
| --- | --- |
| **Add to queue** | Saves each image's input color interpretation, output options, luminance adjustments and frame settings in a task. |
| **Start all** | Runs pending tasks in queue order. |
| **Export now** | Queues and starts just the new selection. |

HDR Bridge reads the working format, SDR base algorithm and **Preserve SDR base** once when the batch starts. While converting, you can keep browsing, and adding images to the pool preserves the current selection. Export settings and **Clear task status** stay locked until the queue is idle.

Right-click a task to locate its source and output. Once the queue is idle, you can edit a task's settings, use **Start task** to run it individually or use **Clear task status** to return a cancelled task to pending. Drag tasks or press **Ctrl+Up** or **Ctrl+Down** to reorder them.

If every selected image has failed inspection, check **Details** and press **F5** after correcting the files. With a mixed selection, failed images appear in **Tasks** and **Activity** while the other images proceed.

**Activity** starts collapsed. Click the heading to see conversion and verification results. Select text and press **Ctrl+C** to copy it. HDR Bridge remembers whether the panel was open.

## Settings and layout

Click **HDR Bridge** in the workspace to open **Settings** for language (English, Spanish, French, Russian, Japanese or Simplified Chinese), appearance, working format, scope resolution, SDR base generation, Photo Frame defaults, update checks and third-party licenses.

Drag pane dividers to customize the layout. Double-click a divider to reset it or use **Reset layout** to restore the whole layout.

Both **Reset settings** buttons ask for confirmation.

- In the workspace, **Reset settings** restores defaults for all output formats and switches to Ultra HDR JPEG. It turns off Frame in the folder pane and clears frame settings and custom text for every photo in the media pool, including photos with Frame turned off. It keeps Photo Frame defaults, luminance adjustments, the output folder, base name and file conflict policy.
- In **Settings**, **Reset settings** restores defaults on the Settings tabs. Click **Save** to apply the changes or **Cancel** to discard them.

## Updates

The workspace checks for updates in the background. Click the version label or use **Settings** to check manually.

The portable build updates the version indicator in the background and offers to open the GitHub release page on manual checks. The installed build asks before downloading and installing an update. Save or export any unsaved edits first, as installation closes idle windows from the same installation and discards them.

After verification and any Windows permission prompt, HDR Bridge installs the update and restarts. Other copies stay open. Updates never interrupt active conversions. If a queue is running, click the version label after it finishes to install.
