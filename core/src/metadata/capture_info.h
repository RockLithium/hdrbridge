#pragma once

#include <filesystem>
#include <nlohmann/json.hpp>

namespace hdrbridge {
// Optional camera fields for Details. No image pixels or GPS coordinates.
nlohmann::json capture_info(const std::filesystem::path& path);
}
