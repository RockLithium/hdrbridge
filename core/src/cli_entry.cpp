#include <windows.h>
#include <cstdio>
#include <filesystem>
#include <string>

int wmain(int argc, wchar_t** argv) {
  std::wstring path(32768, L'\0');
  const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  if (!length || length >= path.size()) return 1;
  path.resize(length);
  const auto engine = std::filesystem::path(path).parent_path().parent_path() / L"hdrbridge-console.dll";
  const auto module = LoadLibraryExW(engine.c_str(), nullptr,
      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
  using Entry = int (*)(int, wchar_t**);
  const auto run = module ? reinterpret_cast<Entry>(GetProcAddress(module, "hdrbridge_main")) : nullptr;
  if (!run) {
    std::fprintf(stderr, "Cannot load HDR Bridge CLI (Windows error %lu).\n", GetLastError());
    return 1;
  }
  return run(argc, argv);
}
