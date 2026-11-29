#include "output_naming.h"

#include <chrono>
#include <fstream>
#include <iostream>

int main() {
  using hdrbridge::desktop::CollisionPolicy;
  using hdrbridge::desktop::NamingRequest;
  NamingRequest request;
  request.source = LR"(C:\images\portrait.heic)";
  request.use_source_folder = true;
  request.base_name = L"portrait-edit";
  request.suffix = L"_master";
  request.mode = L"jxl-pq16";
  request.collision = CollisionPolicy::overwrite;
  const auto output = hdrbridge::desktop::resolve_output_path(request);
  if (output != std::filesystem::path(LR"(C:\images\portrait-edit_master.jxl)")) {
    std::cerr << "resolved output mismatch\n";
    return 1;
  }
  if (hdrbridge::desktop::extension_for_mode(L"ultrahdr") != L".jpg" ||
      hdrbridge::desktop::extension_for_mode(L"png-pq16") != L".png" ||
      hdrbridge::desktop::extension_for_mode(L"jxr-scrgb-fp16") != L".jxr" ||
      hdrbridge::desktop::extension_for_mode(L"avif-pq10") != L".avif" ||
      hdrbridge::desktop::extension_for_mode(L"tiff-pq16") != L".tif" ||
      hdrbridge::desktop::extension_for_mode(L"gainmap-extract", L"original", L"map.jxl") != L".jxl" ||
      hdrbridge::desktop::extension_for_mode(L"gainmap-extract", L"original", L"map.heic") != L".png" ||
      hdrbridge::desktop::extension_for_mode(L"gainmap-extract", L"tiff", L"map.avif") != L".tif" ||
      hdrbridge::desktop::extension_for_mode(L"photo-frame") != L".jpg" ||
      hdrbridge::desktop::extension_for_mode(L"photo-frame", L"png") != L".png" ||
      hdrbridge::desktop::extension_for_mode(L"photo-frame", L"avif") != L".avif") {
    std::cerr << "mode extension mismatch\n";
    return 1;
  }

  request.mode = L"gainmap-extract";
  request.gainmap_export_format = L"original";
  request.gainmap_default_export_extension = L".jpg";
  if (hdrbridge::desktop::resolve_output_path(request).extension() != L".jpg") {
    std::cerr << "original gain-map extension from inspection was ignored\n";
    return 1;
  }
  request.gainmap_export_format = L"png";
  if (hdrbridge::desktop::resolve_output_path(request).extension() != L".png") {
    std::cerr << "explicit gain-map format was not respected\n";
    return 1;
  }

  // Path resolution uses the requested directory policy for each source.
  request.base_name.clear();
  request.suffix.clear();
  request.mode = L"png-pq16";
  request.selected_folder = LR"(D:\CustomOutput)";
  request.use_source_folder = false;
  request.source = LR"(C:\BatchA\first.heic)";
  if (hdrbridge::desktop::resolve_output_path(request) !=
      std::filesystem::path(LR"(D:\CustomOutput\first.png)")) {
    std::cerr << "Batch A custom output policy mismatch\n";
    return 1;
  }
  request.source = LR"(E:\BatchB\second.hif)";
  if (hdrbridge::desktop::resolve_output_path(request) !=
      std::filesystem::path(LR"(D:\CustomOutput\second.png)")) {
    std::cerr << "custom output policy did not survive a new batch\n";
    return 1;
  }
  request.use_source_folder = true;
  if (hdrbridge::desktop::resolve_output_path(request) !=
      std::filesystem::path(LR"(E:\BatchB\second.png)")) {
    std::cerr << "source-folder policy mismatch\n";
    return 1;
  }

  const auto unique = std::to_wstring(
      std::chrono::steady_clock::now().time_since_epoch().count());
  const auto temp_root = std::filesystem::temp_directory_path() /
      (L"hdrbridge-naming-" + unique);
  std::filesystem::create_directories(temp_root);
  request.source = temp_root / L"same.png";
  request.selected_folder = temp_root;
  request.use_source_folder = false;
  request.base_name = L"same";
  request.suffix.clear();
  request.mode = L"png-pq16";
  request.collision = CollisionPolicy::auto_number;
  { std::ofstream(request.source, std::ios::binary).put('s'); }
  const auto numbered_two = hdrbridge::desktop::resolve_output_path(request);
  if (numbered_two != temp_root / L"same (2).png") {
    std::cerr << "auto-number did not avoid the existing source/output name\n";
    std::filesystem::remove_all(temp_root);
    return 1;
  }
  { std::ofstream(numbered_two, std::ios::binary).put('2'); }
  if (hdrbridge::desktop::resolve_output_path(request) !=
      temp_root / L"same (3).png") {
    std::cerr << "auto-number did not account for a prior queue output\n";
    std::filesystem::remove_all(temp_root);
    return 1;
  }
  request.collision = CollisionPolicy::overwrite;
  try {
    (void)hdrbridge::desktop::resolve_output_path(request);
    std::cerr << "source overwrite was accepted\n";
    std::filesystem::remove_all(temp_root);
    return 1;
  } catch (const std::exception&) {
  }
  std::filesystem::remove_all(temp_root);

  try {
    request.base_name = L"invalid:name";
    (void)hdrbridge::desktop::resolve_output_path(request);
    std::cerr << "invalid Windows name accepted\n";
    return 1;
  } catch (const std::exception&) {
    return 0;
  }
}
