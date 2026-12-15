#include "fit.h"

#include <algorithm>
#include <cmath>

#include "parallel.h"

namespace psdnative {

namespace {

constexpr double kPi = 3.14159265358979323846;

double sinc(double x) {
  if (std::fabs(x) < 1e-8) return 1.0;
  x *= kPi;
  return std::sin(x) / x;
}

double lanczos3(double x) {
  x = std::fabs(x);
  return x < 3.0 ? sinc(x) * sinc(x / 3.0) : 0.0;
}

// Keys cubic convolution with parameter a (-0.5 is Catmull-Rom; more negative is sharper).
double keys_cubic(double x, double a) {
  x = std::fabs(x);
  if (x < 1.0) return ((a + 2.0) * x - (a + 3.0)) * x * x + 1.0;
  if (x < 2.0) return (((x - 5.0) * x + 8.0) * x - 4.0) * a;
  return 0.0;
}

// For ResizeFilter::bicubic. Photoshop shrinks smart object content with "Bicubic Sharper"; against
// its stored layer pixels (54 downscaled smart objects in psd-tools' rgb-blend-modes.psd) a = -1
// came out closest in alpha, ahead of -0.5, -0.75 and Lanczos-3. See docs/photoshopapi-notes.md.
constexpr double kSharperBicubicA = -1.0;

struct Contrib {
  uint32_t first = 0;      // first source index
  std::vector<float> w;    // weights for first, first+1, ...
};

// Weights mapping `in` samples to `out` samples, pixel centres aligned, edges clamped.
std::vector<Contrib> make_contribs(uint32_t in, uint32_t out, ResizeFilter filter) {
  std::vector<Contrib> c(out);
  const double scale = double(out) / double(in);
  const double fscale = std::max(1.0, 1.0 / scale);  // widen the kernel when downscaling
  const bool cubic = filter == ResizeFilter::bicubic;
  const double support = (cubic ? 2.0 : 3.0) * fscale;
  for (uint32_t o = 0; o < out; ++o) {
    const double center = (o + 0.5) / scale - 0.5;
    const long left = static_cast<long>(std::floor(center - support)) + 1;
    const long right = static_cast<long>(std::floor(center + support));
    const long lo = std::clamp<long>(left, 0, long(in) - 1);
    const long hi = std::clamp<long>(right, 0, long(in) - 1);
    c[o].first = static_cast<uint32_t>(lo);
    c[o].w.assign(size_t(hi - lo + 1), 0.0f);
    double sum = 0.0;
    std::vector<double> acc(size_t(hi - lo + 1), 0.0);
    for (long i = left; i <= right; ++i) {
      const double t = (double(i) - center) / fscale;
      const double wt = cubic ? keys_cubic(t, kSharperBicubicA) : lanczos3(t);
      const long idx = std::clamp<long>(i, 0, long(in) - 1);
      acc[size_t(idx - lo)] += wt;
      sum += wt;
    }
    if (sum == 0.0) sum = 1.0;
    for (size_t k = 0; k < acc.size(); ++k) c[o].w[k] = static_cast<float>(acc[k] / sum);
  }
  return c;
}

}  // namespace

Placement fit_placement(FitMode mode, uint32_t art_w, uint32_t art_h, uint32_t slot_w, uint32_t slot_h) {
  Placement p;
  if (art_w == 0 || art_h == 0 || slot_w == 0 || slot_h == 0) return p;
  if (mode == FitMode::stretch) {
    p.width = slot_w;
    p.height = slot_h;
    return p;
  }
  const double sx = double(slot_w) / art_w;
  const double sy = double(slot_h) / art_h;
  const double s = mode == FitMode::cover ? std::max(sx, sy) : std::min(sx, sy);
  auto scaled = [s](uint32_t v) { return static_cast<uint32_t>(std::max(1.0, std::round(v * s))); };
  p.width = scaled(art_w);
  p.height = scaled(art_h);
  if (mode == FitMode::cover) {
    p.width = std::max(p.width, slot_w);
    p.height = std::max(p.height, slot_h);
  } else {
    p.width = std::min(p.width, slot_w);
    p.height = std::min(p.height, slot_h);
  }
  p.x = (int32_t(slot_w) - int32_t(p.width)) / 2;
  p.y = (int32_t(slot_h) - int32_t(p.height)) / 2;
  return p;
}

ImageF resize(const ImageF& src, uint32_t width, uint32_t height, ResizeFilter filter) {
  if (src.width == 0 || src.height == 0 || width == 0 || height == 0) return ImageF(width, height);
  if (src.width == width && src.height == height) return src;

  // Premultiply so transparent pixels don't bleed their (meaningless) colour into edges.
  std::vector<float> pm(src.px.size());
  for (size_t i = 0; i < src.px.size(); i += 4) {
    const float a = src.px[i + 3];
    pm[i] = src.px[i] * a;
    pm[i + 1] = src.px[i + 1] * a;
    pm[i + 2] = src.px[i + 2] * a;
    pm[i + 3] = a;
  }

  // Horizontal pass: src.height rows of `width` pixels.
  const auto ch = make_contribs(src.width, width, filter);
  std::vector<float> tmp(size_t(width) * src.height * 4);
  parallel_rows(src.height, width * 16, [&](size_t y0, size_t y1) {
    for (size_t y = y0; y < y1; ++y) {
      const float* row = pm.data() + y * src.width * 4;
      float* out = tmp.data() + y * width * 4;
      for (uint32_t x = 0; x < width; ++x) {
        const Contrib& c = ch[x];
        float r = 0, g = 0, b = 0, a = 0;
        const float* s = row + size_t(c.first) * 4;
        for (size_t k = 0; k < c.w.size(); ++k, s += 4) {
          const float w = c.w[k];
          r += s[0] * w;
          g += s[1] * w;
          b += s[2] * w;
          a += s[3] * w;
        }
        out[x * 4] = r;
        out[x * 4 + 1] = g;
        out[x * 4 + 2] = b;
        out[x * 4 + 3] = a;
      }
    }
  });

  // Vertical pass, then un-premultiply. Lanczos rings, so clamp.
  const auto cv = make_contribs(src.height, height, filter);
  ImageF dst(width, height);
  parallel_rows(height, width * 16, [&](size_t y0, size_t y1) {
    for (size_t y = y0; y < y1; ++y) {
      const Contrib& c = cv[y];
      float* out = dst.px.data() + y * width * 4;
      for (uint32_t x = 0; x < width; ++x) {
        float r = 0, g = 0, b = 0, a = 0;
        for (size_t k = 0; k < c.w.size(); ++k) {
          const float* s = tmp.data() + ((c.first + k) * width + x) * 4;
          const float w = c.w[k];
          r += s[0] * w;
          g += s[1] * w;
          b += s[2] * w;
          a += s[3] * w;
        }
        // Divide by the unclamped alpha: colour and alpha ring together, so the ratio stays right
        // even where alpha overshoots past 1.
        float* o = out + size_t(x) * 4;
        if (a > 1e-4f) {
          o[0] = std::clamp(r / a, 0.0f, 1.0f);
          o[1] = std::clamp(g / a, 0.0f, 1.0f);
          o[2] = std::clamp(b / a, 0.0f, 1.0f);
        } else {
          o[0] = o[1] = o[2] = 0.0f;
        }
        o[3] = std::clamp(a, 0.0f, 1.0f);
      }
    }
  });
  return dst;
}

ImageF fit_artwork(const ImageF& art, FitMode mode, uint32_t slot_w, uint32_t slot_h,
                   const std::array<float, 4>& background) {
  ImageF out(slot_w, slot_h);
  for (size_t i = 0; i < out.px.size(); i += 4) {
    out.px[i] = background[0];
    out.px[i + 1] = background[1];
    out.px[i + 2] = background[2];
    out.px[i + 3] = background[3];
  }
  const Placement p = fit_placement(mode, art.width, art.height, slot_w, slot_h);
  if (p.width == 0 || p.height == 0) return out;
  const ImageF scaled = resize(art, p.width, p.height);

  const int32_t x0 = std::max(0, p.x), y0 = std::max(0, p.y);
  const int32_t x1 = std::min<int32_t>(int32_t(slot_w), p.x + int32_t(p.width));
  const int32_t y1 = std::min<int32_t>(int32_t(slot_h), p.y + int32_t(p.height));
  for (int32_t y = y0; y < y1; ++y) {
    for (int32_t x = x0; x < x1; ++x) {
      const float* s = scaled.at(uint32_t(x - p.x), uint32_t(y - p.y));
      float* d = out.at(uint32_t(x), uint32_t(y));
      const float sa = s[3], da = d[3];
      const float oa = sa + da * (1.0f - sa);  // source-over
      if (oa <= 0.0f) {
        d[0] = d[1] = d[2] = d[3] = 0.0f;
        continue;
      }
      for (int c = 0; c < 3; ++c) d[c] = (s[c] * sa + d[c] * da * (1.0f - sa)) / oa;
      d[3] = oa;
    }
  }
  return out;
}

}  // namespace psdnative
