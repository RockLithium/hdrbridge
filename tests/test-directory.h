#pragma once

#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <string>

struct UniqueTempDir {
  const std::filesystem::path path;

  explicit UniqueTempDir(const char* prefix) : path(create(prefix)) {}
  UniqueTempDir(const UniqueTempDir&) = delete;
  UniqueTempDir& operator=(const UniqueTempDir&) = delete;

  ~UniqueTempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }

 private:
  static std::filesystem::path create(const char* prefix) {
    const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = std::filesystem::temp_directory_path();
    for (int i = 0; i < 100; ++i) {
      auto dir = root / (std::string(prefix) + "-" + std::to_string(tick) + "-" + std::to_string(i));
      if (std::filesystem::create_directory(dir)) return dir;
    }
    throw std::runtime_error("Cannot create a unique test directory");
  }
};
