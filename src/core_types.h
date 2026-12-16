// Plain data types shared by the rendering core and the Node-API glue. No PhotoshopAPI, no Node.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "fit.h"

namespace psdnative {

struct Limits {
  uint64_t max_bytes = 500ull * 1024 * 1024;  // template (and artwork) file size
  uint32_t max_edge = 10000;                  // template (and artwork) width/height in px
};

struct Slot {
  std::string name;        // "default" for "@design", else the part after "@design:"
  std::string layer_path;  // e.g. "Mockup/Shirt/@design:front"
  uint32_t width = 0;      // smart object's original content size
  uint32_t height = 0;
};

struct Warning {
  std::string code;  // TemplateWarning['code']
  std::string layer_path;
  std::string message;
};

struct InspectResult {
  uint32_t width = 0;
  uint32_t height = 0;
  int bit_depth = 8;
  std::vector<Slot> slots;
  std::vector<Warning> warnings;
};

struct SlotInput {
  std::string artwork_path;
  FitMode fit = FitMode::cover;
  std::array<uint8_t, 4> background{0, 0, 0, 0};  // RGBA 0..255
};

struct RenderRequest {
  std::string template_path;
  std::vector<std::pair<std::string, SlotInput>> slots;  // key = Slot::name
  std::vector<std::string> hide_layers;
  Limits limits;
  // Internal (CLI and golden tests): composite templates without a design slot. The addon
  // always leaves this on, which gives no_design_slot as the spec says.
  bool require_slot = true;
  // Internal (golden tests): re-render every smart object from its own embedded content through
  // the warp renderer instead of using Photoshop's stored pixels. Checks replace() geometry.
  bool self_replace = false;
  // Internal (CLI and golden tests): a smart object with exactly this name is also slot "default",
  // for templates whose design layer isn't named "@design".
  std::string slot_layer;
};

struct RenderResult {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint8_t> rgba;  // 8-bit sRGB, straight alpha
  std::vector<Warning> warnings;
  double load_ms = 0;
  double replace_ms = 0;
  double composite_ms = 0;
};

}  // namespace psdnative
