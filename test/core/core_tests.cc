// Core tests: plain C++, no Node, no PSD files. Blend functions against hand-calculated values,
// fit sizes for each mode, resampling, compositing and smart object warp rendering.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>

#include "blend.h"
#include "composite.h"
#include "errors.h"
#include "fit.h"
#include "parallel.h"
#include "warp.h"

using namespace psdnative;

namespace {

float bl(BlendMode m, float a, float b) { return blend_channel(m, a, b); }

LayerPixels solid(int32_t x, int32_t y, uint32_t w, uint32_t h, float r, float g, float b, float a) {
  LayerPixels p{x, y, w, h, std::vector<float>(size_t(w) * h * 4)};
  for (size_t i = 0; i < size_t(w) * h; ++i) {
    p.rgba[i * 4] = r;
    p.rgba[i * 4 + 1] = g;
    p.rgba[i * 4 + 2] = b;
    p.rgba[i * 4 + 3] = a;
  }
  return p;
}

Node layer(LayerPixels px, BlendMode mode = BlendMode::normal, float opacity = 1.0f) {
  Node n;
  n.path = "layer";
  n.blend = mode;
  n.opacity = opacity;
  n.pixels = [px] { return px; };
  return n;
}

const float* at(const Canvas& c, uint32_t x, uint32_t y) { return c.rgba.data() + (size_t(y) * c.width + x) * 4; }

// An affine warp: content placed on the canvas rectangle (x0, y0)-(x1, y1).
WarpMesh rect_mesh(double x0, double y0, double x1, double y1) {
  return WarpMesh{2, 2, {x0, y0, x1, y0, x0, y1, x1, y1}};
}

const float* px_at(const LayerPixels& p, int32_t x, int32_t y) {
  return p.rgba.data() + (size_t(y - p.y) * p.width + size_t(x - p.x)) * 4;
}

}  // namespace

TEST_CASE("separable blend modes match hand-calculated values") {
  CHECK(bl(BlendMode::normal, 0.2f, 0.7f) == doctest::Approx(0.7f));
  CHECK(bl(BlendMode::multiply, 0.5f, 0.5f) == doctest::Approx(0.25f));
  CHECK(bl(BlendMode::multiply, 1.0f, 0.3f) == doctest::Approx(0.3f));
  CHECK(bl(BlendMode::screen, 0.5f, 0.5f) == doctest::Approx(0.75f));
  CHECK(bl(BlendMode::screen, 0.0f, 0.3f) == doctest::Approx(0.3f));
  // overlay: a < 0.5 -> 2ab, else 1 - 2(1-a)(1-b)
  CHECK(bl(BlendMode::overlay, 0.25f, 0.5f) == doctest::Approx(0.25f));
  CHECK(bl(BlendMode::overlay, 0.25f, 0.8f) == doctest::Approx(0.4f));
  CHECK(bl(BlendMode::overlay, 0.75f, 0.5f) == doctest::Approx(0.75f));
  CHECK(bl(BlendMode::overlay, 0.75f, 0.2f) == doctest::Approx(0.6f));
  // soft light (spec formula): b = 0.5 is identity
  CHECK(bl(BlendMode::soft_light, 0.3f, 0.5f) == doctest::Approx(0.3f));
  // b < 0.5: a - (1-2b) a (1-a) = 0.5 - 0.5*0.5*0.5
  CHECK(bl(BlendMode::soft_light, 0.5f, 0.25f) == doctest::Approx(0.375f));
  // b >= 0.5, a <= 0.25: D(0.25) = ((16*0.25-12)*0.25+4)*0.25 = 0.5; 0.25 + 0.5*(0.5-0.25)
  CHECK(bl(BlendMode::soft_light, 0.25f, 0.75f) == doctest::Approx(0.375f));
  // b >= 0.5, a > 0.25: D(a) = sqrt(a); 0.64 + 0.5*(0.8-0.64)
  CHECK(bl(BlendMode::soft_light, 0.64f, 0.75f) == doctest::Approx(0.72f));
  CHECK(bl(BlendMode::darken, 0.3f, 0.6f) == doctest::Approx(0.3f));
  CHECK(bl(BlendMode::lighten, 0.3f, 0.6f) == doctest::Approx(0.6f));
  CHECK(bl(BlendMode::linear_dodge, 0.3f, 0.4f) == doctest::Approx(0.7f));
  CHECK(bl(BlendMode::linear_dodge, 0.7f, 0.6f) == doctest::Approx(1.0f));
  CHECK(bl(BlendMode::color_dodge, 0.25f, 0.5f) == doctest::Approx(0.5f));
  CHECK(bl(BlendMode::color_dodge, 0.0f, 0.9f) == doctest::Approx(0.0f));
  CHECK(bl(BlendMode::color_dodge, 0.5f, 1.0f) == doctest::Approx(1.0f));
  CHECK(bl(BlendMode::color_burn, 0.75f, 0.5f) == doctest::Approx(0.5f));
  CHECK(bl(BlendMode::color_burn, 1.0f, 0.0f) == doctest::Approx(1.0f));
  CHECK(bl(BlendMode::color_burn, 0.5f, 0.0f) == doctest::Approx(0.0f));
  CHECK(bl(BlendMode::linear_burn, 0.7f, 0.6f) == doctest::Approx(0.3f));
  CHECK(bl(BlendMode::hard_light, 0.6f, 0.25f) == doctest::Approx(0.3f));
  CHECK(bl(BlendMode::difference, 0.2f, 0.7f) == doctest::Approx(0.5f));
  CHECK(bl(BlendMode::exclusion, 0.5f, 0.5f) == doctest::Approx(0.5f));
  CHECK(bl(BlendMode::subtract, 0.7f, 0.2f) == doctest::Approx(0.5f));
  CHECK(bl(BlendMode::divide, 0.3f, 0.6f) == doctest::Approx(0.5f));
  CHECK(bl(BlendMode::linear_light, 0.5f, 0.75f) == doctest::Approx(1.0f));
  CHECK(bl(BlendMode::pin_light, 0.8f, 0.2f) == doctest::Approx(0.4f));
  CHECK(bl(BlendMode::hard_mix, 0.6f, 0.5f) == doctest::Approx(1.0f));
  CHECK(bl(BlendMode::hard_mix, 0.4f, 0.5f) == doctest::Approx(0.0f));
  // Photoshop's edge cases (measured): vivid light follows the source at 0/1, hard mix the backdrop.
  CHECK(bl(BlendMode::vivid_light, 0.0f, 1.0f) == doctest::Approx(1.0f));
  CHECK(bl(BlendMode::vivid_light, 1.0f, 0.0f) == doctest::Approx(0.0f));
  CHECK(bl(BlendMode::hard_mix, 0.0f, 1.0f) == doctest::Approx(0.0f));
  CHECK(bl(BlendMode::hard_mix, 1.0f, 0.0f) == doctest::Approx(1.0f));
  CHECK(bl(BlendMode::color_dodge, 0.0f, 1.0f) == doctest::Approx(0.0f));
  CHECK(bl(BlendMode::color_burn, 1.0f, 0.0f) == doctest::Approx(1.0f));
}

TEST_CASE("non-separable blend modes") {
  const float gray[3] = {0.5f, 0.5f, 0.5f};
  const float red[3] = {1.0f, 0.0f, 0.0f};
  float out[3];
  // luminosity of gray onto gray is gray
  blend_rgb(BlendMode::luminosity, gray, gray, out);
  CHECK(out[0] == doctest::Approx(0.5f));
  // color: hue+saturation of red, luminosity of the gray backdrop (0.5)
  blend_rgb(BlendMode::color, gray, red, out);
  CHECK(0.3f * out[0] + 0.59f * out[1] + 0.11f * out[2] == doctest::Approx(0.5f).epsilon(0.01));
  CHECK(out[0] > out[1]);
  CHECK(out[1] == doctest::Approx(out[2]));
  // saturation of a gray source removes the backdrop's saturation
  blend_rgb(BlendMode::saturation, red, gray, out);
  CHECK(out[0] == doctest::Approx(out[1]));
  CHECK(out[1] == doctest::Approx(out[2]));
  blend_rgb(BlendMode::darker_color, gray, red, out);  // lum(red) = 0.3 < 0.5
  CHECK(out[0] == doctest::Approx(1.0f));
  blend_rgb(BlendMode::lighter_color, gray, red, out);
  CHECK(out[0] == doctest::Approx(0.5f));
}

TEST_CASE("supported blend modes") {
  CHECK(blend_mode_supported(BlendMode::multiply));
  CHECK(blend_mode_supported(BlendMode::hue));
  CHECK_FALSE(blend_mode_supported(BlendMode::dissolve));
}

TEST_CASE("fit placement: cover, contain, stretch") {
  // 1000x500 art into a 400x400 slot
  auto c = fit_placement(FitMode::cover, 1000, 500, 400, 400);
  CHECK(c.width == 800);
  CHECK(c.height == 400);
  CHECK(c.x == -200);
  CHECK(c.y == 0);
  auto n = fit_placement(FitMode::contain, 1000, 500, 400, 400);
  CHECK(n.width == 400);
  CHECK(n.height == 200);
  CHECK(n.x == 0);
  CHECK(n.y == 100);
  auto s = fit_placement(FitMode::stretch, 1000, 500, 400, 400);
  CHECK(s.width == 400);
  CHECK(s.height == 400);
  CHECK(s.x == 0);
  CHECK(s.y == 0);
  // tall art, wide slot
  auto t = fit_placement(FitMode::contain, 300, 900, 600, 300);
  CHECK(t.width == 100);
  CHECK(t.height == 300);
  CHECK(t.x == 250);
  // cover never leaves a gap: the fitting axis is exactly the slot
  auto r = fit_placement(FitMode::cover, 333, 777, 1000, 1001);
  CHECK(r.width == 1000.0);
  CHECK(r.x == 0.0);
  CHECK(r.height >= 1001);
  // positions stay fractional: 7x9 art into 10x10 covers 10 x 12.857, at y = -1.4286
  auto f = fit_placement(FitMode::cover, 7, 9, 10, 10);
  CHECK(f.height == doctest::Approx(90.0 / 7.0));
  CHECK(f.y == doctest::Approx((10.0 - 90.0 / 7.0) / 2.0));
}

TEST_CASE("fit_artwork: fractional edges are antialiased, cover crops symmetrically") {
  // 3x1 white art into 10x10 contain: rows 3.333 .. 6.667
  ImageF bar(3, 1);
  for (size_t i = 0; i < bar.px.size(); ++i) bar.px[i] = 1.0f;
  ImageF c = fit_artwork(bar, FitMode::contain, 10, 10, {0, 0, 0, 0});
  CHECK(c.at(5, 2)[3] == doctest::Approx(0.0f));
  CHECK(c.at(5, 3)[3] == doctest::Approx(2.0f / 3.0f).epsilon(0.001));
  CHECK(c.at(5, 4)[3] == doctest::Approx(1.0f));
  CHECK(c.at(5, 6)[3] == doctest::Approx(2.0f / 3.0f).epsilon(0.001));
  CHECK(c.at(5, 7)[3] == doctest::Approx(0.0f));
  CHECK(c.at(0, 5)[3] == doctest::Approx(1.0f));  // the fitting axis is fully covered edge to edge
  CHECK(c.at(9, 5)[3] == doctest::Approx(1.0f));
  // a horizontal ramp, cover-cropped into a square: the crop is centred, so the result is
  // antisymmetric about the middle (no half-pixel drift towards either side)
  ImageF ramp(41, 10);
  for (uint32_t y = 0; y < 10; ++y) {
    for (uint32_t x = 0; x < 41; ++x) {
      float* p = ramp.at(x, y);
      p[0] = p[1] = p[2] = float(x) / 40.0f;
      p[3] = 1.0f;
    }
  }
  ImageF sq = fit_artwork(ramp, FitMode::cover, 15, 15, {0, 0, 0, 1});
  for (uint32_t x = 0; x < 15; ++x) {
    CHECK(sq.at(x, 7)[0] + sq.at(14 - x, 7)[0] == doctest::Approx(1.0f).epsilon(0.002));
    CHECK(sq.at(x, 7)[3] == doctest::Approx(1.0f));
  }
}

TEST_CASE("fit_artwork output is always the slot size") {
  ImageF art(30, 10);
  for (size_t i = 0; i < art.px.size(); ++i) art.px[i] = 1.0f;
  for (FitMode m : {FitMode::cover, FitMode::contain, FitMode::stretch}) {
    ImageF out = fit_artwork(art, m, 64, 48, {0, 0, 0, 0});
    CHECK(out.width == 64);
    CHECK(out.height == 48);
  }
  // contain leaves the background visible above/below
  ImageF out = fit_artwork(art, FitMode::contain, 60, 60, {0.0f, 0.0f, 1.0f, 1.0f});
  CHECK(out.at(30, 0)[2] == doctest::Approx(1.0f));  // background blue
  CHECK(out.at(30, 0)[0] == doctest::Approx(0.0f));
  CHECK(out.at(30, 30)[0] == doctest::Approx(1.0f));  // artwork white
}

TEST_CASE("fit_artwork streams its source: rows in order, a few at a time, each read once") {
  // A source that records how it is read, over an image tall enough for many strips and blocks.
  struct Recorder final : RowSource {
    const ImageF& img;
    std::vector<std::pair<uint32_t, uint32_t>> reads;  // (first row, count)
    explicit Recorder(const ImageF& i) : img(i) {}
    uint32_t width() const override { return img.width; }
    uint32_t height() const override { return img.height; }
    void read_rows(uint32_t y, uint32_t count, float* out) override {
      reads.emplace_back(y, count);
      std::copy_n(img.at(0, y), size_t(count) * img.width * 4, out);
    }
  };
  ImageF art(300, 2000);
  for (uint32_t y = 0; y < art.height; ++y) {
    for (uint32_t x = 0; x < art.width; ++x) {
      float* p = art.at(x, y);
      p[0] = float(x) / 299.0f;
      p[1] = float(y) / 1999.0f;
      p[2] = float((x * 7 + y * 13) % 29) / 28.0f;
      p[3] = (x + y) % 5 == 0 ? 0.5f : 1.0f;
    }
  }
  for (FitMode mode : {FitMode::cover, FitMode::contain, FitMode::stretch}) {
    for (auto [w, h] : {std::pair<uint32_t, uint32_t>{120, 90}, {400, 3000}}) {  // shrink, enlarge
      Recorder rec(art);
      const ImageF streamed = fit_artwork(rec, mode, w, h, {0, 0, 0, 0});
      const ImageF in_memory = fit_artwork(art, mode, w, h, {0, 0, 0, 0});
      CHECK(streamed.px == in_memory.px);
      uint32_t next = 0;
      for (auto [y, count] : rec.reads) {
        CHECK(y >= next);     // never goes back
        CHECK(count <= 32);   // a strip at a time
        next = y + count;
      }
      CHECK(next <= art.height);
      // cover into a wide slot crops rows top and bottom: those are skipped, not read
      if (mode == FitMode::cover && w == 120) CHECK(rec.reads.front().first > 0);
    }
  }
}

TEST_CASE("resize keeps flat colour and doesn't darken transparent edges") {
  ImageF img(40, 40);
  for (uint32_t y = 0; y < 40; ++y) {
    for (uint32_t x = 0; x < 40; ++x) {
      float* p = img.at(x, y);
      p[0] = 0.2f;
      p[1] = 0.6f;
      p[2] = 0.9f;
      p[3] = x < 20 ? 1.0f : 0.0f;  // right half transparent (its colour must not leak)
      if (x >= 20) p[0] = p[1] = p[2] = 0.0f;
    }
  }
  ImageF small = resize(img, 13, 13);
  for (uint32_t x = 0; x < 13; ++x) {
    const float* p = small.at(x, 6);
    if (p[3] > 0.05f) {
      CHECK(p[0] == doctest::Approx(0.2f).epsilon(0.02));
      CHECK(p[1] == doctest::Approx(0.6f).epsilon(0.02));
      CHECK(p[2] == doctest::Approx(0.9f).epsilon(0.02));
    }
  }
  ImageF big = resize(img, 97, 97);
  CHECK(big.at(10, 50)[3] == doctest::Approx(1.0f).epsilon(0.01));
  CHECK(big.at(90, 50)[3] == doctest::Approx(0.0f).epsilon(0.01));
}

TEST_CASE("composite: normal at 50% opacity over an opaque backdrop") {
  std::vector<Warning> w;
  std::vector<Node> stack{layer(solid(0, 0, 4, 4, 0, 0, 1, 1)), layer(solid(0, 0, 4, 4, 1, 0, 0, 1), BlendMode::normal, 0.5f)};
  Canvas c = composite(4, 4, stack, w);
  CHECK(at(c, 1, 1)[0] == doctest::Approx(0.5f));
  CHECK(at(c, 1, 1)[2] == doctest::Approx(0.5f));
  CHECK(at(c, 1, 1)[3] == doctest::Approx(1.0f));
  CHECK(w.empty());
}

TEST_CASE("collect_blend_warnings: visible unsupported modes only, once each") {
  Node shown = layer(solid(0, 0, 2, 2, 1, 0, 0, 1), BlendMode::dissolve);
  shown.path = "Speckle";
  Node hidden = shown;
  hidden.path = "Hidden speckle";
  hidden.visible = false;
  Node inner = shown;
  inner.path = "Group/Inner speckle";
  Node group;
  group.kind = Node::Kind::group;
  group.path = "Group";
  group.blend = BlendMode::pass_through;
  group.children = {inner, layer(solid(0, 0, 2, 2, 0, 0, 1, 1), BlendMode::multiply)};
  std::vector<Warning> w{{"blend_mode_unsupported", "Speckle", "already reported"}};
  collect_blend_warnings({shown, hidden, group}, w);
  REQUIRE(w.size() == 2);
  CHECK(w[1].code == "blend_mode_unsupported");
  CHECK(w[1].layer_path == "Group/Inner speckle");
}

TEST_CASE("composite: source-over of two half-transparent layers") {
  std::vector<Warning> w;
  std::vector<Node> stack{layer(solid(0, 0, 2, 2, 1, 1, 1, 0.5f)), layer(solid(0, 0, 2, 2, 0, 0, 0, 0.5f))};
  Canvas c = composite(2, 2, stack, w);
  CHECK(at(c, 0, 0)[3] == doctest::Approx(0.75f));
  CHECK(at(c, 0, 0)[0] == doctest::Approx(1.0f / 3.0f));  // (0.25 white) / 0.75
}

TEST_CASE("composite: multiply over white keeps the layer colour, over nothing it's normal") {
  std::vector<Warning> w;
  std::vector<Node> stack{layer(solid(0, 0, 2, 1, 1, 1, 1, 1)), layer(solid(0, 0, 4, 1, 0.5f, 0.2f, 0.8f, 1), BlendMode::multiply)};
  Canvas c = composite(4, 1, stack, w);
  CHECK(at(c, 0, 0)[0] == doctest::Approx(0.5f));
  CHECK(at(c, 0, 0)[1] == doctest::Approx(0.2f));
  CHECK(at(c, 3, 0)[0] == doctest::Approx(0.5f));  // no backdrop
  CHECK(at(c, 3, 0)[3] == doctest::Approx(1.0f));
}

TEST_CASE("composite: layers off the canvas are clipped to it") {
  std::vector<Warning> w;
  std::vector<Node> stack{layer(solid(-3, -3, 5, 5, 1, 0, 0, 1))};
  Canvas c = composite(4, 4, stack, w);
  CHECK(at(c, 1, 1)[3] == doctest::Approx(1.0f));
  CHECK(at(c, 2, 2)[3] == doctest::Approx(0.0f));
}

TEST_CASE("composite: layer mask with default colour and density") {
  std::vector<Warning> w;
  Node n = layer(solid(0, 0, 4, 1, 1, 0, 0, 1));
  n.mask = [] {
    MaskPixels m;
    m.x = 0;
    m.y = 0;
    m.width = 2;
    m.height = 1;
    m.value = {0.0f, 1.0f};
    m.outside = 0.0f;
    return std::optional<MaskPixels>(m);
  };
  Canvas c = composite(4, 1, {n}, w);
  CHECK(at(c, 0, 0)[3] == doctest::Approx(0.0f));
  CHECK(at(c, 1, 0)[3] == doctest::Approx(1.0f));
  CHECK(at(c, 2, 0)[3] == doctest::Approx(0.0f));  // outside the mask rectangle: default colour
}

TEST_CASE("composite: clipped layer is limited to the base's shape and blends with it") {
  std::vector<Warning> w;
  Node base = layer(solid(1, 0, 2, 1, 1, 1, 1, 1));               // white at x = 1..2
  Node clip = layer(solid(0, 0, 4, 1, 0.5f, 0.5f, 0.5f, 1), BlendMode::multiply);
  clip.clipped = true;
  Canvas c = composite(4, 1, {base, clip}, w);
  CHECK(at(c, 0, 0)[3] == doctest::Approx(0.0f));
  CHECK(at(c, 1, 0)[0] == doctest::Approx(0.5f));
  CHECK(at(c, 1, 0)[3] == doctest::Approx(1.0f));
  CHECK(at(c, 3, 0)[3] == doctest::Approx(0.0f));
}

TEST_CASE("composite: clipping keeps a soft base's alpha (source-atop)") {
  std::vector<Warning> w;
  Node base = layer(solid(0, 0, 1, 1, 1, 1, 1, 0.5f));
  Node clip = layer(solid(0, 0, 1, 1, 1, 0, 0, 1));
  clip.clipped = true;
  Canvas c = composite(1, 1, {base, clip}, w);
  CHECK(at(c, 0, 0)[3] == doctest::Approx(0.5f));
  CHECK(at(c, 0, 0)[0] == doctest::Approx(1.0f));
  CHECK(at(c, 0, 0)[1] == doctest::Approx(0.0f));
}

TEST_CASE("composite: a hidden base hides its clipped layers") {
  std::vector<Warning> w;
  Node base = layer(solid(0, 0, 1, 1, 1, 1, 1, 1));
  base.visible = false;
  Node clip = layer(solid(0, 0, 1, 1, 1, 0, 0, 1));
  clip.clipped = true;
  Canvas c = composite(1, 1, {base, clip}, w);
  CHECK(at(c, 0, 0)[3] == doctest::Approx(0.0f));
}

TEST_CASE("composite: base opacity applies to the whole clip group") {
  std::vector<Warning> w;
  Node base = layer(solid(0, 0, 1, 1, 1, 1, 1, 1), BlendMode::normal, 0.5f);
  Node clip = layer(solid(0, 0, 1, 1, 0, 0, 0, 1));
  clip.clipped = true;
  Canvas c = composite(1, 1, {base, clip}, w);
  CHECK(at(c, 0, 0)[3] == doctest::Approx(0.5f));
  CHECK(at(c, 0, 0)[0] == doctest::Approx(0.0f));
}

TEST_CASE("composite: pass-through group with opacity mixes with the backdrop") {
  std::vector<Warning> w;
  Node g;
  g.kind = Node::Kind::group;
  g.blend = BlendMode::pass_through;
  g.opacity = 0.5f;
  g.children = {layer(solid(0, 0, 1, 1, 1, 0, 0, 1))};
  Canvas c = composite(1, 1, {layer(solid(0, 0, 1, 1, 0, 0, 1, 1)), g}, w);
  CHECK(at(c, 0, 0)[0] == doctest::Approx(0.5f));
  CHECK(at(c, 0, 0)[2] == doctest::Approx(0.5f));
}

TEST_CASE("composite: isolated group blends its result as one layer") {
  std::vector<Warning> w;
  Node g;
  g.kind = Node::Kind::group;
  g.blend = BlendMode::multiply;
  g.children = {layer(solid(0, 0, 1, 1, 0.5f, 0.5f, 0.5f, 1)), layer(solid(0, 0, 1, 1, 1, 1, 1, 1), BlendMode::multiply)};
  // Inside the group: white multiply gray = gray. Then gray multiply red backdrop.
  Canvas c = composite(1, 1, {layer(solid(0, 0, 1, 1, 1, 0, 0, 1)), g}, w);
  CHECK(at(c, 0, 0)[0] == doctest::Approx(0.5f));
  CHECK(at(c, 0, 0)[1] == doctest::Approx(0.0f));
}

TEST_CASE("composite: unsupported blend mode warns and draws as normal") {
  std::vector<Warning> w;
  Node n = layer(solid(0, 0, 1, 1, 1, 0, 0, 1), BlendMode::dissolve);
  n.path = "Fx/Dissolve";
  Canvas c = composite(1, 1, {layer(solid(0, 0, 1, 1, 0, 0, 1, 1)), n}, w);
  REQUIRE(w.size() == 1);
  CHECK(w[0].code == "blend_mode_unsupported");
  CHECK(w[0].layer_path == "Fx/Dissolve");
  CHECK(at(c, 0, 0)[0] == doctest::Approx(1.0f));
}

TEST_CASE("to_rgba8 rounds and converts linear to sRGB") {
  Canvas c{2, 1, {0.5f, 0.0f, 1.0f, 1.0f, 0.2140f, 0.2140f, 0.2140f, 0.5f}};
  auto out = to_rgba8(c, false);
  CHECK(int(out[0]) == 128);
  CHECK(int(out[2]) == 255);
  auto srgb = to_rgba8(c, true);
  CHECK(int(srgb[4]) == doctest::Approx(128).epsilon(0.01));  // linear 0.214 ~ sRGB 0.5
  CHECK(int(srgb[7]) == 128);  // alpha isn't converted
}

TEST_CASE("warp: an unscaled placement on whole pixels copies the content exactly") {
  ImageF content(4, 3);
  for (uint32_t y = 0; y < 3; ++y) {
    for (uint32_t x = 0; x < 4; ++x) {
      float* p = content.at(x, y);
      p[0] = x / 3.0f, p[1] = y / 2.0f, p[2] = 0.25f, p[3] = 1.0f;
    }
  }
  const LayerPixels out = render_warp(content, rect_mesh(10, 20, 14, 23), 100, 100, false);
  REQUIRE(out.x == 10);
  REQUIRE(out.y == 20);
  REQUIRE(out.width == 4);
  REQUIRE(out.height == 3);
  for (uint32_t y = 0; y < 3; ++y) {
    for (uint32_t x = 0; x < 4; ++x) {
      const float* o = px_at(out, 10 + int32_t(x), 20 + int32_t(y));
      const float* c = content.at(x, y);
      for (int k = 0; k < 4; ++k) CHECK(o[k] == doctest::Approx(c[k]).epsilon(1e-5));
    }
  }
}

TEST_CASE("warp: edges on half pixels are antialiased by coverage") {
  ImageF content(4, 4);
  for (size_t i = 0; i < content.px.size(); i += 4) content.px[i] = 1.0f, content.px[i + 3] = 1.0f;
  const LayerPixels out = render_warp(content, rect_mesh(10.5, 20, 14.5, 24), 100, 100, false);
  REQUIRE(out.x == 10);
  REQUIRE(out.width == 5);
  CHECK(px_at(out, 10, 22)[3] == doctest::Approx(0.5f));
  CHECK(px_at(out, 12, 22)[3] == doctest::Approx(1.0f));
  CHECK(px_at(out, 14, 22)[3] == doctest::Approx(0.5f));
  CHECK(px_at(out, 10, 22)[0] == doctest::Approx(1.0f));  // straight colour stays red
}

TEST_CASE("warp: transparent content never bleeds its colour (enlarging and shrinking)") {
  // Opaque red square inside a transparent border whose colour is green.
  ImageF content(64, 64);
  for (uint32_t y = 0; y < 64; ++y) {
    for (uint32_t x = 0; x < 64; ++x) {
      float* p = content.at(x, y);
      const bool inside = x >= 16 && x < 48 && y >= 16 && y < 48;
      p[0] = inside ? 1.0f : 0.0f;
      p[1] = inside ? 0.0f : 1.0f;
      p[3] = inside ? 1.0f : 0.0f;
    }
  }
  for (const double size : {200.0, 37.0, 9.0}) {  // enlarge, shrink (bicubic), shrink a lot
    CAPTURE(size);
    const LayerPixels out = render_warp(content, rect_mesh(3.25, 5.75, 3.25 + size, 5.75 + size * 0.8), 300, 300, false);
    REQUIRE(!out.rgba.empty());
    float max_alpha = 0.0f;
    for (size_t i = 0; i < out.rgba.size(); i += 4) {
      max_alpha = std::max(max_alpha, out.rgba[i + 3]);
      if (out.rgba[i + 3] > 0.01f) {
        CHECK(out.rgba[i + 1] < 0.02f);  // no green
        CHECK(out.rgba[i] > 0.98f);      // still red: no dark fringe
      }
    }
    CHECK(max_alpha > 0.9f);
  }
}

TEST_CASE("warp: heavy shrinking doesn't alias") {
  ImageF content(256, 256);  // 1-pixel checkerboard
  for (uint32_t y = 0; y < 256; ++y) {
    for (uint32_t x = 0; x < 256; ++x) {
      float* p = content.at(x, y);
      p[0] = p[1] = p[2] = float((x + y) % 2);
      p[3] = 1.0f;
    }
  }
  // Perspective-ish quad, ~10x smaller: neither the bicubic pre-shrink nor the mip levels may let
  // the checkerboard through as moire.
  const LayerPixels out = render_warp(content, WarpMesh{2, 2, {0, 0, 30, 2, 0, 24, 26, 22}}, 64, 64, false);
  REQUIRE(!out.rgba.empty());
  for (int32_t y = 4; y < 18; ++y) {
    for (int32_t x = 4; x < 22; ++x) {
      const float* p = px_at(out, x, y);
      REQUIRE(p[3] == doctest::Approx(1.0f));
      CHECK(p[0] == doctest::Approx(0.5f).epsilon(0.1));
    }
  }
}

TEST_CASE("warp: off-canvas and broken meshes") {
  ImageF content(8, 8);
  for (size_t i = 0; i < content.px.size(); i += 4) content.px[i + 3] = 1.0f;
  CHECK(render_warp(content, rect_mesh(200, 200, 260, 260), 100, 100, false).rgba.empty());
  const double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK(render_warp(content, rect_mesh(0, 0, nan, 10), 100, 100, false).rgba.empty());
  CHECK(render_warp(content, WarpMesh{1, 2, {0, 0, 0, 10}}, 100, 100, false).rgba.empty());
  CHECK(render_warp(ImageF(), rect_mesh(0, 0, 10, 10), 100, 100, false).rgba.empty());
  // Partly off canvas: clipped to it.
  const LayerPixels clipped = render_warp(content, rect_mesh(-20, 90, 20, 130), 100, 100, false);
  CHECK(clipped.x == 0);
  CHECK(clipped.y == 90);
  CHECK(clipped.width == 20);
  CHECK(clipped.height == 10);
}

TEST_CASE("warp: linear documents get linear-light colour") {
  ImageF content(4, 4);
  for (size_t i = 0; i < content.px.size(); i += 4) {
    content.px[i] = content.px[i + 1] = content.px[i + 2] = 0.5f;
    content.px[i + 3] = 1.0f;
  }
  const LayerPixels out = render_warp(content, rect_mesh(0, 0, 4, 4), 10, 10, true);
  CHECK(px_at(out, 1, 1)[0] == doctest::Approx(0.2140f).epsilon(0.001));
}

TEST_CASE("parallel_claim visits every index once and rethrows a worker's exception") {
  std::vector<int> seen(1000, 0);
  parallel_claim(seen.size(), [&](auto& claim) {
    size_t i;
    while (claim(i)) ++seen[i];
  });
  for (int v : seen) CHECK(v == 1);
  CHECK_THROWS_AS(parallel_claim(100,
                                 [&](auto& claim) {
                                   size_t i;
                                   while (claim(i)) {
                                     if (i == 42) throw std::runtime_error("boom");
                                   }
                                 }),
                  std::runtime_error);
}

TEST_CASE("describe() classifies exceptions for JS: PsdError keeps its code, out of memory is too_large") {
  auto capture = [](auto thrower) {
    try {
      thrower();
    } catch (...) {
      return describe(std::current_exception());
    }
    return describe(nullptr);
  };

  auto e = capture([] { throw PsdError(ErrorCode::smart_object_linked, "linked", "Group/@design"); });
  CHECK(e.code == "smart_object_linked");
  CHECK(e.message == "linked");
  CHECK(e.layer_path == "Group/@design");

  e = capture([] { throw std::bad_alloc(); });
  CHECK(e.code == "too_large");
  CHECK(e.layer_path.empty());

  e = capture([] { throw std::length_error("vector"); });  // a std::exception that isn't bad_alloc
  CHECK(e.code == "internal");
  CHECK(e.message == "vector");

  e = capture([] { throw std::runtime_error(""); });
  CHECK(e.code == "internal");
  CHECK(!e.message.empty());

  e = capture([] { throw 42; });  // not a std::exception at all
  CHECK(e.code == "internal");

  CHECK(describe(nullptr).code == "internal");

  // Every code has its JS spelling.
  for (int c = 0; c <= int(ErrorCode::internal); ++c) CHECK(std::string(to_string(ErrorCode(c))).size() > 0);
  CHECK(std::string(to_string(ErrorCode::too_large)) == "too_large");
}
