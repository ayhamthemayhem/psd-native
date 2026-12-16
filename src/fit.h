// Fit artwork into a smart object slot: cover / contain / stretch. Pure C++: no PhotoshopAPI,
// no Node.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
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

// Artwork read a few rows at a time, top to bottom, so fitting never holds a whole large image in
// memory. Rows are straight RGBA 0..1 floats, width() * 4 per row.
class RowSource {
 public:
  virtual ~RowSource() = default;
  virtual uint32_t width() const = 0;
  virtual uint32_t height() const = 0;
  // Rows [y, y + count) into `out`. Callers go top to bottom; asking for an earlier row again
  // starts over (a file is decoded again). Throws PsdError(artwork_invalid) on a decode error.
  virtual void read_rows(uint32_t y, uint32_t count, float* out) = 0;
};

// An image in memory as a RowSource: borrowed, or owned when moved in.
class ImageRows final : public RowSource {
 public:
  explicit ImageRows(const ImageF& img) : img_(&img) {}
  explicit ImageRows(ImageF&& img) : owned_(std::move(img)), img_(&owned_) {}
  ImageRows(const ImageRows&) = delete;
  ImageRows& operator=(const ImageRows&) = delete;
  uint32_t width() const override { return img_->width; }
  uint32_t height() const override { return img_->height; }
  void read_rows(uint32_t y, uint32_t count, float* out) override;

 private:
  ImageF owned_;
  const ImageF* img_;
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
ImageF fit_artwork(RowSource& art, FitMode mode, uint32_t slot_w, uint32_t slot_h,
                   const std::array<float, 4>& background);

}  // namespace psdnative
