// Layer compositing: masks, opacity/fill, clipping groups, groups, blend modes. Pure C++: no
// PhotoshopAPI, no Node. psd_document.cc builds the Node tree; pixels are fetched lazily, one layer
// at a time, so memory stays near one canvas plus one layer.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "blend.h"
#include "core_types.h"

namespace psdnative {

// A layer's pixels on the document grid: interleaved straight RGBA, 0..1. x/y may be negative and
// the rectangle may extend past the canvas.
struct LayerPixels {
  int32_t x = 0;
  int32_t y = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<float> rgba;
};

// A layer (raster) mask on the document grid, 0..1, density already applied. `outside` applies
// beyond the rectangle (Photoshop's mask default colour).
struct MaskPixels {
  int32_t x = 0;
  int32_t y = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<float> value;
  float outside = 1.0f;
};

// Product of two masks over the union of their rectangles (outside values multiply too).
MaskPixels multiply_masks(const MaskPixels& a, const MaskPixels& b);

// Photoshop's mask Feather: a Gaussian blur of the mask with sigma = the feather radius (measured
// against Photoshop's composites for radius 4, 21 and 48), approximated by three box blurs. The
// rectangle grows to hold the blurred edge.
void feather_mask(MaskPixels& mask, double radius);

struct Node {
  enum class Kind { pixels, group };
  Kind kind = Kind::pixels;
  std::string path;
  bool visible = true;
  BlendMode blend = BlendMode::normal;
  float opacity = 1.0f;  // layer opacity; on a clipping base it applies to the whole clip group
  float fill = 1.0f;     // fill opacity; applies to the layer's own pixels only
  bool clipped = false;  // clipped to the nearest unclipped layer below it
  bool blend_clipped_as_group = true;           // 'clbl' on a clipping base (Photoshop's default)
  // 'tsly' Transparency Shapes Layer. Off: the clip shape of a base is its mask only (everywhere
  // when it has none), not its pixels' alpha.
  bool transparency_shapes = true;
  std::function<LayerPixels()> pixels;          // Kind::pixels
  std::function<std::optional<MaskPixels>()> mask;  // may be empty
  std::vector<Node> children;                   // Kind::group, bottom first
};

// Interleaved straight RGBA floats, document-sized.
struct Canvas {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<float> rgba;
};

// Composite a stack (bottom layer first) onto a transparent canvas. Adds a warning (and renders as
// normal) for blend modes composite doesn't implement.
Canvas composite(uint32_t width, uint32_t height, const std::vector<Node>& stack, std::vector<Warning>& warnings);

// The warnings composite() would add, without drawing anything: blend_mode_unsupported for every
// visible layer or group (inside visible groups) whose blend mode composite doesn't implement.
// inspect() uses it.
void collect_blend_warnings(const std::vector<Node>& stack, std::vector<Warning>& warnings);

// 8-bit straight RGBA. linear_to_srgb applies the sRGB transfer function (32-bit documents are
// linear).
std::vector<uint8_t> to_rgba8(const Canvas& canvas, bool linear_to_srgb);

}  // namespace psdnative
