#include "composite.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <set>

#include "color.h"
#include "parallel.h"

namespace psdnative {

namespace {

struct Rect {
  int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // half-open
  bool empty() const { return x1 <= x0 || y1 <= y0; }
};

Rect intersect(Rect a, Rect b) {
  return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
}

// x + width, in 64 bits and held to int32's range (callers intersect with the canvas anyway).
inline int32_t end_of(int32_t x, uint32_t width) { return int32_t(std::min<int64_t>(int64_t(x) + width, INT32_MAX)); }

Rect rect_of(const LayerPixels& p) { return {p.x, p.y, end_of(p.x, p.width), end_of(p.y, p.height)}; }

struct Ctx {
  uint32_t width;
  uint32_t height;
  std::vector<Warning>& warnings;
  std::set<std::string> warned;

  Rect canvas() const { return {0, 0, int32_t(width), int32_t(height)}; }

  BlendMode mode(const Node& n) {
    if (n.blend == BlendMode::pass_through) return BlendMode::normal;
    if (blend_mode_supported(n.blend)) return n.blend;
    if (warned.insert(n.path).second) {
      warnings.push_back({"blend_mode_unsupported", n.path,
                          "The \"" + std::string(blend_mode_name(n.blend)) +
                              "\" blend mode isn't supported, so this layer is drawn with the normal blend mode."});
    }
    return BlendMode::normal;
  }
};

inline float mask_at(const MaskPixels* m, int32_t x, int32_t y) {
  if (!m) return 1.0f;
  const int64_t mx = int64_t(x) - m->x, my = int64_t(y) - m->y;
  if (mx < 0 || my < 0 || mx >= int64_t(m->width) || my >= int64_t(m->height)) return m->outside;
  return m->value[size_t(my) * m->width + size_t(mx)];
}

// Source-atop with weight w: the backdrop's alpha is kept and its colour moves toward the blended
// colour Cs' = (1 - ab) Cs + ab B(Cb, Cs) by w.
inline void blend_atop(float* d, const float* s, float w, BlendMode mode) {
  if (w <= 0.0f || d[3] <= 0.0f) return;
  float b[3];
  blend_rgb(mode, d, s, b);
  for (int k = 0; k < 3; ++k) {
    const float cs = (1.0f - d[3]) * s[k] + d[3] * b[k];
    d[k] += w * (cs - d[k]);
  }
}

// W3C/Photoshop compositing of one straight-alpha source pixel onto a straight-alpha backdrop:
//   Cs' = (1 - ab) Cs + ab B(Cb, Cs);  ao = as + ab (1 - as);  Co = (as Cs' + ab (1 - as) Cb) / ao
inline void blend_over(float* d, const float* s, float sa, BlendMode mode) {
  if (sa <= 0.0f) return;
  const float da = d[3];
  float cs[3] = {s[0], s[1], s[2]};
  if (mode != BlendMode::normal && da > 0.0f) {
    float b[3];
    blend_rgb(mode, d, s, b);
    for (int c = 0; c < 3; ++c) cs[c] = (1.0f - da) * s[c] + da * b[c];
  }
  const float oa = sa + da * (1.0f - sa);
  if (oa <= 0.0f) {
    d[0] = d[1] = d[2] = d[3] = 0.0f;
    return;
  }
  const float k = da * (1.0f - sa);
  for (int c = 0; c < 3; ++c) d[c] = (sa * cs[c] + k * d[c]) / oa;
  d[3] = std::min(oa, 1.0f);
}

// Draw a layer onto dst: alpha = pixel alpha x mask x alpha_mul.
void draw_pixels(Canvas& dst, const LayerPixels& px, const MaskPixels* mask, float alpha_mul, BlendMode mode) {
  const Rect r = intersect(rect_of(px), {0, 0, int32_t(dst.width), int32_t(dst.height)});
  if (r.empty() || alpha_mul <= 0.0f) return;
  parallel_rows(size_t(r.y1 - r.y0), size_t(r.x1 - r.x0), [&](size_t b, size_t e) {
    for (size_t row = b; row < e; ++row) {
      const int32_t y = r.y0 + int32_t(row);
      const float* s = px.rgba.data() + (size_t(y - px.y) * px.width + size_t(r.x0 - px.x)) * 4;
      float* d = dst.rgba.data() + (size_t(y) * dst.width + size_t(r.x0)) * 4;
      for (int32_t x = r.x0; x < r.x1; ++x, s += 4, d += 4) {
        const float sa = s[3] * mask_at(mask, x, y) * alpha_mul;
        blend_over(d, s, sa, mode);
      }
    }
  });
}

void draw_stack(Canvas& dst, const std::vector<Node>& stack, Ctx& ctx);

// Crop a document-sized canvas to the bounding box of its non-transparent pixels.
LayerPixels crop_to_content(Canvas&& c) {
  int32_t x0 = int32_t(c.width), y0 = int32_t(c.height), x1 = 0, y1 = 0;
  for (uint32_t y = 0; y < c.height; ++y) {
    const float* row = c.rgba.data() + size_t(y) * c.width * 4;
    for (uint32_t x = 0; x < c.width; ++x) {
      if (row[x * 4 + 3] > 0.0f) {
        x0 = std::min(x0, int32_t(x));
        x1 = std::max(x1, int32_t(x) + 1);
        y0 = std::min(y0, int32_t(y));
        y1 = std::max(y1, int32_t(y) + 1);
      }
    }
  }
  LayerPixels out;
  if (x1 <= x0 || y1 <= y0) return out;
  out.x = x0;
  out.y = y0;
  out.width = uint32_t(x1 - x0);
  out.height = uint32_t(y1 - y0);
  if (out.width == c.width && out.height == c.height) {
    out.rgba = std::move(c.rgba);
    return out;
  }
  out.rgba.resize(size_t(out.width) * out.height * 4);
  for (uint32_t y = 0; y < out.height; ++y) {
    const float* s = c.rgba.data() + (size_t(y0 + y) * c.width + size_t(x0)) * 4;
    std::copy(s, s + size_t(out.width) * 4, out.rgba.data() + size_t(y) * out.width * 4);
  }
  return out;
}

// Render a node on its own: pixel layers with mask and fill folded into alpha (not opacity);
// groups composited in isolation, with the group mask folded in.
// A pixel layer with opacity x fill = 0 (a skipped adjustment layer, for one) adds nothing to the
// canvas. It still matters as a clipping base.
inline bool draws_nothing(const Node& n) { return n.kind == Node::Kind::pixels && n.opacity * n.fill <= 0.0f; }

LayerPixels materialize(const Node& n, Ctx& ctx) {
  if (n.kind == Node::Kind::pixels) {
    LayerPixels px = n.pixels ? n.pixels() : LayerPixels{};
    if (px.rgba.empty()) return px;
    const std::optional<MaskPixels> m = n.mask ? n.mask() : std::nullopt;
    const MaskPixels* mp = m ? &*m : nullptr;
    if (mp || n.fill < 1.0f) {
      for (uint32_t y = 0; y < px.height; ++y) {
        float* s = px.rgba.data() + size_t(y) * px.width * 4;
        for (uint32_t x = 0; x < px.width; ++x) {
          s[x * 4 + 3] *= mask_at(mp, px.x + int32_t(x), px.y + int32_t(y)) * n.fill;
        }
      }
    }
    return px;
  }
  Canvas tmp{ctx.width, ctx.height, std::vector<float>(size_t(ctx.width) * ctx.height * 4, 0.0f)};
  draw_stack(tmp, n.children, ctx);
  // A group's fill opacity scales its content like a second opacity (there are no effects to spare).
  const std::optional<MaskPixels> m = n.mask ? n.mask() : std::nullopt;
  if (m || n.fill < 1.0f) {
    const MaskPixels* mp = m ? &*m : nullptr;
    for (uint32_t y = 0; y < tmp.height; ++y) {
      float* row = tmp.rgba.data() + size_t(y) * tmp.width * 4;
      for (uint32_t x = 0; x < tmp.width; ++x) row[x * 4 + 3] *= mask_at(mp, int32_t(x), int32_t(y)) * n.fill;
    }
  }
  return crop_to_content(std::move(tmp));
}

void draw_node(Canvas& dst, const Node& n, Ctx& ctx) {
  if (!n.visible) return;
  if (n.kind == Node::Kind::pixels) {
    if (draws_nothing(n)) return;
    const BlendMode mode = ctx.mode(n);
    LayerPixels px = n.pixels ? n.pixels() : LayerPixels{};
    if (px.rgba.empty()) return;
    const std::optional<MaskPixels> m = n.mask ? n.mask() : std::nullopt;
    draw_pixels(dst, px, m ? &*m : nullptr, n.opacity * n.fill, mode);
    return;
  }
  if (n.blend == BlendMode::pass_through) {
    const std::optional<MaskPixels> m = n.mask ? n.mask() : std::nullopt;
    const float opacity = n.opacity * n.fill;
    if (opacity >= 1.0f && !m) {
      draw_stack(dst, n.children, ctx);
      return;
    }
    // Pass-through with opacity or a mask: composite the children onto a copy of the backdrop,
    // then mix that with the backdrop by opacity x mask (premultiplied).
    Canvas copy = dst;
    draw_stack(copy, n.children, ctx);
    const MaskPixels* mp = m ? &*m : nullptr;
    parallel_rows(dst.height, dst.width, [&](size_t b, size_t e) {
      for (size_t y = b; y < e; ++y) {
        float* d = dst.rgba.data() + y * dst.width * 4;
        const float* c = copy.rgba.data() + y * dst.width * 4;
        for (uint32_t x = 0; x < dst.width; ++x, d += 4, c += 4) {
          const float t = opacity * mask_at(mp, int32_t(x), int32_t(y));
          const float a = d[3] + (c[3] - d[3]) * t;
          if (a <= 0.0f) {
            d[0] = d[1] = d[2] = d[3] = 0.0f;
            continue;
          }
          for (int k = 0; k < 3; ++k) d[k] = (d[k] * d[3] * (1.0f - t) + c[k] * c[3] * t) / a;
          d[3] = a;
        }
      }
    });
    return;
  }
  const BlendMode mode = ctx.mode(n);
  const LayerPixels px = materialize(n, ctx);
  if (!px.rgba.empty()) draw_pixels(dst, px, nullptr, n.opacity, mode);
}

// A clipping base and the layers clipped to it (all visible).
void draw_clip_group(Canvas& dst, const Node& base, const std::vector<const Node*>& clipped, Ctx& ctx) {
  const BlendMode base_mode = ctx.mode(base);

  // The base on its own. shape = pixel alpha x mask (what clipped layers are clipped to);
  // group alpha starts as shape x fill.
  LayerPixels g;
  std::vector<float> shape;
  if (base.kind == Node::Kind::pixels) {
    g = base.pixels ? base.pixels() : LayerPixels{};
    if (g.rgba.empty()) return;
    const std::optional<MaskPixels> m = base.mask ? base.mask() : std::nullopt;
    const MaskPixels* mp = m ? &*m : nullptr;
    shape.resize(size_t(g.width) * g.height);
    for (uint32_t y = 0; y < g.height; ++y) {
      for (uint32_t x = 0; x < g.width; ++x) {
        const size_t i = size_t(y) * g.width + x;
        shape[i] = g.rgba[i * 4 + 3] * mask_at(mp, g.x + int32_t(x), g.y + int32_t(y));
        g.rgba[i * 4 + 3] = shape[i] * base.fill;
      }
    }
  } else {
    g = materialize(base, ctx);
    if (g.rgba.empty()) return;
    shape.resize(size_t(g.width) * g.height);
    for (size_t i = 0; i < shape.size(); ++i) shape[i] = g.rgba[i * 4 + 3];
  }
  const Rect gr = rect_of(g);
  auto shape_at = [&](int32_t x, int32_t y) -> float {
    if (x < gr.x0 || y < gr.y0 || x >= gr.x1 || y >= gr.y1) return 0.0f;
    return shape[size_t(y - g.y) * g.width + size_t(x - g.x)];
  };

  // A pass-through group can't be isolated: Photoshop composites it onto the backdrop as usual and
  // then blends the clipped layers onto that result inside the group's coverage (verified on
  // psd-tools' clipping-mask4.psd and passthrough_clipping_mask_blendmode.psd).
  const bool pass_through_base = base.kind == Node::Kind::group && base.blend == BlendMode::pass_through;
  if (!base.blend_clipped_as_group || pass_through_base) {
    // "Blend Clipped Layers as Group" off: each clipped layer blends with everything below,
    // limited to the base's shape. The base's opacity still applies to the whole group.
    if (pass_through_base) {
      draw_node(dst, base, ctx);
    } else {
      draw_pixels(dst, g, nullptr, base.opacity, base_mode);
    }
    // Transparency Shapes Layer off: the shape is the base's mask alone (everywhere without one).
    std::optional<MaskPixels> shape_mask;
    if (!base.transparency_shapes && base.kind == Node::Kind::pixels && base.mask) shape_mask = base.mask();
    const MaskPixels* smp = shape_mask ? &*shape_mask : nullptr;
    auto clip_shape = [&](int32_t x, int32_t y) {
      return base.transparency_shapes ? shape_at(x, y) : mask_at(smp, x, y);
    };
    for (const Node* c : clipped) {
      const BlendMode mode = ctx.mode(*c);
      const LayerPixels cp = materialize(*c, ctx);
      if (cp.rgba.empty()) continue;
      const Rect r = base.transparency_shapes ? intersect(intersect(rect_of(cp), gr), ctx.canvas())
                                              : intersect(rect_of(cp), ctx.canvas());
      if (r.empty()) continue;
      parallel_rows(size_t(r.y1 - r.y0), size_t(r.x1 - r.x0), [&](size_t b, size_t e) {
        for (size_t row = b; row < e; ++row) {
          const int32_t y = r.y0 + int32_t(row);
          for (int32_t x = r.x0; x < r.x1; ++x) {
            const float* s = cp.rgba.data() + (size_t(y - cp.y) * cp.width + size_t(x - cp.x)) * 4;
            float* d = dst.rgba.data() + (size_t(y) * dst.width + size_t(x)) * 4;
            const float w = s[3] * c->opacity * clip_shape(x, y) * base.opacity;
            if (pass_through_base) {
              // Weight relative to what's already there: over a transparent backdrop the result's
              // alpha is the group's coverage itself, so the clip applies fully (source-atop).
              blend_atop(d, s, d[3] > 0.0f ? std::min(1.0f, w / d[3]) : 0.0f, mode);
            } else {
              blend_over(d, s, w, mode);
            }
          }
        }
      });
    }
    return;
  }

  // Default: clipped layers composite onto the base only, inside its shape S. With group alpha A
  // (= S x base fill) and clipped coverage ac:
  //   Cs' = (1 - A) Cc + A B(Cg, Cc)
  //   Pg' = (1 - ac) A Cg + ac (A Cs' + (S - A) Cc),   A' = A + ac (S - A)
  // With base fill 100% (A = S) this is "source-atop": the group keeps the base's alpha.
  for (const Node* c : clipped) {
    const BlendMode mode = ctx.mode(*c);
    const LayerPixels cp = materialize(*c, ctx);
    if (cp.rgba.empty()) continue;
    const Rect r = intersect(rect_of(cp), gr);
    if (r.empty()) continue;
    parallel_rows(size_t(r.y1 - r.y0), size_t(r.x1 - r.x0), [&](size_t b, size_t e) {
      for (size_t row = b; row < e; ++row) {
        const int32_t y = r.y0 + int32_t(row);
        for (int32_t x = r.x0; x < r.x1; ++x) {
          const float* s = cp.rgba.data() + (size_t(y - cp.y) * cp.width + size_t(x - cp.x)) * 4;
          const size_t gi = size_t(y - g.y) * g.width + size_t(x - g.x);
          float* d = g.rgba.data() + gi * 4;
          const float ac = s[3] * c->opacity;
          const float S = shape[gi];
          if (ac <= 0.0f || S <= 0.0f) continue;
          const float A = d[3];
          float cs[3] = {s[0], s[1], s[2]};
          if (mode != BlendMode::normal && A > 0.0f) {
            float bl[3];
            blend_rgb(mode, d, s, bl);
            for (int k = 0; k < 3; ++k) cs[k] = (1.0f - A) * s[k] + A * bl[k];
          }
          const float na = A + ac * (S - A);
          if (na <= 0.0f) continue;
          for (int k = 0; k < 3; ++k) {
            d[k] = ((1.0f - ac) * A * d[k] + ac * (A * cs[k] + (S - A) * s[k])) / na;
          }
          d[3] = na;
        }
      }
    });
  }
  draw_pixels(dst, g, nullptr, base.opacity, base_mode);
}

void draw_stack(Canvas& dst, const std::vector<Node>& stack, Ctx& ctx) {
  size_t i = 0;
  while (i < stack.size()) {
    const Node& base = stack[i];
    size_t j = i + 1;
    while (j < stack.size() && stack[j].clipped) ++j;
    if (j == i + 1) {
      draw_node(dst, base, ctx);  // also an orphan clipped layer at the bottom: drawn normally
    } else if (base.visible) {
      std::vector<const Node*> clipped;
      for (size_t k = i + 1; k < j; ++k) {
        if (stack[k].visible && !draws_nothing(stack[k])) clipped.push_back(&stack[k]);
      }
      if (clipped.empty()) {
        draw_node(dst, base, ctx);
      } else {
        draw_clip_group(dst, base, clipped, ctx);
      }
    }
    // A hidden base hides everything clipped to it.
    i = j;
  }
}

}  // namespace

MaskPixels multiply_masks(const MaskPixels& a, const MaskPixels& b) {
  MaskPixels out;
  out.outside = a.outside * b.outside;
  const bool ea = a.width == 0 || a.height == 0, eb = b.width == 0 || b.height == 0;
  if (ea && eb) return out;
  int32_t x0, y0, x1, y1;
  if (ea || eb) {
    const MaskPixels& r = ea ? b : a;
    x0 = r.x, y0 = r.y, x1 = end_of(r.x, r.width), y1 = end_of(r.y, r.height);
  } else {
    x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y);
    x1 = std::max(end_of(a.x, a.width), end_of(b.x, b.width));
    y1 = std::max(end_of(a.y, a.height), end_of(b.y, b.height));
  }
  out.x = x0;
  out.y = y0;
  out.width = uint32_t(int64_t(x1) - x0);
  out.height = uint32_t(int64_t(y1) - y0);
  out.value.resize(size_t(out.width) * out.height);
  auto sample = [](const MaskPixels& m, int32_t x, int32_t y) { return mask_at(&m, x, y); };
  for (int32_t y = y0; y < y1; ++y) {
    for (int32_t x = x0; x < x1; ++x) {
      out.value[size_t(y - y0) * out.width + size_t(x - x0)] = sample(a, x, y) * sample(b, x, y);
    }
  }
  return out;
}

namespace {

// One box-blur pass of radius r along rows (stride 1) or columns, values beyond the ends = pad.
void box_pass(std::vector<float>& v, uint32_t w, uint32_t h, int r, bool horizontal, float pad) {
  if (r <= 0) return;
  const uint32_t lines = horizontal ? h : w, len = horizontal ? w : h;
  const size_t step = horizontal ? 1 : w;
  const float inv = 1.0f / float(2 * r + 1);
  parallel_rows(lines, size_t(len) * 4, [&](size_t l0, size_t l1) {
    std::vector<float> line(len);
    for (size_t l = l0; l < l1; ++l) {
      float* base = v.data() + (horizontal ? l * w : l);
      for (uint32_t i = 0; i < len; ++i) line[i] = base[i * step];
      auto at = [&](long i) { return i < 0 || i >= long(len) ? pad : line[size_t(i)]; };
      double acc = 0.0;
      for (long i = -r; i <= r; ++i) acc += at(i);
      for (uint32_t i = 0; i < len; ++i) {
        base[i * step] = float(acc) * inv;
        acc += at(long(i) + r + 1) - at(long(i) - r);
      }
    }
  });
}

}  // namespace

void feather_mask(MaskPixels& m, double radius) {
  if (radius <= 0.0 || m.width == 0 || m.height == 0) return;
  const double sigma = radius;  // measured: Photoshop feather radius = Gaussian sigma (MAE < 0.11/255)
  // Three box blurs approximating a Gaussian (W. Jarosz, "Fast Image Convolutions").
  const double ideal = std::sqrt(12.0 * sigma * sigma / 3.0 + 1.0);
  int wl = int(std::floor(ideal));
  if (wl % 2 == 0) --wl;
  const int wu = wl + 2;
  const int mcount = int(std::lround((12.0 * sigma * sigma - 3.0 * wl * wl - 12.0 * wl - 9.0) / (-4.0 * wl - 4.0)));
  int radii[3];
  for (int i = 0; i < 3; ++i) radii[i] = ((i < mcount ? wl : wu) - 1) / 2;
  const int grow = radii[0] + radii[1] + radii[2];
  const uint32_t w = m.width + 2 * uint32_t(grow), h = m.height + 2 * uint32_t(grow);
  std::vector<float> v(size_t(w) * h, m.outside);
  for (uint32_t y = 0; y < m.height; ++y) {
    std::copy_n(m.value.data() + size_t(y) * m.width, m.width, v.data() + size_t(y + grow) * w + grow);
  }
  for (int r : radii) {
    box_pass(v, w, h, r, true, m.outside);
    box_pass(v, w, h, r, false, m.outside);
  }
  m.x -= grow;
  m.y -= grow;
  m.width = w;
  m.height = h;
  m.value = std::move(v);
}

Canvas composite(uint32_t width, uint32_t height, const std::vector<Node>& stack, std::vector<Warning>& warnings) {
  Canvas canvas{width, height, std::vector<float>(size_t(width) * height * 4, 0.0f)};
  Ctx ctx{width, height, warnings, {}};
  draw_stack(canvas, stack, ctx);
  return canvas;
}

std::vector<uint8_t> to_rgba8(const Canvas& canvas, bool to_srgb) {
  std::vector<uint8_t> out(size_t(canvas.width) * canvas.height * 4);
  parallel_rows(canvas.height, canvas.width, [&](size_t b, size_t e) {
    for (size_t i = b * canvas.width * 4; i < e * canvas.width * 4; i += 4) {
      for (int c = 0; c < 4; ++c) {
        float v = canvas.rgba[i + c];
        if (to_srgb && c < 3) v = linear_to_srgb(v);
        out[i + c] = static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
      }
    }
  });
  return out;
}

void collect_blend_warnings(const std::vector<Node>& stack, std::vector<Warning>& warnings) {
  Ctx ctx{0, 0, warnings, {}};
  for (const auto& w : warnings) {
    if (w.code == "blend_mode_unsupported") ctx.warned.insert(w.layer_path);
  }
  // The layers draw_stack() would ask for a blend mode, in the same order: each base, then what is
  // clipped to it. A hidden base hides its clipped layers; a base that draws nothing counts only
  // when something is clipped to it.
  const std::function<void(const std::vector<Node>&)> walk = [&](const std::vector<Node>& nodes) {
    size_t i = 0;
    while (i < nodes.size()) {
      size_t j = i + 1;
      while (j < nodes.size() && nodes[j].clipped) ++j;
      const Node& base = nodes[i];
      if (base.visible) {
        std::vector<const Node*> clipped;
        for (size_t k = i + 1; k < j; ++k) {
          if (nodes[k].visible && !draws_nothing(nodes[k])) clipped.push_back(&nodes[k]);
        }
        if (!clipped.empty() || !draws_nothing(base)) ctx.mode(base);
        if (base.kind == Node::Kind::group) walk(base.children);
        for (const Node* c : clipped) {
          ctx.mode(*c);
          if (c->kind == Node::Kind::group) walk(c->children);
        }
      }
      i = j;
    }
  };
  walk(stack);
}

}  // namespace psdnative
