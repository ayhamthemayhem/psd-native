#include "pipeline.h"

#include <chrono>

#include "composite.h"
#include "errors.h"
#include "image_io.h"
#include "psd_document.h"

namespace psdnative {

namespace {

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

}  // namespace

const char* photoshopapi_version() { return PSD_PHOTOSHOPAPI_VERSION; }

InspectResult inspect(const std::string& template_path, const Limits& limits) {
  auto doc = PsdDocument::open(template_path, limits);
  InspectResult r;
  r.width = doc->header().width;
  r.height = doc->header().height;
  r.bit_depth = doc->header().depth;
  r.slots = doc->slots();
  // Build the tree (no pixels) for the warnings it collects, then add the ones compositing would.
  const std::vector<Node> tree = doc->composite_tree({}, r.warnings);
  collect_blend_warnings(tree, r.warnings);
  return r;
}

RenderResult render(const RenderRequest& req) {
  RenderResult out;
  auto t0 = Clock::now();
  auto doc = PsdDocument::open(req.template_path, req.limits, req.slot_layer);
  const auto& slots = doc->slots();
  if (slots.empty() && req.require_slot) {
    throw PsdError(ErrorCode::no_design_slot,
                   "The template has no smart object named \"@design\" or \"@design:<name>\"");
  }
  for (const auto& [name, input] : req.slots) {
    bool found = false;
    for (const auto& s : slots) found = found || s.name == name;
    if (!found) throw PsdError(ErrorCode::slot_not_found, "The template has no \"" + name + "\" slot");
  }
  out.load_ms = ms_since(t0);

  t0 = Clock::now();
  for (const auto& [name, input] : req.slots) {
    const ImageF art = read_artwork(input.artwork_path, req.limits);
    const std::array<float, 4> bg{input.background[0] / 255.0f, input.background[1] / 255.0f,
                                  input.background[2] / 255.0f, input.background[3] / 255.0f};
    doc->replace(name, art, input.fit, bg);
  }
  if (req.self_replace) doc->rerender_smart_objects();
  out.replace_ms = ms_since(t0);

  t0 = Clock::now();
  const auto tree = doc->composite_tree(req.hide_layers, out.warnings);
  const Canvas canvas = composite(doc->header().width, doc->header().height, tree, out.warnings);
  out.rgba = to_rgba8(canvas, doc->linear());
  out.width = canvas.width;
  out.height = canvas.height;
  out.composite_ms = ms_since(t0);
  return out;
}

}  // namespace psdnative
