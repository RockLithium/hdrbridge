# HDR color pipeline

HDR Bridge reads actual source signaling rather than assuming a camera model or file extension implies a transfer function. The input resolver records container-native signaling, embedded ICC information and format-specific HDR representations independently, then resolves the source primaries and transfer. Native signaling includes HEIF/AVIF NCLX and bitstream VUI fallback, HEVC SPS VUI in Panasonic HSP (falling back to BT.2020 HLG when VUI is absent), PNG cICP and JPEG XL structured color encoding. A valid ICC profile can also identify a direct-HDR input when native signaling is absent; matching native and ICC signals are reported together, while conflicts remain visible in Inspector. In either source, CICP transfer 16 is PQ/ST 2084 and transfer 18 is HLG/BT.2100.

On Windows and Android, **Interpret Image** overrides the input primaries and transfer together or separately. Auto follows the decoded signal for each component. Overrides apply to decoded RGB values after range expansion and YCbCr conversion, where applicable. Images with gain maps and CMYK images retain their original interpretation. ICC profiles without separable primaries and transfer curves require either Auto for both components or a full override. Manual Linear interpretation uses 80 or 203 nits per unit and a measured luminance reference.

OpenEXR Auto assumes linear values and uses `acesImageContainerFlag`, then a recognized `colorInteropID`, then `chromaticities`, falling back to Rec.709 primaries. In multipart files, the first part's color ID takes precedence over the selected part's ID. Inspector flags conflicting color signals. A positive, finite `whiteLuminance` sets the nits per unit, defaulting to 203.

**Interpret Image** also includes DaVinci Wide Gamut Linear, ACEScc and ACEScct (AP1), DaVinci Intermediate and camera log presets. These use 203 nits per linear unit, placing 18% gray at 36.54 nits. Below encoded black, ACEScct follows its linear segment, while ACEScc mirrors the curve to recover negative linear values from DaVinci Resolve exports.

Select the camera log preset manually for stills that retain the original log signal. HDR Bridge recovers scene-linear RGB without applying a viewing LUT or the BT.2100 PQ OOTF. ARRI LogC3 uses the EI 800 curve.

## Canonical working representation

The cached HDR image is an oriented Rec.2020 RGB raster with an optional separate straight-alpha plane; source signaling stays separate in Inspector. Working format defaults to PQ16, while Windows and Android also offer Linear FP32 in **Settings** and Web uses Auto and PQ16. In PQ16, pixels are stored as unsigned Rec.2020/PQ RGB16 at 6 bytes per pixel: direct Rec.2020/PQ inputs can retain decoded samples, whereas other gamuts and transfers convert in linear light and clip each channel independently to 0–10000 nits. In Linear FP32, pixels are stored as linear Rec.2020 floats in nits at 12 bytes per pixel, retaining negative components and highlights above 10000 nits.

HLG is reconstructed with the inverse HLG OETF and BT.2100 OOTF using the source primaries' luminance weights, with the BT.2100 1000-nit reference display and system gamma 1.2. Gain-map reconstruction also operates in linear light. Base and gain map receive the same orientation transform, and output Orientation is 1. A lossless output codec does not undo earlier quantization or clipping.

## PQ and HLG output

PQ output encodes absolute luminance with ST 2084. HLG output applies the inverse BT.2100 OOTF and HLG OETF; it is not a metadata-only transfer change. Rec.2020 is the default video gamut. Display P3 is available for supported PQ and HLG outputs. HLG remains a BT.2100 transfer but may be encoded with either Rec.2020 or Display P3 primaries where the selected output exposes that option. When a channel exceeds full HLG code, the encoder recalculates the shared gain from the clipped luminance to preserve the levels of channels that remain within range.

## Ultra HDR and gain maps

Gain-map inputs reconstruct HDR from an SDR base, gain map, item relationship and family-specific metadata. ISO Ultra HDR / Adobe `hdrgm` XMP JPEG, Apple auxiliary/MPF, ISO `tmap` HEIF/HEIC, OPPO trailing-`jxrs` HEIC, gain-map AVIF `tmap`, gain-map JPEG XL (`jhgm`) and gain-map TIFF SubIFD remain separate input paths. Mono and RGB input maps are decoded according to their actual raster channel layout. The SDR base is linearized using its signaled gamut and transfer curves before gain application, applying the alternate `tmap` gamut and Adaptive HDR ICC reference white when specified. JPEG XL supports sRGB, BT.709, linear and valid custom gamma base transfer functions, and TIFF reads the base RGB transfer curves and primaries from ICC. Reconstructed gain-map inputs write directly to the active working format, except gain-map JPEG starts from the decoder's linear FP16 output and gain-map AVIF passes through PQ16 even in Linear FP32 mode. Gain-map encoders receive a bounded Rec.2020/PQ16 image after luminance and color adjustments.

Ultra HDR JPEG uses a Display P3 SDR base and a content-dependent HDR capacity with sparse-highlight protection. It supports mono and RGB gain maps. Gain-map AVIF, HEIC and JPEG XL support Display P3 (default) and Rec.2020 SDR bases with RGB gain maps. All four formats default to full-resolution RGB gain maps.

All four formats generate the SDR base from the adjusted photo before adding a frame unless **Preserve SDR base** is enabled and an SDR base is available. On Windows and Android, **Settings → Processing → SDR base** selects **Adaptive** (default) or **Reinhard** for generated bases, and each batch uses the settings in effect when it starts. Web uses Adaptive.

**Preserve SDR base** (off by default) keeps the original SDR appearance before luminance and color adjustments for SDR inputs and gain-map inputs with an SDR base, converting the base to the output gamut and re-encoding it; other inputs still use the selected curve, and the HDR target and preview are unchanged. Dimming can require negative log gains, and lossy coding, reduced map resolution, monochrome maps or displays applying only part of the gain can introduce larger color or tone differences.

In the base gamut, let `M = max(R, G, B)` in linear nits. For Adaptive, the peak `P` is the 99.95th percentile of `αM`, measured in 0.25-nit bins, with `α = 1` for opaque pixels. A modified extended Reinhard tone-mapping curve uses 203 nits as SDR white and an empirical coefficient of 1.6.

```text
x = M / 203
W = max(1, P / 203)
a = 1 - 1.6 (W - 1) / W²
y = min(1, x (a + x / W²) / (1 + a x))
```

Reinhard uses the same equation with fixed `W = 10000 / 203` and `a = 1`. Each linear channel is divided by 203 and scaled by `y / x` before sRGB encoding. Black stays black. In Adaptive mode, when `P ≤ 203`, values up to SDR white pass through unchanged. Pixels above the curve's white point map their brightest channel to SDR white while preserving their RGB ratios. The gain map is computed against the HDR image, whose highlights remain available for reconstruction.

Gain-map AVIF and HEIC encode each channel's full log-gain range without outlier clipping so isolated highlights retain their color, at the cost of coarser quantization at a given bit depth. Chroma subsampling, gain-map downscaling and lossy compression can still shift colors around bright edges.

Gain-map AVIF, HEIC and JPEG XL set the display headroom for full reconstruction from the highest linear RGB channel in the final HDR image, including any frame. When that peak is at or below SDR white, they signal 1/128 stop above SDR white so a display with a small amount of HDR headroom can still apply the full gain.

## Photo Frame

Direct outputs compose the frame on the canonical HDR raster, blending source alpha over the frame background. Gain-map outputs — Ultra HDR JPEG and gain-map AVIF, HEIC or JPEG XL — frame the unframed SDR/HDR pair with shared geometry and recompute the gain map from the framed pair. Background blur uses adaptive resolution capped at 1024 px on the long edge. Captions read source EXIF with XMP fallback when available. The output omits both source metadata packets. Blurred gain-map backgrounds use the adjusted photo and the selected tone curve even when preserving the original SDR foreground. Live previews use a smaller blur buffer and an approximate tone curve, so background brightness and fine highlights can differ from the export.

Inset and Overlay draw white captions over a soft shadow. Inset sets HDR text white to the adjusted photo's P99.95 luminance clamped to 203–1000 nits (in live preview, estimated from the luminance target), while Overlay uses 203 nits over a darkened bottom gradient.

## SDR input and luminance mapping

On Windows and Android, SDR inputs expand to Rec.2020 at a 203-nit reference white. Optional luminance mapping adjusts peak luminance in the PQ domain with a Schlick-bias curve (inverse for dimming) and optional ICtCp color boost when raising luminance. For HDR input, preview and export use the full-resolution, alpha-weighted Rec.2020 luminance at the 99.95th percentile, or the maximum visible luminance when that percentile is zero; a zero reference bypasses mapping. For SDR input the reference is 203 nits. The multiplier scales the reference, `1×` bypasses mapping, highlights above the reference can exceed the target, and `0×` or `0 nits` maps the reference to black while retaining any excess PQ signal from brighter pixels.

In PQ16, multiplier targets cap at 10000 nits and mapped linear Rec.2020 channels clip independently to 0–10000 nits after mapping; color boost clips negative RGB to zero and restores pre-boost luminance within that 10000-nit channel limit. In Linear FP32, multiplier adjustments extend the PQ formula above 10000 nits, and color boost adds the ICtCp delta computed within 0–10000 nits back onto the unclipped linear RGB. Because negative RGB components can cancel positive ones in the luminance sum, pixels with nonpositive luminance pass through unchanged, while pixels with luminance just above zero can have individual channels strongly amplified when brightening.

## Linear output

FP16 JPEG XR converts the working image to linear scRGB at 1.0 = 80 nits, and OpenEXR converts it to the selected linear gamut at 1.0 = 203 nits (premultiplied when alpha is present, with FP16 clamping channels to ±65504); both decode PQ16 to linear light when PQ16 is active.

## Scopes and color sampler

The Windows and Android previews measure the adjusted photo in linear Rec.2020 before display conversion. The sampler reads one full-resolution preview pixel at any zoom level and reports R, G, B and luminance Y (`0.2627 R + 0.6780 G + 0.0593 B`) in nits before alpha compositing. Alpha (A) appears only for non-opaque pixels. Points outside the photo or cut off by rounded Frame corners read zero.

The RGB histogram counts each channel in 1024 equal PQ intervals. The plot smooths each bin with its two neighbors (25%, 50%, 25%) and keeps the highest smoothed count in each physical display column. The waveform overlays the three channels, with horizontal position in the photo along the bottom and channel brightness on the vertical axis. Both scopes multiply RGB by alpha, use a PQ scale from 0 to 10000 nits and include the entire photo regardless of zoom or Frame. A Linear FP32 sample can fall outside this scale and appear at the nearest endpoint in the graph.

**Settings → Processing → Scope resolution** controls how many source pixels contribute to the histogram and waveform. **Auto** (default) samples every pixel up to a 4096-pixel long edge, then scales the sampling grid proportionally to that limit. **Low** uses one quarter of each dimension, **Medium** uses half and **High** samples every pixel. Reduced sampling can miss isolated highlights. Choose **High** to include them. This setting has no effect on the sampler, the luminance reference, preview detail or export.

Windows renders the graph at the display's pixel density. Changing **Scope resolution** leaves the panel size and line widths unchanged. While you drag a slider, the previous graph stays visible until the new one is ready.

## Presentation

Windows and Android decode the editing preview at full resolution when memory permits, using `RGBA16F` scRGB in PQ16 mode and `RGBA32F` linear Rec.2020 in Linear FP32 mode. Preview resizing and alpha compositing use linear light.

On Windows, the HDR canvas uses a linear FP16 swap chain. Single-texture previews build 1/2-stepped linear-light mipmaps (via a D3D11 compute shader for opaque images, or on the CPU for transparent images and fallback) and blend adjacent levels with linear-light area sampling. If either dimension exceeds 16,384 pixels or the decoded preview reaches 2 GiB, Windows splits it into textures up to 8,192 pixels per side with 16 pixels of padding along internal edges. The GPU generates mipmaps for each tile. The preview premultiplies RGB by alpha before filtering, including for thumbnails and tiles, then unpremultiplies the filtered sample before color adjustments. Photo Frame backgrounds use linear FP16. The color sampler reads the full-resolution raster, and the scopes count only samples inside each tile's own bounds to avoid double-counting the padding.

Android matches gamut and transfer signaling to its native HDR surface. Images exceeding `GL_MAX_TEXTURE_SIZE` are split into tiles with a one-texel overlap. Mipmaps are generated in linear light, halving each dimension at every level and rounding up. Rendering uses area sampling and blends adjacent mipmap levels during transitions.

For opaque images that fit in a single texture, Android attempts GPU mipmap generation first. If generation or frame-background readback fails, it discards all mipmap levels except the full-resolution texture and attempts to rebuild them on the CPU. Other images use CPU generation directly. If uploading a CPU-generated level fails, previously uploaded levels remain available.

The Web application uses the browser's native `<img>` presentation for supported Blob formats; formats the browser cannot display report preview unavailability rather than falling back to an SDR simulation.
