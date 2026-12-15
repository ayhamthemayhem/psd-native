#include "image_io.h"

#include <OpenImageIO/imageio.h>

#include <cmath>
#include <filesystem>
#include <memory>
#include <system_error>

#include "errors.h"

namespace psdnative {

namespace fs = std::filesystem;

namespace {

// Apply EXIF orientation (1..8) so the artwork is upright, as viewers show it.
ImageF reorient(ImageF img, int orientation) {
  if (orientation <= 1 || orientation > 8) return img;
  const bool swap = orientation >= 5;
  ImageF out(swap ? img.height : img.width, swap ? img.width : img.height);
  const uint32_t W = img.width, H = img.height;
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      uint32_t ox = x, oy = y;
      switch (orientation) {
        case 2: ox = W - 1 - x; oy = y; break;          // mirror horizontal
        case 3: ox = W - 1 - x; oy = H - 1 - y; break;  // rotate 180
        case 4: ox = x; oy = H - 1 - y; break;          // mirror vertical
        case 5: ox = y; oy = x; break;                  // transpose
        case 6: ox = H - 1 - y; oy = x; break;          // rotate 90 CW
        case 7: ox = H - 1 - y; oy = W - 1 - x; break;  // transverse
        case 8: ox = y; oy = W - 1 - x; break;          // rotate 270 CW
      }
      const float* s = img.at(x, y);
      float* d = out.at(ox, oy);
      d[0] = s[0];
      d[1] = s[1];
      d[2] = s[2];
      d[3] = s[3];
    }
  }
  return out;
}

}  // namespace

ImageF read_artwork(const std::string& path, const Limits& limits) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) {
    throw PsdError(ErrorCode::file_not_found, "Artwork file not found: " + path);
  }
  const auto bytes = fs::file_size(path, ec);
  if (!ec && bytes > limits.max_bytes) {
    throw PsdError(ErrorCode::too_large, "Artwork file is larger than the " + std::to_string(limits.max_bytes) +
                                             "-byte limit: " + path);
  }

  // Ask for straight alpha: OIIO otherwise premultiplies PNG/WebP alpha on read.
  OIIO::ImageSpec config;
  config.attribute("oiio:UnassociatedAlpha", 1);
  auto in = OIIO::ImageInput::open(path, &config);
  if (!in) {
    throw PsdError(ErrorCode::artwork_invalid, "Artwork can't be read as an image: " + path + " (" + OIIO::geterror() + ")");
  }
  const std::string format = in->format_name();
  if (format != "png" && format != "jpeg" && format != "webp") {
    throw PsdError(ErrorCode::artwork_invalid, "Artwork must be PNG, JPEG or WebP, got " + format + ": " + path);
  }
  const OIIO::ImageSpec& spec = in->spec();
  if (spec.width <= 0 || spec.height <= 0 || spec.nchannels <= 0) {
    throw PsdError(ErrorCode::artwork_invalid, "Artwork has no pixels: " + path);
  }
  if (uint64_t(spec.width) > limits.max_edge || uint64_t(spec.height) > limits.max_edge) {
    throw PsdError(ErrorCode::too_large, "Artwork is " + std::to_string(spec.width) + "x" + std::to_string(spec.height) +
                                             " px, over the " + std::to_string(limits.max_edge) + " px limit: " + path);
  }
  const int nch = spec.nchannels;
  const uint32_t w = uint32_t(spec.width), h = uint32_t(spec.height);
  std::vector<float> raw(size_t(w) * h * size_t(nch));
  if (!in->read_image(0, 0, 0, nch, OIIO::TypeDesc::FLOAT, raw.data())) {
    throw PsdError(ErrorCode::artwork_invalid, "Artwork is corrupt or truncated: " + path + " (" + in->geterror() + ")");
  }
  const int orientation = spec.get_int_attribute("Orientation", 1);
  in->close();

  ImageF img(w, h);
  const int alpha = spec.alpha_channel;
  for (size_t i = 0, n = size_t(w) * h; i < n; ++i) {
    const float* s = raw.data() + i * size_t(nch);
    float* d = img.px.data() + i * 4;
    if (nch == 1 || (nch == 2 && alpha == 1)) {
      d[0] = d[1] = d[2] = s[0];
    } else {
      d[0] = s[0];
      d[1] = s[std::min(1, nch - 1)];
      d[2] = s[std::min(2, nch - 1)];
    }
    d[3] = alpha >= 0 ? s[alpha] : 1.0f;
    for (int c = 0; c < 4; ++c) d[c] = std::clamp(d[c], 0.0f, 1.0f);
  }
  return reorient(std::move(img), orientation);
}

void write_png_rgba8(const std::string& path, const uint8_t* rgba, uint32_t width, uint32_t height) {
  auto out = OIIO::ImageOutput::create(path);
  if (!out) throw PsdError(ErrorCode::internal, "Can't create " + path);
  OIIO::ImageSpec spec(int(width), int(height), 4, OIIO::TypeDesc::UINT8);
  spec.alpha_channel = 3;
  spec.attribute("oiio:UnassociatedAlpha", 1);  // data is straight; write it as is
  if (!out->open(path, spec) || !out->write_image(OIIO::TypeDesc::UINT8, rgba) || !out->close()) {
    throw PsdError(ErrorCode::internal, "Can't write " + path + ": " + out->geterror());
  }
}

ImageF read_png_straight(const std::string& path) {
  OIIO::ImageSpec config;
  config.attribute("oiio:UnassociatedAlpha", 1);
  auto in = OIIO::ImageInput::open(path, &config);
  if (!in) throw PsdError(ErrorCode::artwork_invalid, "Can't read " + path);
  const auto& spec = in->spec();
  const uint32_t w = uint32_t(spec.width), h = uint32_t(spec.height);
  const int nch = spec.nchannels;
  std::vector<float> raw(size_t(w) * h * size_t(nch));
  in->read_image(0, 0, 0, nch, OIIO::TypeDesc::FLOAT, raw.data());
  ImageF img(w, h);
  for (size_t i = 0, n = size_t(w) * h; i < n; ++i) {
    for (int c = 0; c < 4; ++c) {
      img.px[i * 4 + c] = c < nch ? raw[i * size_t(nch) + size_t(c)] : (c == 3 ? 1.0f : raw[i * size_t(nch)]);
    }
  }
  return img;
}

}  // namespace psdnative
