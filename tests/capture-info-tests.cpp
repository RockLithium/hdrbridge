#include "metadata/capture_info.h"
#include "hdrbridge_core.h"
#include "test-directory.h"
#include "png-fixture.h"
#include <iostream>
#include <fstream>

int main() try {
  using namespace hdrbridge;
  const UniqueTempDir temp("hdrbridge-capture");
  const auto directory=temp.path/u8"\u62cd\u6444";
  std::filesystem::create_directory(directory);
  const auto source=directory/"photo.png";
  const png_byte exif[]={'I','I',42,0,8,0,0,0,1,0,0x0f,1,2,0,5,0,0,0,26,0,0,0,0,0,0,0,'T','E','S','T',0};
  write_png16(source,64,48,[](unsigned x,unsigned y,unsigned c){return 30000+x*135+y*45+c*227;},{.exif=exif});
  const auto check=[](auto path) {
    const auto fields=capture_info(path);
    if (fields.value("Make","")!="TEST" || fields.contains("GPSLatitude"))
      throw std::runtime_error("Missing or invalid camera fields in "+path.filename().string()+" "+fields.dump());
  };
  check(source);
  const auto tiff=temp.path/"ifd.tiff";
  std::ofstream(tiff,std::ios::binary).write(reinterpret_cast<const char*>(exif),sizeof(exif));
  check(tiff);
  const png_byte badXmp[]={'I','I',42,0,8,0,0,0,2,0,
      0x0f,1,2,0,5,0,0,0,38,0,0,0, 0xbc,2,1,0,24,0,0,0,99,0,0,0,
      0,0,0,0,'T','E','S','T',0};
  std::ofstream(tiff,std::ios::binary).write(reinterpret_cast<const char*>(badXmp),sizeof(badXmp));
  check(tiff);
  for(const char* mode:{"png-pq16","jxl-pq16","avif-pq10","heif-pq10","ultrahdr","exr"}) {
    const auto path=directory/(std::string(mode)+".image");
    ConversionOptions options;
    options.mode=mode;
    options.copy_exif=true;
    auto result=convert(source,path,options);
    if (!result.success) throw std::runtime_error("Capture fixture encode failed for "+std::string(mode));
    check(path);
  }
  // A RIFF metadata-only fixture exercises odd-length padding without a pixel decode.
  const auto webp=temp.path/"capture.webp";
  std::ofstream out(webp,std::ios::binary);
  out.write("RIFF\x2c\0\0\0WEBPEXIF\x1f\0\0\0",20);
  out.write(reinterpret_cast<const char*>(exif),sizeof(exif));
  out.put('\0');
  out.close();
  check(webp);
  return 0;
} catch (const std::exception& e) {
  std::cerr<<e.what()<<'\n';
  return 1;
}
