// Error type thrown by the rendering core. The Node-API layer turns it into a JS Error with
// `code` and `layerPath` properties; lib/index.ts turns that into a PsdError.
#pragma once

#include <stdexcept>
#include <string>
#include <utility>

namespace psdnative {

enum class ErrorCode {
  file_not_found,
  not_a_psd,
  unsupported_color_mode,
  too_large,
  no_design_slot,
  slot_not_found,
  artwork_invalid,
  smart_object_linked,
  internal,
};

inline const char* to_string(ErrorCode code) noexcept {
  switch (code) {
    case ErrorCode::file_not_found: return "file_not_found";
    case ErrorCode::not_a_psd: return "not_a_psd";
    case ErrorCode::unsupported_color_mode: return "unsupported_color_mode";
    case ErrorCode::too_large: return "too_large";
    case ErrorCode::no_design_slot: return "no_design_slot";
    case ErrorCode::slot_not_found: return "slot_not_found";
    case ErrorCode::artwork_invalid: return "artwork_invalid";
    case ErrorCode::smart_object_linked: return "smart_object_linked";
    case ErrorCode::internal: return "internal";
  }
  return "internal";
}

class PsdError : public std::runtime_error {
 public:
  PsdError(ErrorCode code, const std::string& message, std::string layer_path = {})
      : std::runtime_error(message), code_(code), layer_path_(std::move(layer_path)) {}

  ErrorCode code() const noexcept { return code_; }
  const std::string& layer_path() const noexcept { return layer_path_; }

 private:
  ErrorCode code_;
  std::string layer_path_;
};

}  // namespace psdnative
