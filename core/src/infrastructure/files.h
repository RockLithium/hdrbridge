#pragma once

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace hdrbridge::detail {

inline void require_distinct_output(const std::filesystem::path& input,
                                    const std::filesystem::path& output) {
  if (std::filesystem::exists(output) && std::filesystem::equivalent(input, output))
    throw std::runtime_error("output path must not overwrite the source file");
}

std::vector<uint8_t> read_file(const std::filesystem::path& path);

void write_file(const std::filesystem::path& path, const std::vector<uint8_t>& data);

std::string extension_lower(const std::filesystem::path& path);

}  // namespace hdrbridge::detail
