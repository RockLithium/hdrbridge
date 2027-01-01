# Conversion fidelity and lossless encoding

HDR fidelity and lossless compression are different claims.

**Fidelity** means preserving intended HDR luminance, dynamic range, hue and gamut relationships to the precision and gamut of the destination.

**Lossless** means a codec reproduces the exact discrete buffer supplied to its encoder. A lossless output codec does not make the entire source-to-output operation bit-exact: source decode, chroma reconstruction, gamut conversion, transfer conversion and quantization may occur first.

## Input reconstruction

Accepted HDR inputs are decoded or reconstructed in linear light into an oriented Rec.2020 working image. Working format defaults to PQ16, while Windows and Android also offer Linear FP32. In PQ16, encoding to unsigned RGB16 introduces quantization and clips negative Rec.2020 components and highlights above 10000 nits even when source and destination codecs are lossless. In Linear FP32, signed and extended Rec.2020 values are preserved through adjustment and gamut conversion until final output encoding; PQ/HLG outputs clip to their range, FP16 scRGB retains them within FP16 range, and gain-map encoders receive bounded PQ16.

| Input                            | Path to the working HDR image                                                                     | Characterization                                                                          |
| -------------------------------- | ------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------- |
| Ultra HDR / Adobe XMP JPEG       | SDR base plus ISO or Adobe hdrgm XMP gain-map reconstruction                                      | Preserves HDR intent within JPEG, map resolution and metadata precision; not lossless     |
| Apple Adaptive HDR HEIC/JPEG | Apple auxiliary or MPF gain map reconstructed using its color and gain-map metadata | High-precision reconstruction within source encoding limits |
| ISO gain-map HEIF/HEIC (`tmap`) | ISO gain map reconstructed in its signaled base or alternate gamut | High-precision reconstruction within source encoding limits |
| OPPO `jxrs` HEIC | SDR HEVC base plus trailing `jxrs` JPEG gain map and linear boost metadata | High-precision reconstruction using base gain-map metadata; vendor `hdr.transform.data` is not applied |
| Gain-map AVIF                    | `tmap` item graph plus ISO metadata                                                               | High-precision metadata-defined reconstruction; source encoding limits remain             |
| Gain-map JPEG XL (`jhgm`)        | SDR base plus `jhgm` gain-map box and ISO metadata                                                | Metadata-defined HDR reconstruction; base/map codec loss and resampling remain            |
| Gain-map TIFF                    | TIFF SubIFD plus ISO metadata                                                                     | High-precision metadata-defined reconstruction; source encoding limits remain             |
| Direct PQ HEIF/HSP/AVIF/PNG/TIFF/JXL | Rec.2020/PQ samples retained in PQ16; other gamuts or Linear FP32 convert in linear light | Mathematically defined and high-fidelity; source codec losses cannot be recovered |
| Direct HLG HEIF/HSP/AVIF/PNG/TIFF/JXL | Inverse HLG OETF and BT.2100 OOTF using the reference display model | High-fidelity for the same display model, not code-value lossless |
| FP16/FP32 scRGB JXR (FP32 on Windows/Android) | Linear scRGB at 80 nit reference white, converted to Rec.2020 | PQ16 clips negative or >10000-nit Rec.2020 values; Linear FP32 retains them |
| OpenEXR (Windows/Android) | One flat RGB, Y or Y/RY/BY layer with optional alpha | Auto assumes linear Rec.709 when color signaling is absent; untagged wide-gamut or log sources require Interpret Image |

On Web, an ordinary SDR file without gain-map, PQ or HLG data is rejected. On Windows and Android, SDR inputs decode to Rec.2020 at a 203-nit reference white; WebP/GIF/BMP with a valid PQ or HLG ICC use the direct-HDR path, and CMYK requires a matching ICC profile while rejecting conflicting PQ/HLG tags.

For multipart or multilayer OpenEXR, HDR Bridge reads the full-resolution level of one flat scanline or tiled layer (preferring RGB over Y or Y/RY/BY) and crops or pads to the display window. It skips deep data and parts tagged with the `data` color ID. A `data` ID on the first part applies to the whole file.

Subsampled RY/BY channels use OpenEXR's chroma reconstruction filter in floating point without the optional saturation correction. `HALF` and `FLOAT` channels retain their numeric scale, while `UINT` channels normalize to 0–1. Nonzero RGB at zero alpha is retained for unframed EXR output within the limits of the working and output formats. Preview and compositing treat those pixels as transparent.

## Output characterization

| Output                      | Fidelity                                                                                                       | Lossless scope                                                                                                                                                      |
| --------------------------- | -------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Ultra HDR JPEG              | Display-adaptive HDR reconstruction; map scale, channel choice and JPEG compression are approximations         | Not lossless                                                                                                                                                        |
| RGB16 PQ/HLG PNG            | High precision within the selected gamut and transfer                                                          | Deflate is exact for the target RGB16 buffer                                                                                                                        |
| Direct PQ/HLG AVIF          | Compact HDR with 10-bit or 12-bit quantization and AV1 compression                                             | Not lossless                                                                                                                                                        |
| RGB ISO gain-map AVIF       | Display-adaptive HDR with an SDR base and full-resolution RGB map by default                                   | Not lossless                                                                                                                                                        |
| Direct PQ/HLG HIF           | Compact HDR with 10-bit or 12-bit quantization and HEVC compression (4:4:4 by default)                         | Not lossless                                                                                                                                                        |
| RGB ISO gain-map HEIC       | Display-adaptive HDR with an HEVC SDR base and full-resolution RGB map (10-bit 4:2:0 by default)               | Not lossless                                                                                                                                                        |
| RGB16 PQ/HLG JPEG XL        | High precision; optional lossy modes affect it                                                                 | Lossless mode is exact for the target RGB16 buffer                                                                                                                  |
| RGB ISO gain-map JPEG XL    | Display-adaptive HDR with an SDR base and full-resolution RGB map by default                                   | Not end-to-end lossless                                                                                                                                             |
| RGB16 PQ TIFF               | High precision with HDR-aware CICP ICC signaling and an application-compatible large-strip layout              | Deflate and uncompressed modes are both exact for the target RGB16 buffer                                                                                           |
| FP16 scRGB JPEG XR          | High-fidelity linear representation of the working image within FP16 range                                | Lossless mode is exact for the target FP16 representation                                                                                                           |
| Linear OpenEXR | Linear values in the selected gamut; FP16 clamps to ±65504 while FP32 retains finite floats | ZIP and uncompressed modes are exact for the target FP16/FP32 buffer; alpha is clamped to 0–1 and quantized to 16 bits in the working image |
| Gain-map extraction         | Exposes the encoded map rather than reconstructing an HDR image                                                | Original JXL is byte-exact; original JPEG and OPPO `jxrs` HEIC preserve embedded JPEG scan data; PNG/TIFF preserve decoded samples; JPEG re-encode is lossy |
| Photo Frame (standard outputs) | Direct outputs preserve opaque photo interiors outside rounded corners, captions, shadows and gradients before encoding; gain-map JPEG/AVIF/HEIC/JXL preserve the same regions in both SDR and HDR and recompute the gain map | Same codec scope as the underlying output format |

Gain maps cannot recover colors clipped during conversion to the selected output gamut.

Each encoder is followed by a format-appropriate readback check, except for portable jxrlib JPEG XR builds on Web and Android. Verification covers structure, color signaling, dimensions, numerical range where measured and, where applicable, exact equality with the encoder input buffer.

Quantization can turn very dark pixels or even an entire image black. If a nonblack HDR image reconstructs as entirely black during gain-map export, HDR Bridge records this in `verification.checks` and allows the export. Standalone `verify` has no reference image for this comparison.
