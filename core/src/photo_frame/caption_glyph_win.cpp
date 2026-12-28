#include "caption_glyph.h"
#include <windows.h>
#include <dwrite_2.h>
#include <wrl.h>

namespace hdrbridge::detail {
namespace {
using namespace Microsoft::WRL;

class Character : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IDWriteTextAnalysisSource> {
  WCHAR text[2]{}, locale[LOCALE_NAME_MAX_LENGTH]{};
public:
  UINT32 length = 1;
  explicit Character(int c) {
    GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);
    if (c <= 0xffff) text[0] = WCHAR(c);
    else {
      text[0] = WCHAR(0xd800 + ((c - 0x10000) >> 10));
      text[1] = WCHAR(0xdc00 + (c & 1023));
      length = 2;
    }
  }
  HRESULT STDMETHODCALLTYPE GetTextAtPosition(UINT32 pos, const WCHAR** s, UINT32* n) override {
    *s = pos < length ? text + pos : nullptr;
    *n = pos < length ? length - pos : 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetTextBeforePosition(UINT32 pos, const WCHAR** s, UINT32* n) override {
    *s = pos && pos <= length ? text : nullptr;
    *n = *s ? pos : 0;
    return S_OK;
  }
  DWRITE_READING_DIRECTION STDMETHODCALLTYPE GetParagraphReadingDirection() override {
    return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
  }
  HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32, UINT32* n, const WCHAR** s) override {
    *n = length;
    *s = locale;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetNumberSubstitution(UINT32, UINT32* n, IDWriteNumberSubstitution** sub) override {
    *n = length;
    *sub = nullptr;
    return S_OK;
  }
};

struct SystemFonts {
  ComPtr<IDWriteFactory2> factory;
  ComPtr<IDWriteFontFallback> fallback;
  SystemFonts() {
    if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2),
                                     reinterpret_cast<IUnknown**>(factory.GetAddressOf()))))
      factory->GetSystemFontFallback(&fallback);
  }
};
}

CaptionGlyph system_caption_glyph(int codepoint, float em) {
  static const SystemFonts fonts;
  if (!fonts.fallback) return {};
  auto source = Make<Character>(codepoint);
  UINT32 mapped = 0;
  FLOAT scale = 1;
  ComPtr<IDWriteFont> font;
  if (!source || FAILED(fonts.fallback->MapCharacters(source.Get(), 0, source->length, nullptr, L"Segoe UI",
      DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, &mapped, &font, &scale))
      || !font || mapped != source->length) return {};
  ComPtr<IDWriteFontFace> face;
  UINT32 cp = codepoint;
  UINT16 index = 0;
  DWRITE_GLYPH_METRICS metrics{};
  if (FAILED(font->CreateFontFace(&face)) || FAILED(face->GetGlyphIndices(&cp, 1, &index)) || !index ||
      FAILED(face->GetDesignGlyphMetrics(&index, 1, &metrics))) return {};
  DWRITE_FONT_METRICS fm{};
  face->GetMetrics(&fm);
  CaptionGlyph glyph;
  glyph.advance = metrics.advanceWidth * (em * scale / fm.designUnitsPerEm);
  DWRITE_GLYPH_RUN run{face.Get(), em * scale, 1, &index, &glyph.advance, nullptr, FALSE, 0};
  ComPtr<IDWriteGlyphRunAnalysis> analysis;
  if (FAILED(fonts.factory->CreateGlyphRunAnalysis(&run, nullptr, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
      DWRITE_MEASURING_MODE_NATURAL, DWRITE_GRID_FIT_MODE_DISABLED, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE,
      0, 0, &analysis))) return {};
  RECT rect{};
  constexpr auto type = DWRITE_TEXTURE_ALIASED_1x1;
  if (FAILED(analysis->GetAlphaTextureBounds(type, &rect))) return {};
  glyph.x = rect.left;
  glyph.y = rect.top;
  glyph.width = rect.right - rect.left;
  glyph.height = rect.bottom - rect.top;
  if (!glyph.width || !glyph.height) return codepoint == 0x3000 ? glyph : CaptionGlyph{};
  glyph.alpha.resize(size_t(glyph.width) * glyph.height);
  if (FAILED(analysis->CreateAlphaTexture(type, &rect, glyph.alpha.data(), UINT32(glyph.alpha.size()))))
    return {};
  return glyph;
}
}
