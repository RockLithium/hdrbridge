#include "codecs/uhdr_helpers.h"
#include <stdexcept>

namespace hdrbridge::detail {

void require_uhdr(const uhdr_error_info_t& error, const char* operation) {
  if (error.error_code != UHDR_CODEC_OK) {
    throw std::runtime_error(std::string(operation) + ": " +
                             (error.has_detail ? error.detail : "libultrahdr error"));
  }
}

}  // namespace hdrbridge::detail
