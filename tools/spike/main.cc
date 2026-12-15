// Step 1 spike: exercise PhotoshopAPI directly, with no Node and no psd_core.
//
//   psd_cli layers  <file.psd>
//       Print the header and every layer: path, type, blend mode, opacity, fill, visibility,
//       clipping, bounds, mask, and smart-object details.
//
//   psd_cli replace <file.psd> <image> <out.png> [layer]
//       Replace the smart object named `layer` (default: the first layer named "@design" or
//       starting with "@design:") with <image> and write that layer's rendered pixels to <out.png>.
//
//   psd_cli extract <file.psd> <layer> <out.png> [--original]
//       Write a layer's pixels (or, with --original, a smart object's original content) to PNG.
//
//   --canvas (any command that writes a layer): place the layer on a transparent canvas the size
//   of the document, at its position, instead of writing it cropped to its bounds.
//
// PNGs are written as 8-bit RGBA via OpenImageIO, which PhotoshopAPI already links.

#include "PhotoshopAPI.h"
// PhotoshopAPI.h does not pull these in.
#include "LayeredFile/LayerTypes/AdjustmentLayer.h"
#include "LayeredFile/LayerTypes/SectionDividerLayer.h"
#include "LayeredFile/LayerTypes/ShapeLayer.h"
#include "LayeredFile/LayerTypes/TextLayer/TextLayer.h"

#include <OpenImageIO/imageio.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace NAMESPACE_PSAPI;

namespace {

struct Header {
  uint16_t version = 0;
  uint16_t channels = 0;
  uint32_t height = 0;
  uint32_t width = 0;
  uint16_t depth = 0;
  uint16_t mode = 0;
};

uint16_t be16(const unsigned char* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
uint32_t be32(const unsigned char* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

Header read_header(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) throw std::runtime_error("cannot open " + path);
  unsigned char b[26];
  if (!f.read(reinterpret_cast<char*>(b), 26)) throw std::runtime_error("file too short");
  if (std::string(reinterpret_cast<char*>(b), 4) != "8BPS") throw std::runtime_error("not a PSD/PSB");
  Header h;
  h.version = be16(b + 4);
  h.channels = be16(b + 12);
  h.height = be32(b + 14);
  h.width = be32(b + 18);
  h.depth = be16(b + 22);
  h.mode = be16(b + 24);
  return h;
}

const char* blend_name(Enum::BlendMode m) {
  switch (m) {
    case Enum::BlendMode::Passthrough: return "passthrough";
    case Enum::BlendMode::Normal: return "normal";
    case Enum::BlendMode::Dissolve: return "dissolve";
    case Enum::BlendMode::Darken: return "darken";
    case Enum::BlendMode::Multiply: return "multiply";
    case Enum::BlendMode::ColorBurn: return "color_burn";
    case Enum::BlendMode::LinearBurn: return "linear_burn";
    case Enum::BlendMode::DarkerColor: return "darker_color";
    case Enum::BlendMode::Lighten: return "lighten";
    case Enum::BlendMode::Screen: return "screen";
    case Enum::BlendMode::ColorDodge: return "color_dodge";
    case Enum::BlendMode::LinearDodge: return "linear_dodge";
    case Enum::BlendMode::LighterColor: return "lighter_color";
    case Enum::BlendMode::Overlay: return "overlay";
    case Enum::BlendMode::SoftLight: return "soft_light";
    case Enum::BlendMode::HardLight: return "hard_light";
    case Enum::BlendMode::VividLight: return "vivid_light";
    case Enum::BlendMode::LinearLight: return "linear_light";
    case Enum::BlendMode::PinLight: return "pin_light";
    case Enum::BlendMode::HardMix: return "hard_mix";
    case Enum::BlendMode::Difference: return "difference";
    case Enum::BlendMode::Exclusion: return "exclusion";
    case Enum::BlendMode::Subtract: return "subtract";
    case Enum::BlendMode::Divide: return "divide";
    case Enum::BlendMode::Hue: return "hue";
    case Enum::BlendMode::Saturation: return "saturation";
    case Enum::BlendMode::Color: return "color";
    case Enum::BlendMode::Luminosity: return "luminosity";
  }
  return "?";
}

template <typename T>
const char* type_name(const std::shared_ptr<Layer<T>>& l) {
  if (std::dynamic_pointer_cast<GroupLayer<T>>(l)) return "group";
  if (std::dynamic_pointer_cast<SmartObjectLayer<T>>(l)) return "smart_object";
  if (std::dynamic_pointer_cast<ImageLayer<T>>(l)) return "image";
  if (std::dynamic_pointer_cast<TextLayer<T>>(l)) return "text";
  if (std::dynamic_pointer_cast<ShapeLayer<T>>(l)) return "shape";
  if (std::dynamic_pointer_cast<AdjustmentLayer<T>>(l)) return "adjustment";
  if (std::dynamic_pointer_cast<SectionDividerLayer<T>>(l)) return "section_divider";
  return "other";
}

// Visit every layer depth-first, top of the panel first, with its slash-joined path.
template <typename T>
void walk(const std::vector<std::shared_ptr<Layer<T>>>& layers, const std::string& prefix, int depth,
          const std::function<void(const std::shared_ptr<Layer<T>>&, const std::string&, int)>& fn) {
  for (const auto& l : layers) {
    const std::string path = prefix.empty() ? l->name() : prefix + "/" + l->name();
    fn(l, path, depth);
    if (auto g = std::dynamic_pointer_cast<GroupLayer<T>>(l)) walk<T>(g->layers(), path, depth + 1, fn);
  }
}

bool is_design_name(const std::string& n) { return n == "@design" || n.rfind("@design:", 0) == 0; }

// Write planar channels {0:R,1:G,2:B,-1:A} of size w*h to an 8-bit RGBA PNG.
template <typename T>
void write_png(const std::string& out, const std::unordered_map<int, std::vector<T>>& ch, size_t w, size_t h) {
  if (w == 0 || h == 0) throw std::runtime_error("layer has no pixels");
  const size_t n = w * h;
  std::vector<T> rgba(n * 4);
  const T maxv = std::is_floating_point_v<T> ? T(1) : std::numeric_limits<T>::max();
  for (int c = 0; c < 4; ++c) {
    const int key = c == 3 ? -1 : c;
    auto it = ch.find(key);
    for (size_t i = 0; i < n; ++i) {
      T v = (it != ch.end() && it->second.size() == n) ? it->second[i] : (c == 3 ? maxv : T(0));
      rgba[i * 4 + c] = v;
    }
  }
  constexpr auto td = std::is_same_v<T, uint8_t>    ? OIIO::TypeDesc::UINT8
                      : std::is_same_v<T, uint16_t> ? OIIO::TypeDesc::UINT16
                                                    : OIIO::TypeDesc::FLOAT;
  auto o = OIIO::ImageOutput::create(out);
  if (!o) throw std::runtime_error("cannot create " + out);
  OIIO::ImageSpec spec(static_cast<int>(w), static_cast<int>(h), 4, OIIO::TypeDesc::UINT8);
  spec.alpha_channel = 3;
  if (!o->open(out, spec)) throw std::runtime_error(o->geterror());
  if (!o->write_image(td, rgba.data())) throw std::runtime_error(o->geterror());
  o->close();
}

// --canvas: place the layer on a transparent document-sized canvas instead of writing it cropped.
struct CanvasOpt {
  bool on = false;
  size_t w = 0, h = 0;
} g_canvas;

template <typename T>
void write_layer_png(const std::string& out, const std::unordered_map<int, std::vector<T>>& ch, size_t w, size_t h,
                     float left, float top) {
  if (!g_canvas.on) return write_png<T>(out, ch, w, h);
  const long ox = std::lround(left), oy = std::lround(top);
  std::unordered_map<int, std::vector<T>> doc;
  for (int key : {0, 1, 2, -1}) {
    auto& dst = doc[key];
    dst.assign(g_canvas.w * g_canvas.h, T(0));
    auto it = ch.find(key);
    if (it == ch.end() || it->second.size() != w * h) continue;
    for (size_t y = 0; y < h; ++y) {
      const long dy = oy + long(y);
      if (dy < 0 || dy >= long(g_canvas.h)) continue;
      for (size_t x = 0; x < w; ++x) {
        const long dx = ox + long(x);
        if (dx < 0 || dx >= long(g_canvas.w)) continue;
        dst[size_t(dy) * g_canvas.w + size_t(dx)] = it->second[y * w + x];
      }
    }
  }
  write_png<T>(out, doc, g_canvas.w, g_canvas.h);
}

double ms_since(std::chrono::steady_clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

template <typename T>
int cmd_layers(const std::string& path) {
  auto t0 = std::chrono::steady_clock::now();
  auto file = LayeredFile<T>::read(path);
  std::printf("load: %.1f ms\n", ms_since(t0));
  std::printf("document: %llux%llu  layers(top level)=%zu\n", (unsigned long long)file.width(),
              (unsigned long long)file.height(), file.layers().size());
  walk<T>(file.layers(), "", 0, [&](const std::shared_ptr<Layer<T>>& l, const std::string& p, int d) {
    std::printf("%*s- %-40s %-13s blend=%-12s op=%3.0f%% fill=%3.0f%% %s%s bounds=[%.1f,%.1f %ux%u]",
                d * 2, "", p.c_str(), type_name<T>(l), blend_name(l->blendmode()), l->opacity() * 100.0,
                l->fill() * 100.0, l->visible() ? "visible" : "HIDDEN ", l->clipping_mask() ? " CLIPPED" : "",
                l->top_left_x(), l->top_left_y(), l->width(), l->height());
    if (l->has_mask()) {
      auto bb = l->mask_bbox();
      std::printf(" mask=[%.0f,%.0f %.0fx%.0f%s default=%d]", bb.minimum.x, bb.minimum.y, bb.width(), bb.height(),
                  l->mask_disabled() ? " DISABLED" : "", (int)l->mask_default_color());
    }
    if (auto so = std::dynamic_pointer_cast<SmartObjectLayer<T>>(l)) {
      std::printf(" so{file=%s original=%zux%zu external=%d}", so->filename().c_str(), so->original_width(),
                  so->original_height(), (int)so->linked_externally());
    }
    std::printf("\n");
  });
  return 0;
}

template <typename T>
std::shared_ptr<SmartObjectLayer<T>> find_smart_object(LayeredFile<T>& file, const std::string& wanted) {
  std::shared_ptr<SmartObjectLayer<T>> found;
  walk<T>(file.layers(), "", 0, [&](const std::shared_ptr<Layer<T>>& l, const std::string& p, int) {
    if (found) return;
    auto so = std::dynamic_pointer_cast<SmartObjectLayer<T>>(l);
    if (!so) return;
    if (wanted.empty() ? is_design_name(l->name()) : (l->name() == wanted || p == wanted)) found = so;
  });
  if (!found) throw std::runtime_error("smart object not found: " + (wanted.empty() ? std::string("@design") : wanted));
  return found;
}

template <typename T>
int cmd_replace(const std::string& path, const std::string& image, const std::string& out, const std::string& wanted) {
  auto t0 = std::chrono::steady_clock::now();
  auto file = LayeredFile<T>::read(path);
  std::printf("load: %.1f ms\n", ms_since(t0));
  g_canvas.w = file.width();
  g_canvas.h = file.height();
  auto so = find_smart_object<T>(file, wanted);
  std::printf("before: '%s' bounds=[%.1f,%.1f %ux%u] original=%zux%zu\n", so->name().c_str(), so->top_left_x(),
              so->top_left_y(), so->width(), so->height(), so->original_width(), so->original_height());
  t0 = std::chrono::steady_clock::now();
  so->replace(image);
  std::printf("replace: %.1f ms\n", ms_since(t0));
  std::printf("after:  '%s' bounds=[%.1f,%.1f %ux%u] original=%zux%zu\n", so->name().c_str(), so->top_left_x(),
              so->top_left_y(), so->width(), so->height(), so->original_width(), so->original_height());
  t0 = std::chrono::steady_clock::now();
  auto data = so->get_image_data();
  std::printf("render layer: %.1f ms\n", ms_since(t0));
  write_layer_png<T>(out, data, so->width(), so->height(), so->top_left_x(), so->top_left_y());
  std::printf("wrote %s\n", out.c_str());
  return 0;
}

template <typename T>
int cmd_extract(const std::string& path, const std::string& wanted, const std::string& out, bool original) {
  auto file = LayeredFile<T>::read(path);
  g_canvas.w = file.width();
  g_canvas.h = file.height();
  if (original) {
    auto so = find_smart_object<T>(file, wanted);
    write_png<T>(out, so->get_original_image_data(), so->original_width(), so->original_height());
  } else {
    std::shared_ptr<Layer<T>> found;
    walk<T>(file.layers(), "", 0, [&](const std::shared_ptr<Layer<T>>& l, const std::string& p, int) {
      if (!found && (l->name() == wanted || p == wanted)) found = l;
    });
    if (!found) throw std::runtime_error("layer not found: " + wanted);
    if (auto so = std::dynamic_pointer_cast<SmartObjectLayer<T>>(found)) {
      write_layer_png<T>(out, so->get_image_data(), so->width(), so->height(), so->top_left_x(), so->top_left_y());
    } else if (auto il = std::dynamic_pointer_cast<ImageLayer<T>>(found)) {
      write_layer_png<T>(out, il->get_image_data(), il->width(), il->height(), il->top_left_x(), il->top_left_y());
    } else {
      throw std::runtime_error("layer has no accessible pixels: " + wanted);
    }
  }
  std::printf("wrote %s\n", out.c_str());
  return 0;
}

template <typename T>
int dispatch(int argc, char** argv) {
  const std::string cmd = argv[1];
  if (cmd == "layers") return cmd_layers<T>(argv[2]);
  if (cmd == "replace" && argc >= 5) return cmd_replace<T>(argv[2], argv[3], argv[4], argc >= 6 ? argv[5] : "");
  if (cmd == "extract" && argc >= 5)
    return cmd_extract<T>(argv[2], argv[3], argv[4], argc >= 6 && std::string(argv[5]) == "--original");
  std::fprintf(stderr, "bad arguments\n");
  return 2;
}

}  // namespace

int main(int argc, char** argv) {
  {
    int w = 1;
    for (int r = 1; r < argc; ++r) {
      if (std::string(argv[r]) == "--canvas") g_canvas.on = true;
      else argv[w++] = argv[r];
    }
    argc = w;
  }
  if (argc < 3) {
    std::fprintf(stderr,
                 "usage:\n  psd_cli layers <file>\n  psd_cli replace <file> <image> <out.png> [layer]\n"
                 "  psd_cli extract <file> <layer> <out.png> [--original]\n");
    return 2;
  }
  try {
    const Header h = read_header(argv[2]);
    std::printf("header: v%u %ux%u depth=%u mode=%u channels=%u\n", h.version, h.width, h.height, h.depth, h.mode,
                h.channels);
    switch (h.depth) {
      case 8: return dispatch<bpp8_t>(argc, argv);
      case 16: return dispatch<bpp16_t>(argc, argv);
      case 32: return dispatch<bpp32_t>(argc, argv);
      default: std::fprintf(stderr, "unsupported depth %u\n", h.depth); return 1;
    }
  } catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
  }
}
