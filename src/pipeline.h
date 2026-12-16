// The two operations the addon exposes, as plain C++ (no Node). Both throw PsdError; anything
// else that escapes is a bug and is mapped to `internal` (or `too_large` for std::bad_alloc) by
// the caller.
#pragma once

#include <string>

#include "core_types.h"

namespace psdnative {

InspectResult inspect(const std::string& template_path, const Limits& limits);

RenderResult render(const RenderRequest& request);

// The pinned PhotoshopAPI release, e.g. "0.9.1" (from its CMakeLists.txt at configure time).
const char* photoshopapi_version();

}  // namespace psdnative
