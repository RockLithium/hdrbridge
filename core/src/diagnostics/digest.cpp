#include "diagnostics/digest.h"
#include <array>
#include <iomanip>
#include <sstream>
#include <stdexcept>

#ifdef _WIN32
#include <algorithm>
#include <fstream>
#include <Windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#endif

namespace hdrbridge::detail {

#ifdef _WIN32
namespace {
constexpr size_t kChunkSize = 1024 * 1024;

struct Sha256 {
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  ~Sha256() {
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
  }
};

template<class Feed>
std::string compute_sha256(Feed feed) {
  Sha256 state;
  std::array<uint8_t, 32> digest{};
  if (BCryptOpenAlgorithmProvider(&state.alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0 ||
      BCryptCreateHash(state.alg, &state.hash, nullptr, 0, nullptr, 0, 0) < 0) {
    throw std::runtime_error("cannot initialize SHA-256");
  }
  feed([&](const uint8_t* data, size_t count) {
    if (BCryptHashData(state.hash, const_cast<PUCHAR>(data), static_cast<ULONG>(count), 0) < 0)
      throw std::runtime_error("cannot update SHA-256");
  });
  if (BCryptFinishHash(state.hash, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0) {
    throw std::runtime_error("cannot compute SHA-256");
  }
  std::ostringstream out;
  for (uint8_t b : digest) out << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(b);
  return out.str();
}
}  // namespace
#endif

std::string sha256(const std::vector<uint8_t>& data) {
#ifdef _WIN32
  return compute_sha256([&](auto update) {
    for (size_t offset = 0; offset < data.size();) {
      const auto count = (std::min)(kChunkSize, data.size() - offset);
      update(data.data() + offset, count);
      offset += count;
    }
  });
#else
  (void)data;
  return {};
#endif
}

std::string sha256_file(const std::filesystem::path& path, uint64_t size) {
#ifdef _WIN32
  std::ifstream file(path, std::ios::binary);
  if (!file) throw std::runtime_error("cannot open output for SHA-256");
  return compute_sha256([&](auto update) {
    std::vector<uint8_t> buffer((std::min<uint64_t>)(size, kChunkSize));
    while (size) {
      const auto count = (std::min<uint64_t>)(size, buffer.size());
      if (!file.read(reinterpret_cast<char*>(buffer.data()), count))
        throw std::runtime_error("cannot read output for SHA-256");
      update(buffer.data(), count);
      size -= count;
    }
  });
#else
  (void)path;
  (void)size;
  return {};
#endif
}

}  // namespace hdrbridge::detail
