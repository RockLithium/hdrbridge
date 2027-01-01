# Source representation and metadata

Inspector data is read from the source container. The canonical HDR working raster is never substituted for the encoded source representation.

## Input readers

| Input | Representation and metadata read |
|---|---|
| HEIF/HIF direct HDR | HEVC bit depth/chroma, native NCLX CICP/range and embedded ICC as separate signals, resolved color, Exif/XMP items, `clap`/`irot`/`imir` and Exif Orientation |
| HEIF/HEIC gain map | SDR base, auxiliary/`tmap` or trailing `jxrs` gain-map relationships, actual map channels, Exif/XMP, `clap`/`irot`/`imir`, Exif Orientation, base ICC/NCLX, `tmap` color profile, `HAGC`/`lumi` reference white and gain-map metadata |
| Panasonic HSP | HSP container, HEVC bit depth/chroma, HEVC SPS VUI or HSP BT.2020 HLG default fallback, Exif/GPS, XMP and IFD0 Orientation |
| Direct HDR AVIF | AV1 bit depth/chroma, native NCLX CICP/range and embedded ICC as separate signals, resolved color, Exif/XMP items, `clap`/`irot`/`imir` and Exif Orientation |
| AVIF gain map | Base, map and `tmap` item relationships, Exif/XMP, `clap`/`irot`/`imir`, Exif Orientation, base and alternate color signaling and ISO gain-map metadata |
| JPEG / JFIF / Ultra HDR / Adobe XMP / Apple JPEG | base SOF and MPF/gain-map JPEG independently; APP1 Exif/XMP, APP2 ICC, Orientation, Adobe gain-map XMP and ISO gain-map metadata |
| JPEG XL | integer or floating-point representation, native structured color or actual embedded ICC, Exif and `xml ` boxes for direct and gain-map inputs, codestream Orientation; native color is labeled `CICP equivalent` |
| JPEG XR | exact pixel format (incl. RGB555/565, BGR101010, FP16, Float32), color-context and metadata-query status |
| PNG | RGB/RGBA/Gray/Indexed (incl. narrow range, `tRNS`), validated cICP and iCCP as separate signals, resolved color, eXIf and XMP iTXt |
| TIFF | sample format/bit depth, ICC interpretation, Orientation, XMP and camera Exif from the primary IFD and Exif IFD |
| WebP | 8-bit RGB/RGBA (first frame if animated), ICCP, Exif/Orientation and XMP |
| GIF | GIF87a/89a indexed (first frame if animated), transparency and `ICCRGBG1012` ICC |
| BMP | 1/4/8/16/24/32-bit uncompressed or bitfields DIB, optional alpha mask and V5 embedded ICC |
| OpenEXR | selected part and layer, channel layout and sample type, compression, chromaticities, white luminance, color signaling source, `adobe:xmp` XMP and `hdrbridgeExif` Exif |

Exif, XMP, ICC and Orientation report `Present`, `Absent`, `Unsupported` or `Read error`. JPEG range is `Unknown` when there is no authoritative signal.

Direct HDR classification does not require native CICP/NCLX. The resolver may obtain PQ or HLG primaries and transfer from a valid embedded ICC, including its `cicp` tag. Inspector preserves `Native`, `ICC`, `Native + ICC`, `Conflict` or `Unknown` as the signaling source instead of replacing the source representation with the canonical master description. Inspector also reports `colorModel`, `isFloat`, `hasAlpha`, `inputInterpretation` when overridden, and `signalWarning` when a signaling conflict or fallback occurs.

Windows and Android show available camera, lens, shooting time and exposure fields (omitting GPS coordinates) in **Details**, reading embedded Exif and XMP from JPEG (first 1 MiB), HEIF, AVIF, TIFF, HSP, PNG, JPEG XL, WebP and OpenEXR; missing camera fields do not affect the technical report.

## Output preservation

On Android, inspection and conversion can read only the metadata supplied by the file provider; Android may redact photo locations, so GPS fields can be missing even with **EXIF** enabled. On Android 10 or later, the [gallery's copy and move commands](../android/README.md#copying-and-moving-originals) request original bytes when reading directly from a MediaStore image URI, while files opened through **Folders** or **System picker** use the bytes supplied by the document provider. The conversion rules below apply to exports.

| Output                      | Preserved or generated                                                            | Current boundary                                                                        |
| --------------------------- | --------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------- |
| Ultra HDR JPEG              | normalized Exif, ordinary single-segment XMP, SDR-base ICC and ISO gain-map metadata | Extended XMP and source gain-map XMP are not copied                                  |
| HDR PNG                     | normalized eXIf, XMP, cICP and (for PQ) target ICC                                | HLG outputs omit ICC; source color signaling is replaced by the selected output space   |
| AVIF / HEIF                 | normalized Exif/XMP items plus target NCLX (and ISO `tmap` metadata for gain maps) | conflicting source ICC/color signaling is not copied                                    |
| JPEG XL                     | normalized EXIF/XMP boxes and native PQ/HLG structured color (direct) or SDR base color (gain-map) | direct output uses structured color without ICC                                         |
| Direct HDR TIFF             | XMP, HDR-aware CICP ICC, Orientation 1 and Software tag                           | arbitrary source EXIF IFD cloning is not implemented                                    |
| FP16 scRGB JPEG XR          | WIC pixel format and codec properties                                             | current WIC encoder does not clone Exif/XMP/ICC payloads                                |
| OpenEXR | `chromaticities`, `whiteLuminance`, `colorInteropID` where defined, `acesImageContainerFlag` for uncompressed FP16 ACES, `adobe:xmp` XMP and `hdrbridgeExif` Exif | Exif is stored in a custom `hdrbridgeExif` attribute that other readers may ignore |
| Photo Frame (standard outputs) | target color signaling (and recomputed gain-map metadata for JPEG/AVIF/HEIC/JXL); captions from source EXIF with ordinary XMP fallback | Framed outputs omit source EXIF and XMP. In a mixed selection on Windows, the EXIF and XMP controls apply only to photos with Frame off. |

Apple, gain-map-container and Ultra HDR relationship metadata is input reconstruction data. It is removed after reconstruction when it would misdescribe a new direct-HDR output. Camera Exif is retained where the destination encoder supports it.

When retained, Exif is rebuilt without vendor MakerNote (`0x927C`) entries or their unreferenced data. Image dimensions follow the output raster and Exif ColorSpace is set to uncalibrated. Other supported camera, lens, exposure, date, GPS and copyright fields are retained, with Orientation normalized to 1. This output policy is shared by Windows, Web and Android; it does not change source files or Inspector metadata. Exif that cannot be parsed safely is omitted rather than copied unchecked.
