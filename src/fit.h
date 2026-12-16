// Fit artwork into a smart object slot: cover / contain / stretch. Pure C++: no PhotoshopAPI,
// no Node.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace psdnative {

enum class FitMode { cover, contain, stretch };

// RGBA image, interleaved, straight (non-premultiplied) alpha, 0..1 floats.
struct ImageF {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<float> px;  // width * height * 4

  ImageF() = default;
  ImageF(uint32_t w, uint32_t h) : width(w), height(h), px(size_t(w) * h * 4, 0.0f) {}
  float* at(uint32_t x, uint32_t y) { return px.data() + (size_t(y) * width + x) * 4; }
  const float* at(uint32_t x, uint32_t y) const { return px.data() + (size_t(y) * width + x) * 4; }
};

// Where the scaled artwork lands in the slot, in slot pixels. Fractional: the artwork keeps its
// exact scale and position, its edges antialiased. x/y may be negative (cover crops).
struct Placement {
  double x = 0;
  double y = 0;
  double width = 0;
  double height = 0;
};

// Where the artwork goes. cover: fills the slot, centred, overflow cropped. contain: fits inside,
// centred. stretch: exactly the slot. The axis that fits is exactly the slot's size.
Placement fit_placement(FitMode mode, uint32_t art_w, uint32_t art_h, uint32_t slot_w, uint32_t slot_h);

// lanczos3 fits artwork; bicubic (a sharper Keys cubic) shrinks smart object content the way
// Photoshop's transform does.
enum class ResizeFilter { lanczos3, bicubic };

// Resample in premultiplied space (no dark fringes at transparent edges), the kernel widened when
// downscaling so it doesn't alias. Edges clamp; ringing is clamped to 0..1.
ImageF resize(const ImageF& src, uint32_t width, uint32_t height, ResizeFilter filter = ResizeFilter::lanczos3);

// Slot-sized image: `background` (straight RGBA 0..1), then the artwork resampled and placed per
// fit_placement, composited source-over on top.
ImageF fit_artwork(const ImageF& art, FitMode mode, uint32_t slot_w, uint32_t slot_h,
                   const std::array<float, 4>& background);

}  // namespace psdnative
