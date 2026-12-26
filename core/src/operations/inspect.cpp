#include "canonical/input.h"
#include "canonical/cache.h"
#include "metadata/source_metadata.h"

namespace hdrbridge {

using namespace detail;

SourceInfo inspect(const std::filesystem::path& path, DecodeOptions options) {
  TimingDiagnostics timings;
  auto info = options.color == InputColor{}
      ? inspect_any(path, options.working)
      : decode_input(path, {}, nullptr, timings, options)->info;
  finalize_source_metadata(info);
  return info;
}

}  // namespace hdrbridge
