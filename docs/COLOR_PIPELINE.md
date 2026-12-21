# HDR color pipeline

HDR Bridge reads actual source signaling rather than assuming a camera model or file extension implies a transfer function. The input resolver records container-native signaling, embedded ICC information and format-specific HDR representations independently, then resolves the source primaries and transfer. Native signaling includes HEIF/AVIF NCLX and bitstream VUI fallback, HEVC SPS VUI in Panasonic HSP (falling back to BT.2020 HLG when VUI is absent), PNG cICP and JPEG XL structured color encoding. A valid ICC profile can also identify a direct-HDR input when native signaling is absent; matching native and ICC signals are reported together, while conflicts remain visible in Inspector. In either source, CICP transfer 16 is PQ/ST 2084 and transfer 18 is HLG/BT.2100.

## Canonical working representation

The cached HDR image is an oriented, unsigned RGB16 raster encoded as Rec.2020/PQ (ST 2084). It is not a persistent linear floating-point image. Direct Rec.2020/PQ input can retain its decoded PQ samples. Other gamuts and transfers are converted through linear-light calculations before the result is quantized to PQ16. Gamut conversion clips each linear RGB channel independently to 0–10000 nits when encoding PQ16. Source signaling remains separate in Inspector; an optional straight-alpha plane is stored separately from RGB.

HLG is reconstructed with the inverse HLG OETF and BT.2100 OOTF using the source primaries' luminance weights, with the BT.2100 1000-nit reference display and system gamma 1.2. Gain-map reconstruction also operates in linear light. Base and gain map receive the same orientation transform, and output Orientation is 1. PQ16 quantization and its nonnegative, 10000-nit range limit the working representation; a lossless output codec does not undo those limits.

## PQ and HLG output

PQ output encodes absolute luminance with ST 2084. HLG output applies the inverse BT.2100 OOTF and HLG OETF; it is not a metadata-only transfer change. Rec.2020 is the default video gamut. Display P3 is available for supported PQ and HLG outputs. HLG remains a BT.2100 transfer but may be encoded with either Rec.2020 or Display P3 primaries where the selected output exposes that option. When a channel exceeds full HLG code, the encoder recalculates the shared gain from the clipped luminance to preserve the levels of channels that remain within range.

## Ultra HDR and gain maps

Gain-map inputs reconstruct HDR from an SDR base, gain map, item relationship and family-specific metadata. ISO Ultra HDR / Adobe `hdrgm` XMP JPEG, Apple auxiliary/MPF, ISO `tmap` HEIF/HEIC, OPPO trailing-`jxrs` HEIC, gain-map AVIF `tmap`, gain-map TIFF SubIFD and gain-map JPEG XL (`jhgm`) remain separate input paths. Mono and RGB input maps are decoded according to their actual raster channel layout. The SDR base is linearized using its signaled gamut and transfer curves before gain application, applying the alternate `tmap` gamut and Adaptive HDR ICC reference white when specified. JPEG XL supports sRGB, BT.709, linear and valid custom gamma base transfer functions, and TIFF reads the base RGB transfer curves and primaries from ICC. The reconstructed result is converted to the Rec.2020/PQ RGB16 working image.

Ultra HDR decodes the working PQ16 image to linear light to derive an SDR base and ISO gain map. It uses a content-dependent peak with sparse-highlight protection instead of the 10000-nit PQ code-space ceiling. It supports mono or true per-channel RGB maps and defaults to a full-resolution RGB map. Gain-map JPEG XL and AVIF instead use a true per-channel RGB map only and default to full resolution; Display P3 and Rec.2020 SDR base gamuts are available, with Display P3 as the default. These are reconstructed HDR representations, not PQ/HLG metadata aliases.

## Photo Frame

Direct outputs compose the frame on the canonical HDR raster, blending source alpha over the blurred background. Gain-map outputs — Ultra HDR JPEG and gain-map AVIF or JPEG XL — frame the unframed SDR/HDR pair with shared geometry and recompute the gain map from the framed pair. Background blur uses adaptive resolution capped at 1024 px on the long edge. Captions read source EXIF with XMP fallback when available. The output omits both source metadata packets. Live previews use a smaller blur buffer and an approximate tone curve. Gain-map AVIF and JPEG XL use a clipped SDR base for the exported background, while Ultra HDR uses the library tone mapper. This can change background brightness and fine highlights compared with the preview.

## SDR input and luminance mapping

On Windows and Android, SDR inputs expand to Rec.2020/PQ at a 203-nit reference white. Optional luminance mapping adjusts peak luminance in the PQ domain with a Schlick-bias curve (inverse for dimming) and optional ICtCp color boost. Luminance mapping clips each linear Rec.2020 channel independently to 0–10000 nits. Color boost applies only when raising luminance; after clipping negative RGB values to zero, it restores the pre-boost luminance, subject to the final 10000-nit channel limit. For HDR input, preview and export use the full-resolution, alpha-weighted Rec.2020 luminance at the 99.95th percentile. If that percentile is zero, isolated highlights use the maximum visible luminance as the reference. An entirely black image bypasses mapping. For SDR input the reference is 203 nits.

The multiplier scales the reference, with a maximum target of 10000 nits. At 1× the mapping is bypassed. The luminance curve maps the reference to the selected absolute target before RGB clipping. Highlights above the reference can exceed the target. At 0× or a target of 0 nits, the same curve maps the reference to black while retaining any excess PQ signal from brighter pixels.

## scRGB output

FP16 JPEG XR decodes the Rec.2020/PQ RGB16 image to linear light and converts it to scRGB using 1.0 = 80 nits.

## Presentation

The Windows application embeds an optional native HDR Edit & Preview canvas using a linear FP16 swap chain, with live luminance, histogram, tone-curve and Frame preview. Android also uses the shared FP16 scRGB preview raster, with gamut and transfer signaling matched to its native HDR surface. Both native previews decode at full resolution when memory permits, build 1/2-stepped linear-light mipmap levels with fallback to uploaded levels, and split oversized textures (`D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION` on Windows, `GL_MAX_TEXTURE_SIZE` on Android) into `RGBA16F` tiles with a one-texel seam overlap. Minified rendering uses area sampling in linear scRGB and blends adjacent mip levels near each transition. Bounded preview resizing and alpha compositing are calculated in linear light. The Web application uses the browser's native `<img>` presentation for supported Blob formats; formats the browser cannot display report preview unavailability rather than falling back to an SDR simulation.
