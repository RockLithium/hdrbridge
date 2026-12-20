#pragma once

#include "hdrbridge_threads.h"
#include <algorithm>
#include <cstdint>
#include <exception>
#include <limits>
#include <mutex>
#include <thread>
#include <vector>

namespace hdrbridge::detail {

template <typename Function>
void parallel_pixel_blocks(size_t count, Function&& function) {
  constexpr size_t kMinimumPixelsPerWorker = 262144;
  const unsigned hardware = default_worker_count();
  const size_t useful_workers = std::max<size_t>(
      1, (count + kMinimumPixelsPerWorker - 1) / kMinimumPixelsPerWorker);
  const size_t workers = std::min<size_t>(hardware, useful_workers);
  if (workers <= 1 || count < kMinimumPixelsPerWorker * 2) {
    function(0, count);
    return;
  }
  std::vector<std::thread> threads;
  threads.reserve(workers);
  std::mutex error_mutex;
  std::exception_ptr error;
  const auto run = [&](size_t worker) {
      const size_t begin = static_cast<size_t>(
          static_cast<uint64_t>(count) * worker / workers);
      const size_t end = static_cast<size_t>(
          static_cast<uint64_t>(count) * (worker + 1) / workers);
      try {
        function(begin, end);
      } catch (...) {
        std::lock_guard lock(error_mutex);
        if (!error) error = std::current_exception();
      }
  };
  try {
    for (size_t worker = 1; worker < workers; ++worker) {
      threads.emplace_back(run, worker);
    }
  } catch (...) {
    for (auto& thread : threads) thread.join();
    throw;
  }
  run(0);
  for (auto& thread : threads) thread.join();
  if (error) std::rethrow_exception(error);
}

template <typename Function>
size_t parallel_indexed_blocks(size_t count, Function&& function) {
  constexpr size_t kMinimumPixelsPerWorker = 262144;
  const unsigned hardware = default_worker_count();
  const size_t useful_workers = std::max<size_t>(
      1, (count + kMinimumPixelsPerWorker - 1) / kMinimumPixelsPerWorker);
  const size_t workers = std::min<size_t>(hardware, useful_workers);
  if (workers <= 1 || count < kMinimumPixelsPerWorker * 2) {
    function(0, 0, count);
    return 1;
  }
  std::vector<std::thread> threads;
  threads.reserve(workers);
  std::mutex error_mutex;
  std::exception_ptr error;
  const auto run = [&](size_t worker) {
      const size_t begin = static_cast<size_t>(
          static_cast<uint64_t>(count) * worker / workers);
      const size_t end = static_cast<size_t>(
          static_cast<uint64_t>(count) * (worker + 1) / workers);
      try {
        function(worker, begin, end);
      } catch (...) {
        std::lock_guard lock(error_mutex);
        if (!error) error = std::current_exception();
      }
  };
  try {
    for (size_t worker = 1; worker < workers; ++worker) {
      threads.emplace_back(run, worker);
    }
  } catch (...) {
    for (auto& thread : threads) thread.join();
    throw;
  }
  run(0);
  for (auto& thread : threads) thread.join();
  if (error) std::rethrow_exception(error);
  return workers;
}

template <typename Function>
size_t parallel_indexed_row_blocks(size_t rows, size_t width, Function&& function) {
  if (rows == 0) return 1;
  constexpr size_t kMinimumPixelsPerWorker = 262144;
  const unsigned hardware = default_worker_count();
  const size_t safe_width = std::max<size_t>(1, width);
  const uint64_t total_work =
      rows > std::numeric_limits<uint64_t>::max() / safe_width
          ? std::numeric_limits<uint64_t>::max()
          : static_cast<uint64_t>(rows) * safe_width;
  const size_t useful_workers = std::max<size_t>(
      1, static_cast<size_t>((total_work + kMinimumPixelsPerWorker - 1) / kMinimumPixelsPerWorker));
  const size_t workers = std::min({static_cast<size_t>(hardware), useful_workers, rows});
  if (workers <= 1 || total_work < kMinimumPixelsPerWorker * 2) {
    function(0, 0, rows);
    return 1;
  }
  std::vector<std::thread> threads;
  threads.reserve(workers);
  std::mutex error_mutex;
  std::exception_ptr error;
  const auto run = [&](size_t worker) {
      const size_t begin = static_cast<size_t>(
          static_cast<uint64_t>(rows) * worker / workers);
      const size_t end = static_cast<size_t>(
          static_cast<uint64_t>(rows) * (worker + 1) / workers);
      try {
        function(worker, begin, end);
      } catch (...) {
        std::lock_guard lock(error_mutex);
        if (!error) error = std::current_exception();
      }
  };
  try {
    for (size_t worker = 1; worker < workers; ++worker) {
      threads.emplace_back(run, worker);
    }
  } catch (...) {
    for (auto& thread : threads) thread.join();
    throw;
  }
  run(0);
  for (auto& thread : threads) thread.join();
  if (error) std::rethrow_exception(error);
  return workers;
}

template <typename Function>
void parallel_row_blocks(size_t rows, size_t width, Function&& function) {
  parallel_indexed_row_blocks(rows, width, [&](size_t, size_t begin, size_t end) {
    function(begin, end);
  });
}

}  // namespace hdrbridge::detail
