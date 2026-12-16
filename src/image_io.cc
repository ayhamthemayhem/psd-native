#include "image_io.h"

#include <OpenImageIO/imageio.h>

#include <cmath>
#include <algorithm>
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

// The checks every artwork gets before any pixel is decoded: the file, its size, format and
// dimensions. Returns the open file.
std::unique_ptr<OIIO::ImageInput> open_checked(const std::string& path, const Limits& limits) {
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
    const std::string why = OIIO::geterror();
    // OIIO refuses headers whose pixels wouldn't fit its own cap (min(32 GB, physical memory)),
    // before our edge check can see them: still an image too large to decode.
    if (why.find("exceeds the") != std::string::npos && why.find("limit") != std::string::npos) {
      throw PsdError(ErrorCode::too_large, "Artwork is too large to decode: " + path + " (" + why + ")");
    }
    throw PsdError(ErrorCode::artwork_invalid, "Artwork can't be read as an image: " + path + " (" + why + ")");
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
  return in;
}

// `n` pixels of `nch` channels (grey, grey+alpha, RGB or RGBA) to straight RGBA, clamped to 0..1.
void to_rgba(const float* raw, size_t n, int nch, int alpha, float* out) {
  for (size_t i = 0; i < n; ++i) {
    const float* s = raw + i * size_t(nch);
    float* d = out + i * 4;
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
}

// The whole image, decoded, EXIF orientation applied.
ImageF decode_all(OIIO::ImageInput& in, const std::string& path) {
  const OIIO::ImageSpec spec = in.spec();
  const int nch = spec.nchannels;
  const uint32_t w = uint32_t(spec.width), h = uint32_t(spec.height);
  std::vector<float> raw(size_t(w) * h * size_t(nch));
  if (!in.read_image(0, 0, 0, nch, OIIO::TypeDesc::FLOAT, raw.data())) {
    throw PsdError(ErrorCode::artwork_invalid, "Artwork is corrupt or truncated: " + path + " (" + in.geterror() + ")");
  }
  in.close();
  ImageF img(w, h);
  to_rgba(raw.data(), size_t(w) * h, nch, spec.alpha_channel, img.px.data());
  return reorient(std::move(img), spec.get_int_attribute("Orientation", 1));
}

// An upright artwork file decoded a few rows at a time. OIIO decodes JPEG row by row; its PNG and
// WebP readers keep the 8/16-bit image in their own buffer, still far smaller than float RGBA.
class ArtworkFile final : public RowSource {
 public:
  ArtworkFile(std::unique_ptr<OIIO::ImageInput> in, std::string path)
      : in_(std::move(in)), path_(std::move(path)), spec_(in_->spec()) {}

  uint32_t width() const override { return uint32_t(spec_.width); }
  uint32_t height() const override { return uint32_t(spec_.height); }

  void read_rows(uint32_t y, uint32_t count, float* out) override {
    const int nch = spec_.nchannels;
    raw_.resize(size_t(count) * width() * size_t(nch));
    if (!in_->read_scanlines(0, 0, int(y), int(y + count), 0, 0, nch, OIIO::TypeDesc::FLOAT, raw_.data())) {
      throw PsdError(ErrorCode::artwork_invalid,
                     "Artwork is corrupt or truncated: " + path_ + " (" + in_->geterror() + ")");
    }
    to_rgba(raw_.data(), size_t(count) * width(), nch, spec_.alpha_channel, out);
  }

 private:
  std::unique_ptr<OIIO::ImageInput> in_;
  std::string path_;
  OIIO::ImageSpec spec_;
  std::vector<float> raw_;
};

}  // namespace

std::unique_ptr<RowSource> open_artwork(const std::string& path, const Limits& limits) {
  auto in = open_checked(path, limits);
  const int orientation = in->spec().get_int_attribute("Orientation", 1);
  if (orientation > 1 && orientation <= 8) {
    // Rotated or mirrored: rows of the upright image aren't rows of the file. Decode it whole.
    return std::make_unique<ImageRows>(decode_all(*in, path));
  }
  return std::make_unique<ArtworkFile>(std::move(in), path);
}

ImageF read_artwork(const std::string& path, const Limits& limits) {
  auto in = open_checked(path, limits);
  return decode_all(*in, path);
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
