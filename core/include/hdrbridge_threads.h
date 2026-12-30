#pragma once

#include <algorithm>
#include <thread>

namespace hdrbridge {

#ifdef __ANDROID__
// A picker request may run alongside another decoder or the editor.
inline thread_local unsigned worker_limit = 0;
#endif

// Scalar WASM cannot create pthreads. Jobs with few pixels may use fewer
// workers than the native/threaded-WASM default budget.
inline unsigned default_worker_count() {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
  return 1u;
#else
  const unsigned detected = std::thread::hardware_concurrency();
#ifdef __ANDROID__
  if (worker_limit) return std::min(worker_limit, detected ? detected : 4u);
#endif
  return detected ? detected : 4u;
#endif
}

// libheif/JXL count background workers; zero runs on the calling thread.
inline unsigned codec_background_workers() {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
  return 0u;
#else
  return default_worker_count();
#endif
}

}  // namespace hdrbridge
