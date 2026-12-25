// A loaded PSD/PSB template. The only part of the addon that includes PhotoshopAPI; this header
// doesn't, so the rest of the core and the Node glue never see it.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include "composite.h"
#include "core_types.h"
#include "fit.h"

namespace psdnative {

struct HeaderInfo {
  uint16_t version = 1;  // 1 = PSD, 2 = PSB
  uint16_t channels = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint16_t depth = 8;
  uint16_t color_mode = 3;  // 3 = RGB
  uint64_t file_bytes = 0;
};

// Check the file and its 26-byte header against the limits without decoding anything.
// Throws PsdError: file_not_found, too_large, not_a_psd, unsupported_color_mode.
HeaderInfo read_header(const std::string& path, const Limits& limits);

class PsdDocument {
 public:
  // read_header() and then a full parse. Throws PsdError.
  // `slot_layer` (internal: CLI and tests): a smart object with exactly this layer name is also
  // slot "default", for templates whose design layer isn't named "@design".
  static std::unique_ptr<PsdDocument> open(const std::string& path, const Limits& limits,
                                           const std::string& slot_layer = {});

  // A document psd-node has just written (edit.cc), from a file or from memory; the merged image at its
  // end may be missing. It is drawn as Photoshop shows it: "@design" and "@hide" names mean nothing.
  static std::unique_ptr<PsdDocument> open_saved(std::variant<std::string, std::vector<uint8_t>> source,
                                                 const HeaderInfo& header);

  virtual ~PsdDocument() = default;

  virtual const HeaderInfo& header() const = 0;

  // 32-bit documents hold linear values; 8/16-bit hold sRGB-encoded values.
  virtual bool linear() const = 0;

  // Smart objects named "@design" or "@design:<name>", top of the panel first.
  // Throws PsdError(smart_object_linked) if one links to an external file.
  virtual const std::vector<Slot>& slots() const = 0;

  // Replace every smart object in slot `name` with `artwork` fitted to that smart object's original
  // size, keeping its transform and warp. Other smart objects that share the slot's content
  // (Photoshop "instances", e.g. a reflection) are replaced too, as Photoshop does. The warp is
  // rendered here, so the cost lands in replaceMs. `artwork` is read once per distinct smart object
  // size. Throws PsdError(slot_not_found), and artwork_invalid if the artwork fails to decode.
  virtual void replace(const std::string& name, RowSource& artwork, FitMode fit,
                       const std::array<float, 4>& background) = 0;

  // Golden tests: render every smart object not yet replaced from its own embedded content, the
  // way replace() renders artwork, so the result can be checked against Photoshop's composite.
  virtual void rerender_smart_objects() = 0;

  // The layer tree for composite(), bottom first. Pixels are fetched lazily from this document,
  // which must outlive the composite() call. Adds template warnings for every layer that will be
  // drawn. `hide_layers` are full layer paths; layers named "@hide..." are always hidden.
  virtual std::vector<Node> composite_tree(const std::vector<std::string>& hide_layers,
                                           std::vector<Warning>& warnings) = 0;
};

}  // namespace psdnative
