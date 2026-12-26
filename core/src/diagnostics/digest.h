#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hdrbridge::detail {

std::string sha256(const std::vector<uint8_t>& data);
std::string sha256_file(const std::filesystem::path& path, uint64_t size);

}  // namespace hdrbridge::detail
