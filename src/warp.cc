#include "warp.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

#include "color.h"
#include "parallel.h"

namespace psdnative {
namespace {

constexpr int kSamples = 4;        // coverage samples per axis, per pixel
constexpr uint32_t kBandRows = 8;  // output rows per unit of parallel work

struct Triangle {
  double x[3], y[3];  // output-relative pixel coordinates
  double u[3], v[3];  // content UV, 0..1
  double min_x, max_x, min_y, max_y;
  double inv_area2;
  float lod;       // mip level to read: log2(content texels per colour-sample step), 0 when <= 1
  double shrink;   // colour samples sit this fraction of the way from the pixel centre (see below)
};

// Premultiplied RGBA, each level a 2x box reduction of the one before (odd edges repeat).
struct Level {
  uint32_t w = 0, h = 0;
  double scale_x = 0, scale_y = 0;  // texels per unit UV: content size / 2^level
  std::vector<float> px;
};

Level reduce(const Level& src) {
  Level dst;
  dst.w = (src.w + 1) / 2;
  dst.h = (src.h + 1) / 2;
  dst.scale_x = src.scale_x / 2;
  dst.scale_y = src.scale_y / 2;
  dst.px.resize(size_t(dst.w) * dst.h * 4);
  for (uint32_t y = 0; y < dst.h; ++y) {
    const uint32_t y0 = 2 * y, y1 = std::min(src.h - 1, 2 * y + 1);
    for (uint32_t x = 0; x < dst.w; ++x) {
      const uint32_t x0 = 2 * x, x1 = std::min(src.w - 1, 2 * x + 1);
      const float* a = src.px.data() + (size_t(y0) * src.w + x0) * 4;
      const float* b = src.px.data() + (size_t(y0) * src.w + x1) * 4;
      const float* c = src.px.data() + (size_t(y1) * src.w + x0) * 4;
      const float* d = src.px.data() + (size_t(y1) * src.w + x1) * 4;
      float* o = dst.px.data() + (size_t(y) * dst.w + x) * 4;
      for (int k = 0; k < 4; ++k) o[k] = 0.25f * (a[k] + b[k] + c[k] + d[k]);
    }
  }
  return dst;
}

// Bilinear read at UV, texel centres at +0.5, clamped to the edge: the mesh outline alone decides
// where the content ends (its coverage antialiases the edge).
inline void sample_level(const Level& l, double u, double v, float weight, float* acc) {
  const double x = u * l.scale_x - 0.5, y = v * l.scale_y - 0.5;
  const double fx = std::floor(x), fy = std::floor(y);
  const float dx = float(x - fx), dy = float(y - fy);
  const int64_t xi = int64_t(fx), yi = int64_t(fy);
  const int64_t mx = int64_t(l.w) - 1, my = int64_t(l.h) - 1;
  const size_t x0 = size_t(std::clamp<int64_t>(xi, 0, mx)), x1 = size_t(std::clamp<int64_t>(xi + 1, 0, mx));
  const size_t y0 = size_t(std::clamp<int64_t>(yi, 0, my)), y1 = size_t(std::clamp<int64_t>(yi + 1, 0, my));
  const float* p00 = l.px.data() + (y0 * l.w + x0) * 4;
  const float* p01 = l.px.data() + (y0 * l.w + x1) * 4;
  const float* p10 = l.px.data() + (y1 * l.w + x0) * 4;
  const float* p11 = l.px.data() + (y1 * l.w + x1) * 4;
  const float w00 = (1 - dx) * (1 - dy) * weight, w01 = dx * (1 - dy) * weight;
  const float w10 = (1 - dx) * dy * weight, w11 = dx * dy * weight;
  for (int c = 0; c < 4; ++c) acc[c] += w00 * p00[c] + w01 * p01[c] + w10 * p10[c] + w11 * p11[c];
}

// Keys cubic with a = -1, the same sharp kernel the pre-shrink uses (fit.cc, kSharperBicubicA).
inline double keys_sharp(double x) {
  constexpr double a = -1.0;
  x = std::fabs(x);
  if (x < 1.0) return ((a + 2.0) * x - (a + 3.0)) * x * x + 1.0;
  if (x < 2.0) return (((x - 5.0) * x + 8.0) * x - 4.0) * a;
  return 0.0;
}

// Bicubic read at UV, for the full-resolution level. Against Photoshop's renders of real
// mockups it keeps about 85% of their high-frequency detail where bilinear keeps about 60%.
// Taps clamp to the edge like sample_level. The kernel overshoots, so the result is clamped to a
// valid premultiplied colour (0 <= colour <= alpha <= 1): no halos.
inline void sample_level_cubic(const Level& l, double u, double v, float* acc) {
  const double x = u * l.scale_x - 0.5, y = v * l.scale_y - 0.5;
  const double fx = std::floor(x), fy = std::floor(y);
  const int64_t xi = int64_t(fx), yi = int64_t(fy);
  const int64_t mx = int64_t(l.w) - 1, my = int64_t(l.h) - 1;
  float wx[4], wy[4];
  size_t cx[4];
  for (int k = 0; k < 4; ++k) {
    wx[k] = float(keys_sharp(x - double(xi - 1 + k)));
    wy[k] = float(keys_sharp(y - double(yi - 1 + k)));
    cx[k] = size_t(std::clamp<int64_t>(xi - 1 + k, 0, mx));
  }
  float sum[4] = {0, 0, 0, 0};
  for (int ky = 0; ky < 4; ++ky) {
    const float* row = l.px.data() + size_t(std::clamp<int64_t>(yi - 1 + ky, 0, my)) * l.w * 4;
    float r[4] = {0, 0, 0, 0};
    for (int kx = 0; kx < 4; ++kx) {
      const float* p = row + cx[kx] * 4;
      for (int c = 0; c < 4; ++c) r[c] += wx[kx] * p[c];
    }
    for (int c = 0; c < 4; ++c) sum[c] += wy[ky] * r[c];
  }
  const float a = std::clamp(sum[3], 0.0f, 1.0f);
  for (int c = 0; c < 3; ++c) acc[c] += std::clamp(sum[c], 0.0f, a);
  acc[3] += a;
}

// Bicubic on the full-resolution level; trilinear between the two mip levels around `lod`.
inline void sample(const std::vector<Level>& levels, double u, double v, float lod, float* acc) {
  const int top = int(levels.size()) - 1;
  if (lod <= 0.0f || top == 0) return sample_level_cubic(levels[0], u, v, acc);
  const int l0 = std::min(top, int(lod));
  const float t = l0 == top ? 0.0f : lod - float(l0);
  sample_level(levels[size_t(l0)], u, v, 1.0f - t, acc);
  if (t > 0.0f) sample_level(levels[size_t(l0) + 1], u, v, t, acc);
}

}  // namespace

LayerPixels render_warp(const ImageF& content, const WarpMesh& mesh, uint32_t canvas_w, uint32_t canvas_h,
                        bool linear) {
  LayerPixels out;
  if (mesh.nx < 2 || mesh.ny < 2 || mesh.xy.size() != size_t(mesh.nx) * mesh.ny * 2 || content.width == 0 ||
      content.height == 0 || content.px.size() != size_t(content.width) * content.height * 4) {
    return out;
  }

  double min_x = std::numeric_limits<double>::infinity(), min_y = min_x;
  double max_x = -min_x, max_y = -min_x;
  for (size_t k = 0; k < mesh.xy.size(); k += 2) {
    const double x = mesh.xy[k], y = mesh.xy[k + 1];
    if (!std::isfinite(x) || !std::isfinite(y)) return out;
    min_x = std::min(min_x, x), max_x = std::max(max_x, x);
    min_y = std::min(min_y, y), max_y = std::max(max_y, y);
  }
  // Bounds on whole pixels; the slack keeps float noise in a corner (7.99999) from adding an empty
  // row or column.
  constexpr double kSnap = 1e-6;
  const double left = std::max(0.0, std::floor(min_x + kSnap)), top = std::max(0.0, std::floor(min_y + kSnap));
  const double right = std::min(double(canvas_w), std::ceil(max_x - kSnap));
  const double bottom = std::min(double(canvas_h), std::ceil(max_y - kSnap));
  if (right <= left || bottom <= top) return out;
  const uint32_t W = uint32_t(right - left), H = uint32_t(bottom - top);

  // Shrinking: first resample the content to about its on-canvas size with a sharp bicubic (much
  // closer to Photoshop than the mip levels alone). UV is normalised, so the mesh is unchanged.
  // Sizes come from the mean on-canvas length of the grid lines.
  double len_u = 0.0, len_v = 0.0;
  for (uint32_t j = 0; j < mesh.ny; ++j) {
    for (uint32_t i = 0; i + 1 < mesh.nx; ++i) {
      const size_t a = (size_t(j) * mesh.nx + i) * 2, b = a + 2;
      len_u += std::hypot(mesh.xy[b] - mesh.xy[a], mesh.xy[b + 1] - mesh.xy[a + 1]);
    }
  }
  for (uint32_t i = 0; i < mesh.nx; ++i) {
    for (uint32_t j = 0; j + 1 < mesh.ny; ++j) {
      const size_t a = (size_t(j) * mesh.nx + i) * 2, b = a + size_t(mesh.nx) * 2;
      len_v += std::hypot(mesh.xy[b] - mesh.xy[a], mesh.xy[b + 1] - mesh.xy[a + 1]);
    }
  }
  len_u /= mesh.ny;
  len_v /= mesh.nx;
  const uint32_t pre_w = uint32_t(std::clamp(std::round(len_u), 1.0, double(content.width)));
  const uint32_t pre_h = uint32_t(std::clamp(std::round(len_v), 1.0, double(content.height)));
  ImageF prescaled;
  const bool shrink_first = pre_w < content.width || pre_h < content.height;
  if (shrink_first) prescaled = resize(content, pre_w, pre_h, ResizeFilter::bicubic);
  const ImageF& src = shrink_first ? prescaled : content;
  const double cw = src.width, ch = src.height;

  // Triangles in output-relative coordinates. Per triangle, `s` = content texels per output pixel
  // (from the area ratio). Colour is filtered with a footprint of about s texels: the 4 x 4 colour
  // samples are pulled towards the pixel centre by 1/s, so at 1:1 (s = 1) they meet at the centre
  // and the pixel is copied exactly; when shrinking they spread over the whole pixel, and past 4
  // texels per sample step the mip levels take over.
  std::vector<Triangle> tris;
  tris.reserve(size_t(mesh.nx - 1) * (mesh.ny - 1) * 2);
  const auto vx = [&](uint32_t i, uint32_t j) { return mesh.xy[(size_t(j) * mesh.nx + i) * 2] - left; };
  const auto vy = [&](uint32_t i, uint32_t j) { return mesh.xy[(size_t(j) * mesh.nx + i) * 2 + 1] - top; };
  const double du = 1.0 / (mesh.nx - 1), dv = 1.0 / (mesh.ny - 1);
  float max_lod = 0.0f;
  for (uint32_t j = 0; j + 1 < mesh.ny; ++j) {
    for (uint32_t i = 0; i + 1 < mesh.nx; ++i) {
      // Cell corners 0 = (i, j), 1 = (i+1, j), 2 = (i, j+1), 3 = (i+1, j+1); split along 0-3.
      const uint32_t ci[4] = {i, i + 1, i, i + 1}, cj[4] = {j, j, j + 1, j + 1};
      const int corners[2][3] = {{0, 1, 3}, {0, 2, 3}};
      for (const auto& tri_corners : corners) {
        Triangle t;
        for (int k = 0; k < 3; ++k) {
          const int c = tri_corners[k];
          t.x[k] = vx(ci[c], cj[c]);
          t.y[k] = vy(ci[c], cj[c]);
          t.u[k] = ci[c] * du;
          t.v[k] = cj[c] * dv;
        }
        const double area2 = (t.x[1] - t.x[0]) * (t.y[2] - t.y[0]) - (t.x[2] - t.x[0]) * (t.y[1] - t.y[0]);
        // A mesh point can be anything the file holds: skip triangles with an infinite or NaN corner.
        if (!std::isfinite(area2) || std::abs(area2) < 1e-12) continue;
        t.min_x = std::min({t.x[0], t.x[1], t.x[2]}), t.max_x = std::max({t.x[0], t.x[1], t.x[2]});
        t.min_y = std::min({t.y[0], t.y[1], t.y[2]}), t.max_y = std::max({t.y[0], t.y[1], t.y[2]});
        if (t.max_x < 0 || t.min_x > W || t.max_y < 0 || t.min_y > H) continue;
        t.inv_area2 = 1.0 / area2;
        const double tex_area2 = ((t.u[1] - t.u[0]) * (t.v[2] - t.v[0]) - (t.u[2] - t.u[0]) * (t.v[1] - t.v[0])) * cw * ch;
        const double s = std::sqrt(std::abs(tex_area2 / area2));
        t.shrink = s > 1.0 ? 1.0 - 1.0 / s : 0.0;
        const double step = s * t.shrink / kSamples;  // texels between neighbouring colour samples
        t.lod = step > 1.0 ? float(std::log2(step)) : 0.0f;
        max_lod = std::max(max_lod, t.lod);
        tris.push_back(t);
      }
    }
  }

  // Content, premultiplied (and linear light for 32-bit documents), plus the mip levels in use.
  std::vector<Level> levels(1);
  levels[0].w = src.width;
  levels[0].h = src.height;
  levels[0].scale_x = cw;
  levels[0].scale_y = ch;
  levels[0].px.resize(src.px.size());
  for (size_t i = 0; i < src.px.size(); i += 4) {
    const float a = std::clamp(src.px[i + 3], 0.0f, 1.0f);
    for (int c = 0; c < 3; ++c) {
      const float v = std::clamp(src.px[i + c], 0.0f, 1.0f);
      levels[0].px[i + c] = (linear ? srgb_to_linear(v) : v) * a;
    }
    levels[0].px[i + 3] = a;
  }
  while (float(levels.size() - 1) < std::ceil(max_lod) && (levels.back().w > 1 || levels.back().h > 1)) {
    levels.push_back(reduce(levels.back()));
  }

  const size_t bands = (H + kBandRows - 1) / kBandRows;
  std::vector<std::vector<uint32_t>> band_tris(bands);
  for (uint32_t k = 0; k < tris.size(); ++k) {
    const double lo = std::clamp(std::floor(tris[k].min_y / kBandRows), 0.0, double(bands - 1));
    const double hi = std::clamp(std::floor(tris[k].max_y / kBandRows), 0.0, double(bands - 1));
    for (size_t b = size_t(lo); b <= size_t(hi) && b < bands; ++b) band_tris[b].push_back(k);
  }

  out.x = int32_t(left);
  out.y = int32_t(top);
  out.width = W;
  out.height = H;
  out.rgba.assign(size_t(W) * H * 4, 0.0f);

  const size_t sw = size_t(W) * kSamples;  // sample columns
  constexpr double kEps = 1e-7;            // barycentric slack, so shared edges leave no cracks
  const float inv_samples = 1.0f / float(kSamples * kSamples);
  parallel_claim(bands, [&](auto& claim) {
    // Per coverage sample: the colour sample's UV and mip level; lod < 0 means outside the mesh.
    const size_t n = sw * kBandRows * kSamples;
    std::vector<float> su(n), sv(n), slod(n);
    size_t b;
    while (claim(b)) {
      const uint32_t r0 = uint32_t(b) * kBandRows, r1 = std::min(H, r0 + kBandRows);
      const int64_t sr0 = int64_t(r0) * kSamples, sr1 = int64_t(r1) * kSamples;  // sample rows
      std::fill(slod.begin(), slod.begin() + (sr1 - sr0) * sw, -1.0f);

      for (uint32_t k : band_tris[b]) {
        const Triangle& t = tris[k];
        const auto bary = [&t](double px, double py, double& w0, double& w1) {
          w0 = ((t.x[1] - px) * (t.y[2] - py) - (t.x[2] - px) * (t.y[1] - py)) * t.inv_area2;
          w1 = ((t.x[2] - px) * (t.y[0] - py) - (t.x[0] - px) * (t.y[2] - py)) * t.inv_area2;
        };
        // Coverage samples sit at (s + 0.5) / kSamples; visit those in the bounding box. The box is
        // first held to just past the canvas, so a far-off corner can't overflow the conversion.
        const auto on_x = [W](double v) { return std::clamp(v, -1.0, double(W) + 1.0); };
        const auto on_y = [H](double v) { return std::clamp(v, -1.0, double(H) + 1.0); };
        const int64_t kx0 = std::max<int64_t>(0, int64_t(std::ceil(on_x(t.min_x) * kSamples - 0.5)));
        const int64_t kx1 = std::min<int64_t>(int64_t(sw) - 1, int64_t(std::floor(on_x(t.max_x) * kSamples - 0.5)));
        const int64_t ky0 = std::max<int64_t>(sr0, int64_t(std::ceil(on_y(t.min_y) * kSamples - 0.5)));
        const int64_t ky1 = std::min<int64_t>(sr1 - 1, int64_t(std::floor(on_y(t.max_y) * kSamples - 0.5)));
        for (int64_t ky = ky0; ky <= ky1; ++ky) {
          const double py = (double(ky) + 0.5) / kSamples;
          const double cy = std::floor(py) + 0.5;
          const size_t row = size_t(ky - sr0) * sw;
          for (int64_t kx = kx0; kx <= kx1; ++kx) {
            const double px = (double(kx) + 0.5) / kSamples;
            double w0, w1;
            bary(px, py, w0, w1);
            if (w0 < -kEps || w1 < -kEps || 1.0 - w0 - w1 < -kEps) continue;
            // The colour sample: moved towards the pixel centre. The triangle's mapping is affine,
            // so extrapolating it a little past the edge is fine; UV is clamped below.
            const double cx = std::floor(px) + 0.5;
            bary(cx + (px - cx) * t.shrink, cy + (py - cy) * t.shrink, w0, w1);
            const double w2 = 1.0 - w0 - w1;
            su[row + kx] = float(std::clamp(w0 * t.u[0] + w1 * t.u[1] + w2 * t.u[2], 0.0, 1.0));
            sv[row + kx] = float(std::clamp(w0 * t.v[0] + w1 * t.v[1] + w2 * t.v[2], 0.0, 1.0));
            slod[row + kx] = t.lod;
          }
        }
      }

      for (uint32_t r = r0; r < r1; ++r) {
        for (uint32_t x = 0; x < W; ++x) {
          float acc[4] = {0, 0, 0, 0};
          // Where the content isn't shrunk, a pixel's colour samples all sit at its centre: read
          // once, reuse.
          float last[4] = {0, 0, 0, 0}, last_u = -1.0f, last_v = -1.0f, last_lod = -1.0f;
          for (int sy = 0; sy < kSamples; ++sy) {
            const size_t row = (size_t(r) * kSamples + sy - size_t(sr0)) * sw + size_t(x) * kSamples;
            for (int sx = 0; sx < kSamples; ++sx) {
              const float lod = slod[row + sx], u = su[row + sx], v = sv[row + sx];
              if (lod < 0.0f) continue;
              if (u != last_u || v != last_v || lod != last_lod) {
                last[0] = last[1] = last[2] = last[3] = 0.0f;
                sample(levels, u, v, lod, last);
                last_u = u, last_v = v, last_lod = lod;
              }
              for (int c = 0; c < 4; ++c) acc[c] += last[c];
            }
          }
          float* o = out.rgba.data() + (size_t(r) * W + x) * 4;
          const float a = std::min(1.0f, acc[3] * inv_samples);
          o[3] = a;
          if (a > 1e-6f) {
            for (int c = 0; c < 3; ++c) o[c] = std::clamp(acc[c] * inv_samples / a, 0.0f, 1.0f);
          }
        }
      }
    }
  });
  return out;
}

}  // namespace psdnative
