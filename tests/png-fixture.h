#pragma once

#include <png.h>
#include <cstdio>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <vector>

inline constexpr png_byte rotated_exif[]{'I','I',42,0,8,0,0,0,1,0,0x12,1,3,0,1,0,0,0,6,0,0,0,0,0,0,0};

struct PngFixture {
  bool hdr = true;
  bool alpha = false;
  std::span<const png_byte> exif{};
  bool xmp = false;
};

template<class Sample>
void write_png16(const std::filesystem::path& path, unsigned width, unsigned height,
                 Sample sample, PngFixture options = {}) {
  const unsigned channels = options.alpha ? 4u : 3u;
  std::vector<png_byte> row(width * channels * 2);
  FILE* file = nullptr;
  if (_wfopen_s(&file, path.c_str(), L"wb") || !file) throw std::runtime_error("PNG fixture open failed");
  auto png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  auto info = png ? png_create_info_struct(png) : nullptr;
  if (!info) {
    if (png) png_destroy_write_struct(&png, nullptr);
    std::fclose(file);
    throw std::runtime_error("Cannot create PNG fixture writer");
  }
  if (setjmp(png_jmpbuf(png))) {
    png_destroy_write_struct(&png, &info);
    std::fclose(file);
    throw std::runtime_error("PNG fixture write failed");
  }
  png_init_io(png, file);
  png_set_IHDR(png, info, width, height, 16, options.alpha ? PNG_COLOR_TYPE_RGBA : PNG_COLOR_TYPE_RGB,
               PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
  png_write_info(png, info);
  if (options.hdr) {
    const png_byte cicp[]{9, 16, 0, 1};
    png_write_chunk(png, reinterpret_cast<png_const_bytep>("cICP"), cicp, sizeof(cicp));
  }
  if (!options.exif.empty())
    png_write_chunk(png, reinterpret_cast<png_const_bytep>("eXIf"), options.exif.data(), options.exif.size());
  if (options.xmp) {
    static constexpr char kXmpPayload[] =
        "XML:com.adobe.xmp\0\0\0\0\0"
        "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">"
        "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\"/>"
        "</x:xmpmeta>";
    png_write_chunk(png, reinterpret_cast<png_const_bytep>("iTXt"),
                    reinterpret_cast<const png_byte*>(kXmpPayload),
                    sizeof(kXmpPayload) - 1u);
  }
  for (unsigned y = 0; y < height; ++y) {
    for (unsigned x = 0; x < width; ++x) {
      for (unsigned c = 0; c < channels; ++c) {
        const auto v = sample(x, y, c);
        const size_t offset = (x * channels + c) * 2;
        row[offset] = static_cast<png_byte>(v >> 8);
        row[offset + 1] = static_cast<png_byte>(v);
      }
    }
    png_write_row(png, row.data());
  }
  png_write_end(png, info);
  png_destroy_write_struct(&png, &info);
  if (std::fclose(file)) throw std::runtime_error("PNG fixture close failed");
}
