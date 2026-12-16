// The only file that includes PhotoshopAPI. Every PhotoshopAPI name used here is listed in
// docs/photoshopapi-notes.md.

#include "psd_document.h"

#include "PhotoshopAPI.h"
// PhotoshopAPI.h does not pull these in.
#include "LayeredFile/LayerTypes/AdjustmentLayer.h"
#include "LayeredFile/LayerTypes/ArtboardLayer.h"
#include "LayeredFile/LayerTypes/SectionDividerLayer.h"
#include "LayeredFile/LayerTypes/ShapeLayer.h"
#include "LayeredFile/LayerTypes/TextLayer/TextLayer.h"
#include "Core/TaggedBlocks/Lr16TaggedBlock.h"
#include "Core/TaggedBlocks/Lr32TaggedBlock.h"
#include "Core/Struct/DescriptorStructure.h"

#include <blosc2.h>  // c-blosc2, from the submodule (see init_libraries)

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <new>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "errors.h"
#include "color.h"
#include "image_io.h"
#include "warp.h"

namespace psdnative {

namespace psapi = NAMESPACE_PSAPI;
namespace fs = std::filesystem;
using Key = psapi::Enum::TaggedBlockKey;

namespace {

uint16_t be16(const unsigned char* p) { return uint16_t((p[0] << 8) | p[1]); }
uint32_t be32(const unsigned char* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

const char* color_mode_name(uint16_t mode) {
  switch (mode) {
    case 0: return "bitmap";
    case 1: return "grayscale";
    case 2: return "indexed";
    case 3: return "RGB";
    case 4: return "CMYK";
    case 7: return "multichannel";
    case 8: return "duotone";
    case 9: return "Lab";
    default: return "unknown";
  }
}

// One-time library setup, before PhotoshopAPI first runs. Concurrent callers wait for it.
void init_libraries() {
  static std::once_flag once;
  std::call_once(once, [] {
    // PhotoshopAPI logs to stdout at Debug level by default. Quiet mode stops all printing; errors
    // still throw (patches/photoshopapi-0001-quiet-logger.patch).
    PSAPI_SET_SEVERITY_ERROR;
    NAMESPACE_PSAPI::Logger::getInstance().setQuiet(true);
    // c-blosc2 (PhotoshopAPI keeps channels compressed with it) sets up global state lazily, with
    // no synchronisation, and PhotoshopAPI's first compressions run on many threads at once:
    // - blosc2_init() resets and refills the codec and filter tables;
    // - shuffle.c picks its SIMD routines on first use: a plain flag store that another core can
    //   see before the function pointers it guards, so a thread calls a null pointer (seen under
    //   ASan: about 1 in 1,000 first renders with 8 processes at once).
    // Do both here, once, on one thread: init, then one small shuffled compression.
    blosc2_init();
    std::vector<float> probe(1024, 1.0f);
    std::vector<uint8_t> packed(probe.size() * sizeof(float) + BLOSC2_MAX_OVERHEAD);
    blosc2_compress(1, BLOSC_SHUFFLE, int32_t(sizeof(float)), probe.data(), int32_t(probe.size() * sizeof(float)),
                    packed.data(), int32_t(packed.size()));
  });
}

// PhotoshopAPI's exception text is its log line: "<padding>[Component]<padding>message". Keep it
// readable in error messages: "[Component] message", whitespace runs collapsed.
std::string tidy_library_message(const std::string& text) {
  std::string out;
  for (char c : text) {
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
      if (!out.empty() && out.back() != ' ') out += ' ';
      continue;
    }
    if (!out.empty() && out.back() == ']') out += ' ';
    out += c;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

BlendMode to_blend(psapi::Enum::BlendMode m) {
  using B = psapi::Enum::BlendMode;
  switch (m) {
    case B::Passthrough: return BlendMode::pass_through;
    case B::Normal: return BlendMode::normal;
    case B::Dissolve: return BlendMode::dissolve;
    case B::Darken: return BlendMode::darken;
    case B::Multiply: return BlendMode::multiply;
    case B::ColorBurn: return BlendMode::color_burn;
    case B::LinearBurn: return BlendMode::linear_burn;
    case B::DarkerColor: return BlendMode::darker_color;
    case B::Lighten: return BlendMode::lighten;
    case B::Screen: return BlendMode::screen;
    case B::ColorDodge: return BlendMode::color_dodge;
    case B::LinearDodge: return BlendMode::linear_dodge;
    case B::LighterColor: return BlendMode::lighter_color;
    case B::Overlay: return BlendMode::overlay;
    case B::SoftLight: return BlendMode::soft_light;
    case B::HardLight: return BlendMode::hard_light;
    case B::VividLight: return BlendMode::vivid_light;
    case B::LinearLight: return BlendMode::linear_light;
    case B::PinLight: return BlendMode::pin_light;
    case B::HardMix: return BlendMode::hard_mix;
    case B::Difference: return BlendMode::difference;
    case B::Exclusion: return BlendMode::exclusion;
    case B::Subtract: return BlendMode::subtract;
    case B::Divide: return BlendMode::divide;
    case B::Hue: return BlendMode::hue;
    case B::Saturation: return BlendMode::saturation;
    case B::Color: return BlendMode::color;
    case B::Luminosity: return BlendMode::luminosity;
  }
  return BlendMode::normal;
}

std::string trim(const std::string& s) {
  const auto b = s.find_first_not_of(" \t");
  if (b == std::string::npos) return {};
  const auto e = s.find_last_not_of(" \t");
  return s.substr(b, e - b + 1);
}

// "@design" -> "default", "@design:front" -> "front".
bool design_slot_name(const std::string& layer_name, std::string& slot) {
  if (layer_name == "@design") {
    slot = "default";
    return true;
  }
  if (layer_name.rfind("@design:", 0) == 0) {
    slot = trim(layer_name.substr(8));
    if (slot.empty()) slot = "default";
    return true;
  }
  return false;
}

bool is_hide_name(const std::string& name) { return name.rfind("@hide", 0) == 0; }

// The smart object's placement on a vertex grid for render_warp(). The grid follows the on-canvas
// size, about one cell per 8 px, so curves stay smooth however far the content is scaled up.
//
// Perspective: with no custom warp (the warp grid is regular), Photoshop maps the content through
// the exact perspective (homography) of the transform's corners. PhotoshopAPI's Warp::surface()
// instead projects the Bezier control points and interpolates between them, which bends straight
// lines inside the frame (several pixels on strong perspective; colour MAE 3.3 vs 0.4 against
// Photoshop's own pixels). With a custom warp, Photoshop does project the control points, so
// surface() is right there (and measured closer than warping first).
template <typename T>
WarpMesh warp_mesh_of(const psapi::SmartObjectLayer<T>& so) {
  namespace G = psapi::Geometry;
  const auto warp = so.warp();
  const auto surface = warp.surface();
  const auto points = warp.points();
  const size_t nu = warp.u_dimensions(), nv = warp.v_dimensions();
  bool regular = true;  // no custom warp: an empty grid, or control points evenly spaced
  if (!points.empty() && nu >= 2 && nv >= 2 && points.size() == nu * nv) {
    const auto box = G::BoundingBox<double>::compute(points);
    const double tol = 1e-4 * std::max({1.0, box.width(), box.height()});
    for (size_t v = 0; v < nv && regular; ++v) {
      for (size_t u = 0; u < nu && regular; ++u) {
        const auto& p = points[v * nu + u];
        const double ex = box.minimum.x + box.width() * double(u) / double(nu - 1);
        const double ey = box.minimum.y + box.height() * double(v) / double(nv - 1);
        regular = std::abs(p.x - ex) <= tol && std::abs(p.y - ey) <= tol;
      }
    }
  }
  // Exact mapping for the regular case: unit square -> affine corners -> perspective corners
  // (corner order: top-left, top-right, bottom-left, bottom-right).
  const std::array<G::Point2D<double>, 4> unit{G::Point2D<double>(0, 0), G::Point2D<double>(1, 0),
                                               G::Point2D<double>(0, 1), G::Point2D<double>(1, 1)};
  const Eigen::Matrix3d homography =
      G::Operations::create_homography_matrix(warp.affine_transform(), warp.non_affine_transform()) *
      G::Operations::create_homography_matrix(unit, warp.affine_transform());
  const auto at = [&](double u, double v) {
    if (regular) {
      const Eigen::Vector3d q = homography * Eigen::Vector3d(u, v, 1.0);
      return G::Point2D<double>(q.x() / q.z(), q.y() / q.z());  // non-finite if q.z() == 0: render_warp skips it
    }
    const auto biased = surface.bias_uv(u, v);  // quilt warps: patch-local parameters
    return surface.evaluate(biased.x, biased.y);
  };
  // Estimate the on-canvas length of the grid lines from a coarse grid.
  constexpr int kCoarse = 9;
  double len_u = 0.0, len_v = 0.0;
  for (int a = 0; a < kCoarse; ++a) {
    double along_u = 0.0, along_v = 0.0;
    for (int b = 1; b < kCoarse; ++b) {
      const double s0 = double(b - 1) / (kCoarse - 1), s1 = double(b) / (kCoarse - 1), t = double(a) / (kCoarse - 1);
      const auto pu0 = at(s0, t), pu1 = at(s1, t), pv0 = at(t, s0), pv1 = at(t, s1);
      along_u += std::hypot(pu1.x - pu0.x, pu1.y - pu0.y);
      along_v += std::hypot(pv1.x - pv0.x, pv1.y - pv0.y);
    }
    len_u = std::max(len_u, along_u);
    len_v = std::max(len_v, along_v);
  }
  const auto divisions = [](double len) {
    return std::isfinite(len) ? uint32_t(std::clamp(std::ceil(len / 8.0) + 1.0, 2.0, 513.0)) : 2u;
  };
  WarpMesh mesh;
  mesh.nx = divisions(len_u);
  mesh.ny = divisions(len_v);
  mesh.xy.resize(size_t(mesh.nx) * mesh.ny * 2);
  for (uint32_t j = 0; j < mesh.ny; ++j) {
    for (uint32_t i = 0; i < mesh.nx; ++i) {
      const auto p = at(double(i) / (mesh.nx - 1), double(j) / (mesh.ny - 1));
      const size_t k = (size_t(j) * mesh.nx + i) * 2;
      mesh.xy[k] = p.x;
      mesh.xy[k + 1] = p.y;
    }
  }
  return mesh;
}

template <typename T>
inline float norm(T v) {
  if constexpr (std::is_same_v<T, uint8_t>) return float(v) * (1.0f / 255.0f);
  else if constexpr (std::is_same_v<T, uint16_t>) return float(v) * (1.0f / 65535.0f);
  else return float(v);
}

// Planar channels (0, 1, 2 = RGB, -1 = alpha) -> interleaved straight RGBA floats. `get(index)`
// returns the channel or an empty vector. A missing alpha channel means opaque.
// `unpremultiply`: colour was premultiplied before rendering (see replace()).
template <typename T, typename Get>
LayerPixels to_pixels(Get&& get, int32_t x, int32_t y, uint32_t w, uint32_t h, bool unpremultiply) {
  LayerPixels px;
  px.x = x;
  px.y = y;
  px.width = w;
  px.height = h;
  const size_t n = size_t(w) * h;
  if (n == 0) return px;
  bool any = false;
  std::vector<float> rgba(n * 4, 0.0f);
  for (int c = 0; c < 4; ++c) {
    const std::vector<T> data = get(c == 3 ? -1 : c);
    if (data.size() != n) {
      if (c == 3) {
        for (size_t i = 0; i < n; ++i) rgba[i * 4 + 3] = 1.0f;
      }
      continue;
    }
    any = true;
    for (size_t i = 0; i < n; ++i) rgba[i * 4 + c] = std::clamp(norm<T>(data[i]), 0.0f, 1.0f);
  }
  if (!any) return px;
  if (unpremultiply) {
    for (size_t i = 0; i < n; ++i) {
      float* p = rgba.data() + i * 4;
      if (p[3] > 1e-6f) {
        for (int c = 0; c < 3; ++c) p[c] = std::min(1.0f, p[c] / p[3]);
      } else {
        p[0] = p[1] = p[2] = 0.0f;
      }
    }
  }
  px.rgba = std::move(rgba);
  return px;
}

// Text, shape and adjustment/fill layers keep their stored pixels in the protected
// Layer<T>::m_UnparsedImageData. This derived helper reaches it with the standard member-pointer
// idiom instead of patching PhotoshopAPI.
template <typename T>
struct UnparsedImage : psapi::Layer<T> {
  static auto& of(psapi::Layer<T>& layer) { return layer.*(&UnparsedImage::m_UnparsedImageData); }
};

// What PhotoshopAPI's layered view doesn't tell us, read from the raw layer record.
// A layer mask as the layer record describes it (PhotoshopAPI's layered view only exposes the
// pixel-mask record and none of this for vector masks).
struct MaskRecord {
  bool present = false;
  int32_t left = 0, top = 0;
  uint32_t width = 0, height = 0;
  uint8_t default_color = 255;  // value outside the rectangle
  bool disabled = false;
  float density = 1.0f;         // 0..1
  double feather = 0.0;         // pixels
};

// An artboard's rectangle and background, from its 'artb' descriptor.
struct ArtboardInfo {
  bool present = false;
  int32_t left = 0, top = 0, right = 0, bottom = 0;
  int32_t background_type = 1;  // 1 white, 2 black, 3 transparent, 4 custom colour
  float color[3] = {1.0f, 1.0f, 1.0f};  // 0..1, document encoding
};

struct RecordInfo {
  bool has_fill_block = false;  // 'iOpa' present (fill() is 0 when absent; Photoshop's default is 100%)
  bool has_effects = false;     // 'lfx2' / 'lrFX'
  bool blend_clipped_as_group = true;  // 'clbl'
  bool transparency_shapes = true;     // 'tsly' (needs patches/photoshopapi-0005-tsly-key.patch)
  bool smart_object = false;
  bool text = false;
  std::string fill_kind;        // "solid" / "gradient" / "pattern" for fill layers
  // Photoshop's own pixels for smart object and text layers, which the layered view doesn't keep.
  std::vector<std::pair<int, std::unique_ptr<psapi::channel_wrapper>>> stored;
  int32_t left = 0, top = 0;  // record bounds (all layers)
  uint32_t width = 0, height = 0;
  bool has_bounds = false;
  // Channel -2: the pixel mask, or the vector mask's rendering when the layer has a vector mask.
  MaskRecord mask;
  // Channel -3: the pixel ("real user") mask of a layer that has both kinds. PhotoshopAPI ignores
  // it (and get_image_data() then refuses the layer), so it's taken out here.
  MaskRecord real_mask;
  std::unique_ptr<psapi::channel_wrapper> real_mask_channel;
  ArtboardInfo artboard;
};

// Parse an 'artb' block: uint32 descriptor version (16), then a descriptor with artboardRect,
// artboardBackgroundType and 'Clr '. Returns !present when anything is missing.
ArtboardInfo parse_artboard(const std::vector<std::byte>& raw, bool linear) {
  ArtboardInfo a;
  try {
    std::vector<uint8_t> bytes(raw.size());
    std::memcpy(bytes.data(), raw.data(), raw.size());
    psapi::File f(std::move(bytes));
    if (psapi::ReadBinaryData<uint32_t>(f) != 16) return a;
    psapi::Descriptors::Descriptor d;
    d.read(f);
    const auto* rect = d.at<psapi::Descriptors::Descriptor>("artboardRect");
    a.left = int32_t(std::lround(rect->at<double>("Left")));
    a.top = int32_t(std::lround(rect->at<double>("Top ")));
    a.right = int32_t(std::lround(rect->at<double>("Rght")));
    a.bottom = int32_t(std::lround(rect->at<double>("Btom")));
    a.background_type = d.get<int32_t>("artboardBackgroundType", 1);
    if (a.background_type == 4 && d.contains("Clr ")) {
      const auto* c = d.at<psapi::Descriptors::Descriptor>("Clr ");
      const double rgb[3] = {c->at<double>("Rd  "), c->at<double>("Grn "), c->at<double>("Bl  ")};
      for (int i = 0; i < 3; ++i) {
        float v = std::clamp(float(rgb[i] / 255.0), 0.0f, 1.0f);
        if (linear) v = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        a.color[i] = v;
      }
    } else if (a.background_type == 2) {
      a.color[0] = a.color[1] = a.color[2] = 0.0f;
    }
    a.present = a.right > a.left && a.bottom > a.top;
  } catch (const std::exception&) {
    a.present = false;
  }
  return a;
}

MaskRecord to_mask_record(const psapi::LayerRecords::LayerMask& m, bool vector) {
  MaskRecord r;
  r.present = true;
  r.left = m.m_Left;
  r.top = m.m_Top;
  r.width = uint32_t(std::max(0, m.m_Right - m.m_Left));
  r.height = uint32_t(std::max(0, m.m_Bottom - m.m_Top));
  r.default_color = m.m_DefaultColor;
  r.disabled = m.m_Disabled;
  const auto& density = vector ? m.m_VectorMaskDensity : m.m_UserMaskDensity;
  const auto& feather = vector ? m.m_VectorMaskFeather : m.m_UserMaskFeather;
  if (density.has_value()) r.density = float(*density) / 255.0f;
  if (feather.has_value()) r.feather = std::max(0.0, double(*feather));
  return r;
}

// Where the layer records live: the layer info section for 8-bit files, the global 'Lr16' /
// 'Lr32' tagged block for 16/32-bit ones (as LayeredFileImpl.h does). nullptr when there's none.
psapi::LayerInfo* layer_info_of(psapi::PhotoshopFile& doc, uint16_t depth) {
  auto& lmi = doc.m_LayerMaskInfo;
  if (depth < 16) return &lmi.m_LayerInfo;
  if (!lmi.m_AdditionalLayerInfo.has_value()) return nullptr;
  const auto& ali = lmi.m_AdditionalLayerInfo.value();
  if (auto b = ali.getTaggedBlock<psapi::Lr16TaggedBlock>(Key::Lr16); b.has_value()) return &b.value()->m_Data;
  if (auto b = ali.getTaggedBlock<psapi::Lr32TaggedBlock>(Key::Lr32); b.has_value()) return &b.value()->m_Data;
  return nullptr;
}

// One RecordInfo per layer object, in the order PhotoshopAPI builds the layer tree: records in
// reverse (top of the panel first), skipping group-closing dividers. Runs before the layered view
// is built, so channels taken here are never seen by PhotoshopAPI's layers.
std::vector<RecordInfo> scan_records(psapi::LayerInfo& li, bool linear) {
  auto& recs = li.m_LayerRecords;
  auto& chans = li.m_ChannelImageData;
  std::vector<RecordInfo> out;
  out.reserve(recs.size());
  for (size_t k = recs.size(); k-- > 0;) {
    auto& r = recs[k];
    RecordInfo ri;
    if (r.m_AdditionalLayerInfo.has_value()) {
      const auto& ali = r.m_AdditionalLayerInfo.value();
      auto has = [&](Key key) { return ali.getTaggedBlock<psapi::TaggedBlock>(key).has_value(); };
      if (auto sd = ali.getTaggedBlock<psapi::LrSectionTaggedBlock>(Key::lrSectionDivider);
          sd.has_value() && sd.value()->m_Type == psapi::Enum::SectionDivider::BoundingSection) {
        continue;
      }
      // Type-based lookup like PhotoshopAPI's own Layer constructor: this block's key isn't
      // matched by the key-based getter.
      ri.has_fill_block = ali.get_tagged_block<psapi::BlendFillTaggedBlock>() != nullptr;
      ri.has_effects = has(Key::lrObjectBasedFXInfo) || has(Key::fxLayer);
      if (auto cb = ali.getTaggedBlock<psapi::TaggedBlock>(Key::lrBlendClippingElements);
          cb.has_value() && !cb.value()->m_Data.empty()) {
        ri.blend_clipped_as_group = cb.value()->m_Data[0] != std::byte{0};
      }
      if (auto ts = ali.getTaggedBlock<psapi::TaggedBlock>(Key::lrTransparencyShapesLayer);
          ts.has_value() && !ts.value()->m_Data.empty()) {
        ri.transparency_shapes = ts.value()->m_Data[0] != std::byte{0};
      }
      ri.fill_kind = has(Key::adjSolidColor) ? "solid" : has(Key::adjGradient) ? "gradient" : has(Key::adjPattern) ? "pattern" : "";
      ri.smart_object = has(Key::lrPlaced) || has(Key::lrPlacedData);
      ri.text = has(Key::lrTypeTool);
      if (auto ab = ali.getTaggedBlock<psapi::TaggedBlock>(Key::lrArtboard); ab.has_value()) {
        ri.artboard = parse_artboard(ab.value()->m_Data, linear);
      }
      // Smart objects: PhotoshopAPI discards their stored pixels. Text: TextLayer's from-file
      // constructor never takes its channels out of ChannelImageData. Either way, take them here.
      if ((ri.smart_object || ri.text) && k < chans.size()) {
        using CID = psapi::Enum::ChannelID;
        const std::pair<int, psapi::Enum::ChannelIDInfo> ids[] = {
            {0, {CID::Red, 0}}, {1, {CID::Green, 1}}, {2, {CID::Blue, 2}}, {-1, {CID::Alpha, -1}}};
        for (const auto& [index, id] : ids) {
          if (chans[k].getChannelIndex(id) < 0) continue;
          if (auto p = chans[k].extract_image_ptr(id)) ri.stored.emplace_back(index, std::move(p));
        }
      }
    }
    if (r.m_LayerMaskData.has_value()) {
      const auto& md = r.m_LayerMaskData.value();
      if (md.m_VectorMask.has_value()) {
        ri.mask = to_mask_record(md.m_VectorMask.value(), true);
        if (md.m_LayerMask.has_value()) ri.real_mask = to_mask_record(md.m_LayerMask.value(), false);
      } else if (md.m_LayerMask.has_value()) {
        ri.mask = to_mask_record(md.m_LayerMask.value(), false);
      }
    }
    if (k < chans.size()) {
      const psapi::Enum::ChannelIDInfo real_id{psapi::Enum::ChannelID::RealUserSuppliedLayerMask, -3};
      if (chans[k].getChannelIndex(real_id) >= 0) ri.real_mask_channel = chans[k].extract_image_ptr(real_id);
    }
    // The record's rectangle is exactly the pixel rectangle of its colour/alpha channels.
    ri.left = r.m_Left;
    ri.top = r.m_Top;
    ri.width = uint32_t(std::max(0, r.m_Right - r.m_Left));
    ri.height = uint32_t(std::max(0, r.m_Bottom - r.m_Top));
    ri.has_bounds = true;
    out.push_back(std::move(ri));
  }
  return out;
}

template <typename T>
class Document final : public PsdDocument {
  using LayerPtr = std::shared_ptr<psapi::Layer<T>>;

 public:
  Document(const std::string& path, const HeaderInfo& header, std::unique_ptr<psapi::PhotoshopFile> doc,
           std::vector<RecordInfo> infos, std::string slot_layer)
      : header_(header), file_(std::move(doc), path), slot_layer_(std::move(slot_layer)) {
    walk(file_.layers(), "");
    if (infos.size() == entries_.size()) {
      for (size_t i = 0; i < infos.size(); ++i) entries_[i].info = std::move(infos[i]);
    }
    // else: unexpected record layout. Leave the defaults: fill 100%, no stored smart-object
    // pixels (smart objects are re-rendered by PhotoshopAPI instead).
    for (size_t i = 0; i < entries_.size(); ++i) index_[entries_[i].layer.get()] = i;
    find_slots();
  }

  const HeaderInfo& header() const override { return header_; }
  bool linear() const override { return header_.depth == 32; }
  const std::vector<Slot>& slots() const override { return slots_; }

  void replace(const std::string& name, RowSource& artwork, FitMode fit,
               const std::array<float, 4>& background) override {
    std::vector<std::shared_ptr<psapi::SmartObjectLayer<T>>> targets;
    std::unordered_set<std::string> hashes;
    for (const auto& e : entries_) {
      std::string slot;
      if (!slot_of(e.layer->name(), slot) || slot != name) continue;
      if (auto so = std::dynamic_pointer_cast<psapi::SmartObjectLayer<T>>(e.layer)) {
        targets.push_back(so);
        hashes.insert(so->hash());
      }
    }
    if (targets.empty()) throw PsdError(ErrorCode::slot_not_found, "The template has no \"" + name + "\" slot");
    // Instances: other smart objects sharing a slot's original content follow it, as in Photoshop.
    for (const auto& e : entries_) {
      auto so = std::dynamic_pointer_cast<psapi::SmartObjectLayer<T>>(e.layer);
      std::string slot;
      if (!so || slot_of(so->name(), slot) || !hashes.count(so->hash())) continue;
      targets.push_back(so);
    }

    // The warp is rendered here, from the fitted artwork in memory, so its cost lands in replaceMs.
    // Instances of one size share the fitted image.
    std::map<std::pair<size_t, size_t>, ImageF> fitted_by_size;
    for (const auto& so : targets) {
      const size_t ow = so->original_width(), oh = so->original_height();
      ImageF& fitted = fitted_by_size[{ow, oh}];
      if (fitted.px.empty()) fitted = fit_artwork(artwork, fit, uint32_t(ow), uint32_t(oh), background);
      replaced_[so.get()] = std::make_shared<LayerPixels>(
          render_warp(fitted, warp_mesh_of(*so), header_.width, header_.height, linear()));
    }
  }

  void rerender_smart_objects() override {
    for (const auto& e : entries_) {
      auto so = std::dynamic_pointer_cast<psapi::SmartObjectLayer<T>>(e.layer);
      if (!so || replaced_.count(so.get())) continue;
      typename psapi::SmartObjectLayer<T>::data_type data;
      try {
        data = so->get_original_image_data();
      } catch (const std::exception&) {
        continue;  // linked to an external file: no embedded content to re-render
      }
      const uint32_t ow = uint32_t(so->original_width()), oh = uint32_t(so->original_height());
      LayerPixels px = to_pixels<T>(
          [&](int idx) {
            auto it = data.find(idx);
            return it == data.end() ? std::vector<T>{} : std::move(it->second);
          },
          0, 0, ow, oh, /*unpremultiply=*/false);
      if (px.rgba.empty()) continue;
      ImageF content;
      content.width = ow;
      content.height = oh;
      content.px = std::move(px.rgba);
      if (linear()) {  // render_warp() takes sRGB-encoded content
        for (size_t i = 0; i < content.px.size(); i += 4) {
          for (int c = 0; c < 3; ++c) content.px[i + c] = linear_to_srgb(content.px[i + c]);
        }
      }
      replaced_[so.get()] = std::make_shared<LayerPixels>(
          render_warp(content, warp_mesh_of(*so), header_.width, header_.height, linear()));
    }
  }

  std::vector<Node> composite_tree(const std::vector<std::string>& hide_layers,
                                   std::vector<Warning>& warnings) override {
    const std::unordered_set<std::string> hide(hide_layers.begin(), hide_layers.end());
    return build(file_.layers(), true, hide, warnings);
  }

 private:
  struct Entry {
    LayerPtr layer;
    std::string path;
    RecordInfo info;
  };

  void walk(const std::vector<LayerPtr>& layers, const std::string& prefix) {
    for (const auto& l : layers) {
      const std::string p = prefix.empty() ? l->name() : prefix + "/" + l->name();
      entries_.push_back({l, p, {}});
      if (auto g = std::dynamic_pointer_cast<psapi::GroupLayer<T>>(l)) walk(g->layers(), p);
    }
  }

  bool slot_of(const std::string& layer_name, std::string& slot) const {
    if (!slot_layer_.empty() && layer_name == slot_layer_) {
      slot = "default";
      return true;
    }
    return design_slot_name(layer_name, slot);
  }

  void find_slots() {
    for (const auto& e : entries_) {
      auto so = std::dynamic_pointer_cast<psapi::SmartObjectLayer<T>>(e.layer);
      std::string name;
      if (!so || !slot_of(so->name(), name)) continue;
      bool linked = true;
      try {
        linked = so->linked_externally();
      } catch (const std::exception&) {
        linked = true;  // its content isn't in the file
      }
      if (linked) {
        throw PsdError(ErrorCode::smart_object_linked,
                       "The \"" + e.path + "\" smart object links to an external file. Embed it in the template (Layer > Smart Objects > Embed Linked).",
                       e.path);
      }
      slots_.push_back({name, e.path, uint32_t(so->original_width()), uint32_t(so->original_height())});
    }
  }

  // The layer's mask on the document grid (density and feather applied), or empty when it has
  // none. Channel -2 is what Photoshop composites with: the pixel mask, or, for a layer with a
  // vector mask, its rendering of vector x pixel mask (verified on psd-tools' vector-mask3.psd,
  // where -2 equals the pixel mask -3 inside the vector shape). Channel -3 alone is not used.
  // Known gap: with both masks, a pixel-mask density/feather different from the vector mask's
  // can't be applied separately (-2 has them combined).
  std::function<std::optional<MaskPixels>()> mask_fetcher(const Entry& e) {
    const LayerPtr layer = e.layer;
    MaskRecord rec = e.info.mask;
    if (!e.info.has_bounds) {
      // No record info (unexpected record layout): PhotoshopAPI's pixel-mask view only.
      if (!layer->has_mask() || layer->mask_disabled()) return {};
      rec = MaskRecord{};
      rec.present = true;
      rec.width = uint32_t(layer->mask_width());
      rec.height = uint32_t(layer->mask_height());
      // mask_bbox() in PhotoshopAPI 0.9.1 offsets the box by the mask's centre; use the centre.
      const auto centre = layer->mask_position();
      rec.left = int32_t(std::lround(centre.x - double(rec.width) / 2.0));
      rec.top = int32_t(std::lround(centre.y - double(rec.height) / 2.0));
      rec.default_color = layer->mask_default_color();
      if (layer->mask_density().has_value()) rec.density = float(*layer->mask_density()) / 255.0f;
    }
    if (!rec.present || rec.disabled) return {};
    return [layer, rec]() -> std::optional<MaskPixels> {
      const size_t n = size_t(rec.width) * rec.height;
      return make_mask(rec, n && layer->has_mask() ? layer->get_mask() : std::vector<T>{});
    };
  }

  // A mask record plus its channel data (empty or wrong-sized data = the default colour everywhere).
  static MaskPixels make_mask(const MaskRecord& rec, const std::vector<T>& data) {
    MaskPixels m;
    const float density = rec.density;
    auto apply = [density](float v) { return 1.0f - density * (1.0f - v); };
    m.outside = apply(float(rec.default_color) / 255.0f);
    const size_t n = size_t(rec.width) * rec.height;
    if (n > 0 && data.size() == n) {
      m.x = rec.left;
      m.y = rec.top;
      m.width = rec.width;
      m.height = rec.height;
      m.value.resize(n);
      for (size_t i = 0; i < n; ++i) m.value[i] = apply(std::clamp(norm<T>(data[i]), 0.0f, 1.0f));
    }
    if (rec.feather > 0.0) feather_mask(m, rec.feather);
    return m;
  }

  // Stored pixels in m_UnparsedImageData (text, shape, fill layers). They cover the layer record's
  // rectangle; PhotoshopAPI's width()/height() for these layers can differ (e.g. text bounds).
  struct Rect {
    int32_t x = 0, y = 0;
    uint32_t w = 0, h = 0;
  };
  static Rect stored_rect(const Entry& e) {
    if (e.info.has_bounds) return {e.info.left, e.info.top, e.info.width, e.info.height};
    return {int32_t(std::lround(e.layer->top_left_x())), int32_t(std::lround(e.layer->top_left_y())),
            e.layer->width(), e.layer->height()};
  }

  static LayerPixels unparsed_pixels(const LayerPtr& layer, Rect r) {
    auto& store = UnparsedImage<T>::of(*layer);
    return to_pixels<T>(
        [&](int idx) -> std::vector<T> {
          for (const auto& [id, ch] : store) {
            if (id.index == idx && ch) return ch->template get_data<T>();
          }
          return {};
        },
        r.x, r.y, r.w, r.h, false);
  }

  // Channels taken from the raw layer record by scan_records().
  static LayerPixels stored_pixels(const RecordInfo& info) {
    return to_pixels<T>(
        [&](int idx) -> std::vector<T> {
          for (const auto& [i, ch] : info.stored) {
            if (i == idx && ch) return ch->template get_data<T>();
          }
          return {};
        },
        info.left, info.top, info.width, info.height, false);
  }

  static bool has_unparsed_pixels(const LayerPtr& layer, Rect r) {
    const size_t n = size_t(r.w) * r.h;
    if (n == 0) return false;
    for (const auto& [id, ch] : UnparsedImage<T>::of(*layer)) {
      if (id.index >= 0 && ch && size_t(ch->width()) * ch->height() == n) return true;
    }
    return false;
  }

  // An artboard draws its background colour under its layers and clips them to its rectangle.
  static void add_artboard(Node& n, const ArtboardInfo& ab) {
    const uint32_t w = uint32_t(ab.right - ab.left), h = uint32_t(ab.bottom - ab.top);
    if (ab.background_type != 3) {
      Node bg;
      bg.path = n.path;
      bg.pixels = [ab, w, h] {
        LayerPixels px{ab.left, ab.top, w, h, std::vector<float>(size_t(w) * h * 4)};
        for (size_t i = 0; i < size_t(w) * h; ++i) {
          px.rgba[i * 4] = ab.color[0];
          px.rgba[i * 4 + 1] = ab.color[1];
          px.rgba[i * 4 + 2] = ab.color[2];
          px.rgba[i * 4 + 3] = 1.0f;
        }
        return px;
      };
      n.children.insert(n.children.begin(), std::move(bg));
    }
    auto inner = n.mask;
    n.mask = [inner, ab, w, h]() -> std::optional<MaskPixels> {
      MaskPixels clip;
      clip.x = ab.left;
      clip.y = ab.top;
      clip.width = w;
      clip.height = h;
      clip.value.assign(size_t(w) * h, 1.0f);
      clip.outside = 0.0f;
      if (inner) {
        if (auto m = inner()) return multiply_masks(clip, *m);
      }
      return clip;
    };
  }

  std::vector<Node> build(const std::vector<LayerPtr>& layers, bool parent_drawn,
                          const std::unordered_set<std::string>& hide, std::vector<Warning>& warnings) {
    std::vector<Node> out;
    out.reserve(layers.size());
    for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
      const LayerPtr& layer = *it;
      const Entry& e = entries_[index_.at(layer.get())];
      Node n;
      n.path = e.path;
      n.visible = layer->visible() && !is_hide_name(layer->name()) && !hide.count(e.path);
      const bool drawn = parent_drawn && n.visible;
      n.blend = to_blend(layer->blendmode());
      n.opacity = layer->opacity();
      n.fill = e.info.has_fill_block ? layer->fill() : 1.0f;
      n.clipped = layer->clipping_mask();
      n.blend_clipped_as_group = e.info.blend_clipped_as_group;
      n.transparency_shapes = e.info.transparency_shapes;
      n.mask = mask_fetcher(e);
      auto warn = [&](const char* code, std::string message) {
        if (drawn) warnings.push_back({code, e.path, std::move(message)});
      };

      if (auto g = std::dynamic_pointer_cast<psapi::GroupLayer<T>>(layer)) {
        n.kind = Node::Kind::group;
        n.children = build(g->layers(), drawn, hide, warnings);
        if (e.info.artboard.present) add_artboard(n, e.info.artboard);
      } else if (auto so = std::dynamic_pointer_cast<psapi::SmartObjectLayer<T>>(layer)) {
        const Entry* ep = &e;
        n.pixels = [this, so, ep]() -> LayerPixels {
          if (auto it = replaced_.find(so.get()); it != replaced_.end()) return *it->second;
          if (!ep->info.stored.empty()) return stored_pixels(ep->info);
          auto data = so->get_image_data();  // fallback: PhotoshopAPI's own render
          return to_pixels<T>(
              [&](int idx) {
                auto f = data.find(idx);
                return f == data.end() ? std::vector<T>{} : std::move(f->second);
              },
              int32_t(std::lround(so->top_left_x())), int32_t(std::lround(so->top_left_y())), so->width(),
              so->height(), false);
        };
      } else if (auto il = std::dynamic_pointer_cast<psapi::ImageLayer<T>>(layer)) {
        n.pixels = [il]() -> LayerPixels {
          const int32_t x = int32_t(std::lround(il->top_left_x())), y = int32_t(std::lround(il->top_left_y()));
          std::unordered_map<int, std::vector<T>> data;
          try {
            data = il->get_image_data();
          } catch (const std::runtime_error&) {
            // get_image_data() refuses layers whose channels differ in size, e.g. the extra -3
            // "real user mask" channel of a layer with both a pixel and a vector mask. The colour
            // and alpha channels are still fine one by one.
            const auto present = il->channel_indices(false);
            for (int idx : {0, 1, 2, -1}) {
              if (std::find(present.begin(), present.end(), idx) != present.end()) data[idx] = il->get_channel(idx);
            }
          }
          return to_pixels<T>(
              [&](int idx) {
                auto f = data.find(idx);
                return f == data.end() ? std::vector<T>{} : std::move(f->second);
              },
              x, y, il->width(), il->height(), false);
        };
      } else if (std::dynamic_pointer_cast<psapi::TextLayer<T>>(layer)) {
        warn("text_layer_rasterized",
             "Text is drawn as Photoshop last saved it. Fonts are not re-rendered, so editing the text needs Photoshop.");
        const Entry* ep = &e;
        n.pixels = [layer, ep, r = stored_rect(e)] {
          return ep->info.stored.empty() ? unparsed_pixels(layer, r) : stored_pixels(ep->info);
        };
      } else if (std::dynamic_pointer_cast<psapi::ShapeLayer<T>>(layer)) {
        n.pixels = [layer, r = stored_rect(e)] { return unparsed_pixels(layer, r); };
      } else if (std::dynamic_pointer_cast<psapi::AdjustmentLayer<T>>(layer)) {
        if (!e.info.fill_kind.empty() && has_unparsed_pixels(layer, stored_rect(e))) {
          n.pixels = [layer, r = stored_rect(e)] { return unparsed_pixels(layer, r); };  // fill layer with stored pixels
        } else {
          warn("adjustment_layer_skipped", e.info.fill_kind.empty()
                                               ? "Adjustment layers aren't applied; this one is skipped."
                                               : "This " + e.info.fill_kind + " fill layer has no stored pixels, so it's skipped.");
          n.visible = false;
        }
      } else {
        n.visible = false;  // artboards and anything else without pixels
      }
      if (e.info.has_effects) {
        warn("layer_effects_ignored", "Layer effects (shadows, strokes, overlays...) aren't drawn.");
      }
      out.push_back(std::move(n));
    }
    return out;
  }

  HeaderInfo header_;
  psapi::LayeredFile<T> file_;
  std::vector<Entry> entries_;  // depth first, top of the panel first
  std::unordered_map<const psapi::Layer<T>*, size_t> index_;
  std::vector<Slot> slots_;
  std::unordered_map<const psapi::Layer<T>*, std::shared_ptr<LayerPixels>> replaced_;
  std::string slot_layer_;
};

template <typename T>
std::unique_ptr<PsdDocument> open_as(const std::string& path, const HeaderInfo& header, const std::string& slot_layer) {
  auto doc = std::make_unique<psapi::PhotoshopFile>();
  {
    psapi::File in(path);
    psapi::ProgressCallback callback{};
    doc->read(in, callback);
  }
  psapi::LayerInfo* li = layer_info_of(*doc, header.depth);
  if (!li || li->m_LayerRecords.empty()) {
    throw PsdError(ErrorCode::no_design_slot, "The template has no layers (only a flattened background), so it has no @design slot");
  }
  auto infos = scan_records(*li, header.depth == 32);
  return std::make_unique<Document<T>>(path, header, std::move(doc), std::move(infos), slot_layer);
}

}  // namespace

HeaderInfo read_header(const std::string& path, const Limits& limits) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) throw PsdError(ErrorCode::file_not_found, "Template file not found: " + path);
  HeaderInfo h;
  h.file_bytes = fs::file_size(path, ec);
  if (ec) throw PsdError(ErrorCode::file_not_found, "Can't read the template file: " + path);
  if (h.file_bytes > limits.max_bytes) {
    throw PsdError(ErrorCode::too_large, "Template is " + std::to_string(h.file_bytes) + " bytes, over the " +
                                             std::to_string(limits.max_bytes) + "-byte limit");
  }
  std::ifstream f(path, std::ios::binary);
  unsigned char b[26];
  if (!f || !f.read(reinterpret_cast<char*>(b), sizeof b) || std::memcmp(b, "8BPS", 4) != 0) {
    throw PsdError(ErrorCode::not_a_psd, "Not a Photoshop document (PSD/PSB): " + path);
  }
  h.version = be16(b + 4);
  h.channels = be16(b + 12);
  h.height = be32(b + 14);
  h.width = be32(b + 18);
  h.depth = be16(b + 22);
  h.color_mode = be16(b + 24);
  if ((h.version != 1 && h.version != 2) || h.width == 0 || h.height == 0) {
    throw PsdError(ErrorCode::not_a_psd, "Not a valid Photoshop document header: " + path);
  }
  if (h.color_mode != 3) {
    throw PsdError(ErrorCode::unsupported_color_mode,
                   std::string("The template is in ") + color_mode_name(h.color_mode) +
                       " mode; only RGB is supported (Image > Mode > RGB Color)");
  }
  if (h.depth != 8 && h.depth != 16 && h.depth != 32) {
    throw PsdError(ErrorCode::unsupported_color_mode, "Unsupported bit depth " + std::to_string(h.depth));
  }
  if (h.width > limits.max_edge || h.height > limits.max_edge) {
    throw PsdError(ErrorCode::too_large, "Template is " + std::to_string(h.width) + "x" + std::to_string(h.height) +
                                             " px, over the " + std::to_string(limits.max_edge) + " px limit");
  }
  return h;
}

std::unique_ptr<PsdDocument> PsdDocument::open(const std::string& path, const Limits& limits,
                                               const std::string& slot_layer) {
  init_libraries();
  const HeaderInfo h = read_header(path, limits);
  try {
    switch (h.depth) {
      case 8: return open_as<psapi::bpp8_t>(path, h, slot_layer);
      case 16: return open_as<psapi::bpp16_t>(path, h, slot_layer);
      default: return open_as<psapi::bpp32_t>(path, h, slot_layer);
    }
  } catch (const PsdError&) {
    throw;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (const std::exception& ex) {
    throw PsdError(ErrorCode::internal, "Couldn't parse the template: " + tidy_library_message(ex.what()));
  }
}

}  // namespace psdnative
