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
//   psd_cli inspect <file.psd>
//       psdnative::inspect(): size, bit depth, slots, warnings.
//
//   psd_cli render <file.psd> <art.png|-> <out.png> [--slot name] [--fit cover|contain|stretch]
//                  [--bg r,g,b,a] [--hide layer/path]...
//       psdnative::render(): replace the slot (default "default") with the artwork, or nothing
//       with "-", composite, write 8-bit RGBA PNG.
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

#include "errors.h"
#include "image_io.h"
#include "pipeline.h"
#include "psd_document.h"
#include "composite.h"
#include "blend.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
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

void print_warnings(const std::vector<psdnative::Warning>& ws) {
  for (const auto& w : ws) std::printf("warning: %s  %s  %s\n", w.code.c_str(), w.layer_path.c_str(), w.message.c_str());
}

void print_tree(const std::vector<psdnative::Node>& nodes, int depth) {
  // top of the stack first, like the Layers panel
  for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
    const auto& n = *it;
    std::string extra;
    if (n.kind == psdnative::Node::Kind::pixels && n.pixels && n.visible) {
      const auto px = n.pixels();
      size_t opaque = 0;
      for (size_t i = 3; i < px.rgba.size(); i += 4) opaque += px.rgba[i] > 0.0f;
      char b[160];
      std::snprintf(b, sizeof b, " px=[%d,%d %ux%u nonzero-alpha=%zu]", px.x, px.y, px.width, px.height, opaque);
      extra += b;
      if (!px.rgba.empty()) {
        std::snprintf(b, sizeof b, " first=(%.3f %.3f %.3f %.3f)", px.rgba[0], px.rgba[1], px.rgba[2], px.rgba[3]);
        extra += b;
      }
    }
    if (n.mask) {
      if (auto m = n.mask()) {
        char b[120];
        std::snprintf(b, sizeof b, " mask=[%d,%d %ux%u outside=%.2f]", m->x, m->y, m->width, m->height, m->outside);
        extra += b;
      }
    }
    std::printf("%*s%s %-28s %s blend=%s op=%.2f fill=%.2f%s%s%s\n", depth * 2, "",
                n.kind == psdnative::Node::Kind::group ? "[G]" : "[L]", n.path.c_str(), n.visible ? "vis" : "HID",
                std::string(psdnative::blend_mode_name(n.blend)).c_str(), n.opacity, n.fill, n.clipped ? " CLIP" : "",
                n.blend_clipped_as_group ? "" : " clbl=0", extra.c_str());
    if (n.kind == psdnative::Node::Kind::group) print_tree(n.children, depth + 1);
  }
}

// Writes each pixel node's own pixels (straight RGBA, 8-bit, its own bounds) to dir/<n>.png and
// lists them in dir/index.txt as "<n> <x> <y> <path>".
void dump_nodes(const std::vector<psdnative::Node>& nodes, const std::string& dir, int& counter, std::FILE* index) {
  for (const auto& n : nodes) {
    if (n.kind == psdnative::Node::Kind::group) {
      dump_nodes(n.children, dir, counter, index);
      continue;
    }
    if (!n.pixels) continue;
    const auto px = n.pixels();
    if (px.width == 0 || px.height == 0 || px.rgba.empty()) continue;
    std::vector<uint8_t> rgba(px.rgba.size());
    for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = uint8_t(std::lround(std::clamp(px.rgba[i], 0.0f, 1.0f) * 255.0f));
    const int id = counter++;
    psdnative::write_png_rgba8(dir + "/" + std::to_string(id) + ".png", rgba.data(), px.width, px.height);
    std::fprintf(index, "%d %d %d %s\n", id, px.x, px.y, n.path.c_str());
  }
}

// tree <file> [--self-replace] [--dump <dir>]
int cmd_tree(int argc, char** argv) {
  auto doc = psdnative::PsdDocument::open(argv[2], psdnative::Limits{});
  std::string dump;
  for (int i = 3; i < argc; ++i) {
    const std::string k = argv[i];
    if (k == "--self-replace") doc->rerender_smart_objects();
    else if (k == "--dump" && i + 1 < argc) dump = argv[++i];
    else throw std::runtime_error("unknown option " + k);
  }
  std::vector<psdnative::Warning> warnings;
  const auto tree = doc->composite_tree({}, warnings);
  if (!dump.empty()) {
    std::filesystem::create_directories(dump);
    std::FILE* index = std::fopen((dump + "/index.txt").c_str(), "w");
    if (!index) throw std::runtime_error("can't write " + dump + "/index.txt");
    int counter = 0;
    dump_nodes(tree, dump, counter, index);
    std::fclose(index);
    std::printf("dumped %d layers to %s\n", counter, dump.c_str());
    return 0;
  }
  print_tree(tree, 0);
  print_warnings(warnings);
  return 0;
}

int cmd_inspect(const std::string& path) {
  const auto r = psdnative::inspect(path, {});
  std::printf("size: %ux%u  bitDepth: %d\n", r.width, r.height, r.bit_depth);
  for (const auto& s : r.slots) {
    std::printf("slot: %-12s %ux%u  %s\n", s.name.c_str(), s.width, s.height, s.layer_path.c_str());
  }
  print_warnings(r.warnings);
  return 0;
}

// render <file> <art|-> <out.png> [--slot s] [--fit f] [--bg r,g,b,a] [--hide path]...
//        [--slot-art name=path[@fit]]... [--slot-layer layer-name] [--max-edge px] [--max-bytes n]
//        [--self-replace]
// <art> goes into slot --slot (default "default"); "-" renders the template as is. --slot-art adds
// more slots.
// Whole-string unsigned integer ("4e9" or "12px" is an error, not 4 or 12).
uint64_t parse_uint(const std::string& k, const std::string& v) {
  size_t used = 0;
  uint64_t n = 0;
  try {
    n = std::stoull(v, &used);
  } catch (const std::exception&) {
    used = 0;
  }
  if (v.empty() || v[0] == '-' || used != v.size()) throw std::runtime_error(k + " needs a whole number, got " + v);
  return n;
}

int cmd_render(int argc, char** argv) {
  if (argc < 5) throw std::runtime_error("render needs <file> <art|-> <out.png>");
  const auto parse_fit = [](const std::string& v) {
    if (v == "cover") return psdnative::FitMode::cover;
    if (v == "contain") return psdnative::FitMode::contain;
    if (v == "stretch") return psdnative::FitMode::stretch;
    throw std::runtime_error("unknown fit " + v);
  };
  psdnative::RenderRequest req;
  req.template_path = argv[2];
  const std::string art = argv[3], out = argv[4];
  psdnative::SlotInput in;
  in.artwork_path = art;
  std::string slot = "default";
  for (int i = 5; i < argc; ++i) {
    const std::string k = argv[i];
    if (k == "--self-replace") {  // flag
      req.self_replace = true;
      continue;
    }
    if (i + 1 >= argc) throw std::runtime_error("option " + k + " needs a value");
    const std::string v = argv[++i];
    if (k == "--slot") slot = v;
    else if (k == "--slot-layer") req.slot_layer = v;
    else if (k == "--max-edge") req.limits.max_edge = uint32_t(std::min<uint64_t>(parse_uint(k, v), UINT32_MAX));
    else if (k == "--max-bytes") req.limits.max_bytes = parse_uint(k, v);
    else if (k == "--fit") in.fit = parse_fit(v);
    else if (k == "--hide") req.hide_layers.push_back(v);
    else if (k == "--bg") {
      unsigned r = 0, g = 0, b = 0, a = 0;
      std::sscanf(v.c_str(), "%u,%u,%u,%u", &r, &g, &b, &a);
      in.background = {uint8_t(r), uint8_t(g), uint8_t(b), uint8_t(a)};
    } else if (k == "--slot-art") {
      const size_t eq = v.find('=');
      if (eq == std::string::npos) throw std::runtime_error("--slot-art needs name=path[@fit]");
      psdnative::SlotInput extra;
      std::string path = v.substr(eq + 1);
      if (const size_t at = path.rfind('@'); at != std::string::npos) {
        const std::string fit = path.substr(at + 1);
        if (fit == "cover" || fit == "contain" || fit == "stretch") {  // else '@' is part of the path
          extra.fit = parse_fit(fit);
          path.resize(at);
        }
      }
      extra.artwork_path = path;
      req.slots.emplace_back(v.substr(0, eq), extra);
    } else throw std::runtime_error("unknown option " + k);
  }
  if (art != "-") req.slots.emplace_back(slot, in);
  if (req.slots.empty()) req.require_slot = false;  // composite as-is
  const auto r = psdnative::render(req);
  psdnative::write_png_rgba8(out, r.rgba.data(), r.width, r.height);
  std::printf("rendered %ux%u  load=%.1fms replace=%.1fms composite=%.1fms -> %s\n", r.width, r.height, r.load_ms,
              r.replace_ms, r.composite_ms, out.c_str());
  print_warnings(r.warnings);
  return 0;
}

int main(int argc, char** argv) {
  if (argc >= 3 && (std::string(argv[1]) == "inspect" || std::string(argv[1]) == "render" || std::string(argv[1]) == "tree")) {
    try {
      const std::string cmd = argv[1];
      if (cmd == "tree") return cmd_tree(argc, argv);
      return cmd == "inspect" ? cmd_inspect(argv[2]) : cmd_render(argc, argv);
    } catch (const psdnative::PsdError& e) {
      std::fprintf(stderr, "error: %s: %s%s%s\n", psdnative::to_string(e.code()), e.what(),
                   e.layer_path().empty() ? "" : " at ", e.layer_path().c_str());
      return 1;
    } catch (const std::exception& e) {
      std::fprintf(stderr, "error: internal: %s\n", e.what());
      return 1;
    }
  }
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
