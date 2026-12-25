// An editable PSD/PSB that keeps everything it doesn't understand. The file is split into its
// sections, layer records and tagged blocks, and each piece is kept as the bytes it was read from;
// an edit replaces only the pieces it changes. So layer effects, text, vector data, adjustment
// settings, guides, metadata, ... survive a save exactly. Pure C++: no PhotoshopAPI (which drops
// what it can't parse, see docs/photoshopapi-notes.md), no Node.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "composite.h"
#include "core_types.h"
#include "fit.h"

namespace psdnative {

// A piece of a shared, immutable buffer: copying a document copies no pixel data.
struct Bytes {
  std::shared_ptr<const std::vector<uint8_t>> owner;
  size_t offset = 0;
  size_t size = 0;

  Bytes() = default;
  explicit Bytes(std::vector<uint8_t> v)
      : owner(std::make_shared<const std::vector<uint8_t>>(std::move(v))), size(owner->size()) {}
  const uint8_t* data() const { return owner ? owner->data() + offset : nullptr; }
  Bytes slice(size_t from, size_t count) const {
    Bytes b = *this;
    b.offset += from;
    b.size = count;
    return b;
  }
};

// Output as a list of pieces, so a large file is never assembled in memory just to be written.
class Rope {
 public:
  void add(Bytes b) {
    size_ += b.size;
    if (b.size) parts_.push_back(std::move(b));
  }
  void add(Rope r) {
    size_ += r.size_;
    for (auto& p : r.parts_) parts_.push_back(std::move(p));
  }
  size_t size() const { return size_; }
  const std::vector<Bytes>& parts() const { return parts_; }
  std::vector<uint8_t> flatten() const;

 private:
  std::vector<Bytes> parts_;
  size_t size_ = 0;
};

struct RawBlock {
  std::string key;       // "luni", "lsct", ...
  Bytes raw;             // the whole block: signature, key, length, data, padding
  size_t data_at = 0;    // where its data starts in `raw`
  size_t data_size = 0;
  const uint8_t* data() const { return raw.data() + data_at; }
};

struct RawChannel {
  int16_t id = 0;  // 0, 1, 2 = R, G, B; -1 alpha; -2, -3 masks
  Bytes data;      // compression marker + data
};

struct RawRecord {
  int32_t top = 0, left = 0, bottom = 0, right = 0;
  std::vector<RawChannel> channels;
  std::string blend = "norm";
  uint8_t opacity = 255, clipping = 0, flags = 0, filler = 0;
  Bytes mask, ranges, name;  // `name`: Pascal string with its length and padding
  std::vector<RawBlock> blocks;
  Bytes tail;  // anything after the last block that could be read

  const RawBlock* find(const char* key) const;
  void set_block(const char* key, std::vector<uint8_t> data);
};

struct RawLayer {
  uint32_t id = 0;  // our handle; unrelated to Photoshop's layer ID
  RawRecord record;
  bool group = false;
  RawRecord divider;               // group: the hidden record that closes it
  std::vector<RawLayer> children;  // group: top of the panel first
};

// What an edit changes; unset fields stay as they are.
struct LayerEdit {
  std::optional<std::string> name, blend_mode;
  std::optional<double> opacity, fill;  // 0..1
  std::optional<bool> visible, clipped, locked;
  std::optional<int32_t> x, y;
};

struct LayerInfoView {
  uint32_t id = 0, parent = 0;  // parent 0: the document
  uint32_t index = 0;           // place in its parent, 0 = top
  std::string name, type, blend_mode;
  int32_t x = 0, y = 0;
  uint32_t width = 0, height = 0;
  double opacity = 1, fill = 1;
  bool visible = true, clipped = false, locked = false;
  std::vector<uint32_t> children;
};

class RawPsd {
 public:
  static RawPsd parse(std::vector<uint8_t> file);  // throws PsdError
  static RawPsd create(uint32_t width, uint32_t height, uint16_t depth, bool psb);

  uint16_t version() const { return version_; }
  uint32_t width() const { return width_; }
  uint32_t height() const { return height_; }
  uint16_t depth() const { return depth_; }
  bool edited() const { return edited_; }
  bool empty() const { return layers_.empty(); }
  const Bytes& original() const { return original_; }

  std::vector<uint32_t> roots() const;
  LayerInfoView info(uint32_t id) const;               // throws layer_not_found
  uint32_t find(const std::string& path) const;        // 0: none
  void check_parent(uint32_t parent) const;            // 0 or a group; throws otherwise

  // All of these throw PsdError and leave the document as it was when they fail.
  void edit(uint32_t id, const LayerEdit& edit);
  void remove(uint32_t id);
  void move(uint32_t id, uint32_t parent, uint32_t index);  // index past the end = bottom
  uint32_t add_group(const LayerEdit& edit, uint32_t parent, uint32_t index);
  uint32_t add_pixels(RawRecord pixels, const LayerEdit& edit, uint32_t parent, uint32_t index);

  // Everything up to the merged image, which is the file's last section. `layer_count_at` receives
  // the offset of the layer count (see merged()). Unedited documents with layers come out byte for byte.
  Rope serialize(size_t* layer_count_at = nullptr) const;

  // The merged image section for a render of this document. Adds a transparency channel when the
  // render needs one and the file has none: then `add_alpha` is set, and the header's channel count
  // (offset 12) must go up by one and the layer count be negated.
  Rope merged(const Canvas& canvas, bool& add_alpha) const;
  uint16_t channels() const { return channels_; }
  int16_t layer_count() const;

 private:
  RawLayer* locate(uint32_t id, std::vector<RawLayer>** siblings = nullptr, uint32_t* parent = nullptr);
  const RawLayer* locate(uint32_t id, const std::vector<RawLayer>** siblings = nullptr, uint32_t* parent = nullptr) const;
  uint32_t insert(RawLayer layer, uint32_t parent, uint32_t index);
  void apply(RawLayer& layer, const LayerEdit& edit) const;
  uint32_t new_layer_id();
  void parse_layers(const Bytes& body);
  void adopt_background();
  void use_layers_block();
  Bytes updated_resources() const;

  uint16_t version_ = 1, channels_ = 3, depth_ = 8;
  uint32_t width_ = 0, height_ = 0;
  Bytes original_, color_data_, resources_;
  Bytes main_layer_info_;       // 16/32-bit: the (normally empty) layer info outside the Lr16/Lr32 block
  Bytes layer_padding_;         // after the last channel, unedited documents
  Bytes global_mask_;           // with its length
  std::vector<RawBlock> globals_;
  Bytes globals_tail_;
  int layers_block_ = -1;       // index in globals_ of the block holding the layers, or -1
  bool rebuilt_block_ = false;  // that block was made here, not read
  bool merged_alpha_ = false;
  Bytes merged_;
  std::vector<RawLayer> layers_;  // top of the panel first
  uint32_t next_id_ = 1;
  bool edited_ = false, restructured_ = false;
};

// A pixel layer's channels from an image: RLE at 8 bits, ZIP at 16 and 32 (32-bit is linear light).
RawRecord encode_pixels(RowSource& image, uint16_t depth, uint16_t version);

// A name in the public API ("color-burn") for a Photoshop blend key, and back ("" = unknown).
std::string blend_name(const std::string& key);
std::string blend_key(const std::string& name);

}  // namespace psdnative
