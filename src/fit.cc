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

// Weights for one axis of an affine resample: source [0, in) lands on [offset, offset + scale*in)
// of an output axis `out` samples long. Pixel centres aligned; taps past the source edge clamp to
// it. `cover` is how much of each output pixel the source covers (0..1): it antialiases the art's
// edges, and output pixels it doesn't reach get no taps at all.
struct Axis {
  std::vector<Contrib> c;
  std::vector<float> cover;
};

Axis make_axis(uint32_t in, uint32_t out, double scale, double offset, ResizeFilter filter) {
  Axis ax;
  ax.c.resize(out);
  ax.cover.assign(out, 0.0f);
  const double fscale = std::max(1.0, 1.0 / scale);  // widen the kernel when downscaling
  const bool cubic = filter == ResizeFilter::bicubic;
  const double support = (cubic ? 2.0 : 3.0) * fscale;
  const double lo_edge = offset, hi_edge = offset + scale * in;
  for (uint32_t o = 0; o < out; ++o) {
    const double cov = std::min(double(o) + 1.0, hi_edge) - std::max(double(o), lo_edge);
    if (cov <= 1e-9) continue;
    ax.cover[o] = static_cast<float>(std::min(cov, 1.0));
    const double center = (o + 0.5 - offset) / scale - 0.5;
    const long left = static_cast<long>(std::floor(center - support)) + 1;
    const long right = static_cast<long>(std::floor(center + support));
    const long lo = std::clamp<long>(left, 0, long(in) - 1);
    const long hi = std::clamp<long>(right, 0, long(in) - 1);
    ax.c[o].first = static_cast<uint32_t>(lo);
    ax.c[o].w.assign(size_t(hi - lo + 1), 0.0f);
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
    for (size_t k = 0; k < acc.size(); ++k) ax.c[o].w[k] = static_cast<float>(acc[k] / sum);
  }
  return ax;
}

// The resampler behind resize() and fit_artwork(): `src` scaled by (sx, sy) and moved to (ox, oy)
// on a width x height image; outside the art is transparent, the art's edges antialiased.
ImageF resample(const ImageF& src, uint32_t width, uint32_t height, double sx, double sy, double ox,
                double oy, ResizeFilter filter) {
  if (src.width == 0 || src.height == 0 || width == 0 || height == 0) return ImageF(width, height);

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
  const Axis ah = make_axis(src.width, width, sx, ox, filter);
  std::vector<float> tmp(size_t(width) * src.height * 4);
  parallel_rows(src.height, width * 16, [&](size_t y0, size_t y1) {
    for (size_t y = y0; y < y1; ++y) {
      const float* row = pm.data() + y * src.width * 4;
      float* out = tmp.data() + y * width * 4;
      for (uint32_t x = 0; x < width; ++x) {
        const Contrib& c = ah.c[x];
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

  // Vertical pass, then un-premultiply. Lanczos rings, so clamp. Coverage scales alpha only.
  const Axis av = make_axis(src.height, height, sy, oy, filter);
  ImageF dst(width, height);
  parallel_rows(height, width * 16, [&](size_t y0, size_t y1) {
    for (size_t y = y0; y < y1; ++y) {
      const Contrib& c = av.c[y];
      if (c.w.empty()) continue;
      float* out = dst.px.data() + y * width * 4;
      for (uint32_t x = 0; x < width; ++x) {
        if (ah.c[x].w.empty()) continue;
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
        }
        o[3] = std::clamp(a, 0.0f, 1.0f) * ah.cover[x] * av.cover[y];
      }
    }
  });
  return dst;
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
  // Not rounded to whole pixels: rounding the size and offset put cover-cropped artwork up to
  // 0.6 px off centre, which showed against Photoshop's renders of real mockups.
  p.width = art_w * s;
  p.height = art_h * s;
  // The axis that fits exactly is pinned to the slot (no float dust leaving a hairline gap).
  if ((mode == FitMode::cover) == (sx >= sy)) {
    p.width = slot_w;
  } else {
    p.height = slot_h;
  }
  p.x = (slot_w - p.width) / 2.0;
  p.y = (slot_h - p.height) / 2.0;
  return p;
}

ImageF resize(const ImageF& src, uint32_t width, uint32_t height, ResizeFilter filter) {
  if (src.width == width && src.height == height) return src;
  if (src.width == 0 || src.height == 0) return ImageF(width, height);
  return resample(src, width, height, double(width) / src.width, double(height) / src.height, 0.0, 0.0,
                  filter);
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
  if (p.width <= 0 || p.height <= 0) return out;
  const ImageF placed = resample(art, slot_w, slot_h, p.width / art.width, p.height / art.height, p.x, p.y,
                                 ResizeFilter::lanczos3);
  for (size_t i = 0; i < out.px.size(); i += 4) {
    const float* s = placed.px.data() + i;
    float* d = out.px.data() + i;
    const float sa = s[3], da = d[3];
    if (sa <= 0.0f) continue;
    const float oa = sa + da * (1.0f - sa);  // source-over
    for (int c = 0; c < 3; ++c) d[c] = (s[c] * sa + d[c] * da * (1.0f - sa)) / oa;
    d[3] = oa;
  }
  return out;
}

}  // namespace psdnative
