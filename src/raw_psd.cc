#include "raw_psd.h"

#include <libdeflate.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

#include "color.h"
#include "errors.h"

namespace psdnative {

namespace {

constexpr size_t kMaxDepth = 500;       // nested groups
constexpr int32_t kMaxOffset = 300000;  // PSB's largest coordinate

[[noreturn]] void damaged(const char* what) {
  throw PsdError(ErrorCode::internal, std::string("Couldn't parse the document: ") + what);
}
[[noreturn]] void unsupported(const std::string& message, const std::string& layer = {}) {
  throw PsdError(ErrorCode::unsupported_edit, message, layer);
}

// Bounds-checked big-endian reader over a Bytes.
class Reader {
 public:
  explicit Reader(Bytes b) : b_(std::move(b)) {}
  size_t pos() const { return pos_; }
  size_t left() const { return b_.size - pos_; }
  Bytes take(uint64_t n) {
    if (n > left()) damaged("the file is truncated or damaged");
    Bytes out = b_.slice(pos_, size_t(n));
    pos_ += size_t(n);
    return out;
  }
  Bytes since(size_t from) const { return b_.slice(from, pos_ - from); }
  uint64_t uint(int bytes) {
    const Bytes b = take(uint64_t(bytes));
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) v = (v << 8) | b.data()[i];
    return v;
  }
  uint8_t u8() { return uint8_t(uint(1)); }
  uint16_t u16() { return uint16_t(uint(2)); }
  uint32_t u32() { return uint32_t(uint(4)); }
  int32_t i32() { return int32_t(u32()); }
  std::string tag() {
    const Bytes b = take(4);
    return std::string(reinterpret_cast<const char*>(b.data()), 4);
  }
  bool at_signature(size_t skip = 0) const {
    if (left() < skip + 12) return false;
    const uint8_t* p = b_.data() + pos_ + skip;
    return std::memcmp(p, "8BIM", 4) == 0 || std::memcmp(p, "8B64", 4) == 0;
  }
  const uint8_t* peek() const { return b_.data() + pos_; }

 private:
  Bytes b_;
  size_t pos_ = 0;
};

struct Writer {
  std::vector<uint8_t> v;
  Writer& uint(uint64_t x, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) v.push_back(uint8_t(x >> (8 * i)));
    return *this;
  }
  Writer& tag(const std::string& s) {
    v.insert(v.end(), s.begin(), s.end());
    return *this;
  }
  Writer& zeros(size_t n) {
    v.insert(v.end(), n, 0);
    return *this;
  }
  Writer& pad(size_t to) { return zeros((to - v.size() % to) % to); }
  operator Bytes() { return Bytes(std::move(v)); }
};

// Tagged blocks whose length is 8 bytes in a PSB.
bool is_large_key(const std::string& k) {
  static const char* const keys[] = {"LMsk", "Lr16", "Lr32", "Layr", "Mt16", "Mt32", "Mtrn",
                                     "Alph", "FMsk", "lnk2", "FEid", "FXid", "PxSD", "cinf"};
  return std::any_of(std::begin(keys), std::end(keys), [&](const char* x) { return k == x; });
}

// Reads blocks until something that isn't one; `tail` gets the rest. `align`: padding after each.
std::vector<RawBlock> read_blocks(Reader& r, bool psb, size_t align, Bytes& tail) {
  std::vector<RawBlock> out;
  while (r.at_signature()) {
    const size_t start = r.pos();
    const bool sig64 = r.peek()[3] == '4';
    RawBlock b;
    // A length that doesn't fit ends the list: the rest is kept as it is.
    const std::string key(reinterpret_cast<const char*>(r.peek()) + 4, 4);
    const int width = psb && (sig64 || is_large_key(key)) ? 8 : 4;
    if (r.left() < size_t(8 + width)) break;
    uint64_t n = 0;
    for (int i = 0; i < width; ++i) n = (n << 8) | r.peek()[8 + i];
    if (n > r.left() - size_t(8 + width)) break;
    r.take(uint64_t(8 + width));
    b.key = key;
    b.data_at = size_t(8 + width);
    b.data_size = size_t(n);
    r.take(n);
    r.take(std::min<size_t>((align - size_t(n) % align) % align, r.left()));
    if (r.left() && !r.at_signature() && r.at_signature(1)) r.take(1);  // odd length, padded anyway
    b.raw = r.since(start);
    out.push_back(std::move(b));
  }
  tail = r.take(r.left());
  return out;
}

RawBlock make_block(const std::string& key, std::vector<uint8_t> data) {
  RawBlock b;
  b.key = key;
  b.data_at = 12;
  b.data_size = data.size();
  Writer w;
  w.tag("8BIM").tag(key).uint(data.size(), 4);
  w.v.insert(w.v.end(), data.begin(), data.end());
  b.raw = w;
  return b;
}

// --- text ---

std::string utf16_to_utf8(const uint8_t* p, size_t units) {
  std::string out;
  for (size_t i = 0; i < units; ++i) {
    uint32_t c = uint32_t(p[i * 2]) << 8 | p[i * 2 + 1];
    if (c >= 0xD800 && c < 0xDC00 && i + 1 < units) {
      const uint32_t d = uint32_t(p[i * 2 + 2]) << 8 | p[i * 2 + 3];
      if (d >= 0xDC00 && d < 0xE000) {
        c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00);
        ++i;
      }
    }
    if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
    if (c < 0x80) {
      out += char(c);
    } else if (c < 0x800) {
      out += char(0xC0 | c >> 6);
      out += char(0x80 | (c & 63));
    } else if (c < 0x10000) {
      out += char(0xE0 | c >> 12);
      out += char(0x80 | (c >> 6 & 63));
      out += char(0x80 | (c & 63));
    } else {
      out += char(0xF0 | c >> 18);
      out += char(0x80 | (c >> 12 & 63));
      out += char(0x80 | (c >> 6 & 63));
      out += char(0x80 | (c & 63));
    }
  }
  while (!out.empty() && out.back() == '\0') out.pop_back();
  return out;
}

// Input comes from JS strings, so it is valid UTF-8.
std::vector<uint32_t> code_points(const std::string& s) {
  std::vector<uint32_t> out;
  for (size_t i = 0; i < s.size();) {
    const uint8_t c = uint8_t(s[i]);
    const int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    uint32_t v = n == 1 ? c : c & (0xFF >> (n + 1));
    for (int k = 1; k < n && i + size_t(k) < s.size(); ++k) v = v << 6 | (uint8_t(s[i + size_t(k)]) & 63);
    out.push_back(v);
    i += size_t(n);
  }
  return out;
}

void set_name(RawRecord& r, const std::string& name) {
  Writer units;
  size_t count = 0;
  std::string ascii;  // the old name field; Photoshop shows the Unicode one
  for (uint32_t c : code_points(name)) {
    if (c >= 0x10000) {
      units.uint(0xD800 + ((c - 0x10000) >> 10), 2).uint(0xDC00 + ((c - 0x10000) & 0x3FF), 2);
      count += 2;
    } else {
      units.uint(c, 2);
      ++count;
    }
    if (ascii.size() < 31) ascii += c < 0x80 ? char(c) : '?';
  }
  Writer luni;
  luni.uint(count, 4);
  luni.v.insert(luni.v.end(), units.v.begin(), units.v.end());
  luni.pad(4);
  r.set_block("luni", std::move(luni.v));
  Writer pascal;
  pascal.uint(ascii.size(), 1).tag(ascii).pad(4);
  r.name = pascal;
}

std::string name_of(const RawRecord& r) {
  if (const RawBlock* b = r.find("luni"); b && b->data_size >= 4) {
    const uint8_t* p = b->data();
    const size_t units = size_t(p[0]) << 24 | size_t(p[1]) << 16 | size_t(p[2]) << 8 | p[3];
    if (units <= (b->data_size - 4) / 2) return utf16_to_utf8(p + 4, units);
  }
  if (r.name.size == 0) return {};
  std::string out;  // no Unicode name: keep ASCII, '?' for the rest
  for (size_t i = 1; i <= r.name.data()[0] && i < r.name.size; ++i) {
    out += r.name.data()[i] < 0x80 ? char(r.name.data()[i]) : '?';
  }
  return out;
}

// --- layer kinds ---

const RawBlock* section_of(const RawRecord& r) {
  const RawBlock* b = r.find("lsct");
  if (!b) b = r.find("lsdk");
  return b && b->data_size >= 4 ? b : nullptr;
}
uint32_t section_type(const RawRecord& r) {  // 0 none, 1 open group, 2 closed group, 3 divider
  const RawBlock* b = section_of(r);
  return b ? b->data()[3] : 0;
}

bool has_any(const RawRecord& r, std::initializer_list<const char*> keys) {
  return std::any_of(keys.begin(), keys.end(), [&](const char* k) { return r.find(k) != nullptr; });
}

const char* type_of(const RawLayer& l) {
  const RawRecord& r = l.record;
  if (l.group) return has_any(r, {"artb", "artd", "abdd"}) ? "artboard" : "group";
  if (has_any(r, {"TySh", "tySh"})) return "text";
  if (has_any(r, {"SoLd", "SoLE", "PlLd", "plLd"})) return "smart-object";
  const bool vector = has_any(r, {"vmsk", "vsms"});
  if (has_any(r, {"vscg"})) return "shape";
  if (has_any(r, {"SoCo", "GdFl", "PtFl"})) return vector ? "shape" : "fill";
  if (has_any(r, {"levl", "curv", "brit", "CgEd", "expA", "vibA", "hue ", "hue2", "blnc", "blwh", "phfl", "mixr",
                  "clrL", "nvrt", "post", "thrs", "grdm", "selc"})) {
    return "adjustment";
  }
  return "pixel";
}

std::string blend_of(const RawRecord& r) {
  if (const RawBlock* b = section_of(r); b && b->data_size >= 12) {
    return std::string(reinterpret_cast<const char*>(b->data()) + 8, 4);
  }
  return r.blend;
}

constexpr std::array<std::pair<const char*, const char*>, 28> kBlend{{
    {"pass", "pass-through"}, {"norm", "normal"},       {"diss", "dissolve"},     {"dark", "darken"},
    {"mul ", "multiply"},     {"idiv", "color-burn"},   {"lbrn", "linear-burn"},  {"dkCl", "darker-color"},
    {"lite", "lighten"},      {"scrn", "screen"},       {"div ", "color-dodge"},  {"lddg", "linear-dodge"},
    {"lgCl", "lighter-color"},{"over", "overlay"},      {"sLit", "soft-light"},   {"hLit", "hard-light"},
    {"vLit", "vivid-light"},  {"lLit", "linear-light"}, {"pLit", "pin-light"},    {"hMix", "hard-mix"},
    {"diff", "difference"},   {"smud", "exclusion"},    {"fsub", "subtract"},     {"fdiv", "divide"},
    {"hue ", "hue"},          {"sat ", "saturation"},   {"colr", "color"},        {"lum ", "luminosity"},
}};

// --- channel data ---

void pack_row(const uint8_t* src, size_t n, std::vector<uint8_t>& out) {
  for (size_t i = 0; i < n;) {
    size_t run = 1;
    while (i + run < n && run < 128 && src[i + run] == src[i]) ++run;
    if (run >= 3) {
      out.push_back(uint8_t(257 - run));
      out.push_back(src[i]);
      i += run;
      continue;
    }
    size_t end = i;  // literal bytes, up to the next run of 3
    while (end < n && end - i < 128 && !(end + 2 < n && src[end] == src[end + 1] && src[end] == src[end + 2])) ++end;
    out.push_back(uint8_t(end - i - 1));
    out.insert(out.end(), src + i, src + end);
    i = end;
  }
}

// PackBits rows with their lengths (2 bytes each in a PSD, 4 in a PSB).
struct PackedRows {
  Writer counts;
  std::vector<uint8_t> data;
  void add(const uint8_t* row, size_t n, uint16_t version) {
    const size_t before = data.size();
    pack_row(row, n, data);
    const size_t size = data.size() - before;
    if (version == 1 && size > 0xFFFF) {
      throw PsdError(ErrorCode::too_large, "A row of the image is too long for a PSD file; use the PSB format");
    }
    counts.uint(size, version == 1 ? 2 : 4);
  }
};

// One 0..1 value (sRGB-encoded, or already in the document's space) as `depth`-bit big-endian.
void put_sample(uint8_t* p, float v, uint16_t depth) {
  v = std::isfinite(v) ? v : 0.0f;
  if (depth == 8) {
    p[0] = uint8_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
  } else if (depth == 16) {
    const uint16_t x = uint16_t(std::lround(double(std::clamp(v, 0.0f, 1.0f)) * 65535.0));
    p[0] = uint8_t(x >> 8);
    p[1] = uint8_t(x);
  } else {
    uint32_t x;
    std::memcpy(&x, &v, 4);
    for (int i = 0; i < 4; ++i) p[i] = uint8_t(x >> (24 - 8 * i));
  }
}

std::vector<uint8_t> default_ranges() {
  std::vector<uint8_t> v;
  for (int i = 0; i < 10; ++i) v.insert(v.end(), {0, 0, 255, 255});
  return v;
}

RawRecord plain_record(const std::string& name, uint8_t flags) {
  RawRecord r;
  r.flags = flags;
  r.ranges = Bytes(default_ranges());
  set_name(r, name);
  return r;
}

RawRecord read_record(Reader& r, bool psb, std::vector<uint64_t>& sizes) {
  RawRecord out;
  out.top = r.i32();
  out.left = r.i32();
  out.bottom = r.i32();
  out.right = r.i32();
  const uint16_t n = r.u16();
  if (n > 100) damaged("a layer has too many channels");
  for (uint16_t i = 0; i < n; ++i) {
    RawChannel c;
    c.id = int16_t(r.u16());
    sizes.push_back(r.uint(psb ? 8 : 4));
    out.channels.push_back(std::move(c));
  }
  if (r.tag() != "8BIM") damaged("a layer record is damaged");
  out.blend = r.tag();
  out.opacity = r.u8();
  out.clipping = r.u8();
  out.flags = r.u8();
  out.filler = r.u8();
  Reader extra(r.take(r.u32()));
  if (extra.left() == 0) return out;
  out.mask = extra.take(extra.u32());
  out.ranges = extra.take(extra.u32());
  if (extra.left()) {
    const size_t len = size_t(extra.peek()[0]) + 1;
    out.name = extra.take(std::min((len + 3) / 4 * 4, extra.left()));
  }
  out.blocks = read_blocks(extra, psb, 1, out.tail);
  return out;
}

void write_record(const RawRecord& r, bool psb, Rope& records, Rope& pixels) {
  Rope extra;
  extra.add(Writer().uint(r.mask.size, 4));
  extra.add(r.mask);
  extra.add(Writer().uint(r.ranges.size, 4));
  extra.add(r.ranges);
  extra.add(r.name);
  for (const auto& b : r.blocks) extra.add(b.raw);
  extra.add(r.tail);

  Writer w;
  w.uint(uint32_t(r.top), 4).uint(uint32_t(r.left), 4).uint(uint32_t(r.bottom), 4).uint(uint32_t(r.right), 4);
  w.uint(r.channels.size(), 2);
  for (const auto& c : r.channels) {
    w.uint(uint16_t(c.id), 2).uint(c.data.size, psb ? 8 : 4);
    pixels.add(c.data);
  }
  w.tag("8BIM").tag(r.blend).uint(r.opacity, 1).uint(r.clipping, 1).uint(r.flags, 1).uint(r.filler, 1);
  // A record with no extra data at all (not even the two lengths) can't be told from one with
  // empty data; both read the same.
  w.uint(extra.size(), 4);
  records.add(w);
  records.add(std::move(extra));
}

template <typename F>
void each_record_bottom_up(const std::vector<RawLayer>& layers, const F& f) {
  for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
    if (it->group) {
      f(it->divider);
      each_record_bottom_up(it->children, f);
    }
    f(it->record);
  }
}

// Calls f(id, data, whole entry) for each image resource; false if the section can't be read.
template <typename F>
bool each_resource(const Bytes& section, const F& f) {
  Reader r(section);
  while (r.left() >= 12) {
    const size_t start = r.pos();
    r.take(4);
    const uint16_t id = r.u16();
    const size_t name = size_t(r.peek()[0]) + 1;
    if (r.left() < name + name % 2 + 4) return false;
    r.take(name + name % 2);
    const uint64_t n = r.u32();
    if (n > r.left()) return false;
    const Bytes data = r.take(n);
    r.take(std::min<size_t>(size_t(n % 2), r.left()));
    f(id, data, r.since(start));
  }
  return true;
}

void add_resource(Rope& out, uint16_t id, const std::vector<uint8_t>& data) {
  Writer w;
  w.tag("8BIM").uint(id, 2).uint(0, 2).uint(data.size(), 4);
  w.v.insert(w.v.end(), data.begin(), data.end());
  out.add(w.pad(2));
}

}  // namespace

std::vector<uint8_t> Rope::flatten() const {
  std::vector<uint8_t> out;
  out.reserve(size_);
  for (const auto& p : parts_) out.insert(out.end(), p.data(), p.data() + p.size);
  return out;
}

const RawBlock* RawRecord::find(const char* key) const {
  for (const auto& b : blocks) {
    if (b.key == key) return &b;
  }
  return nullptr;
}

void RawRecord::set_block(const char* key, std::vector<uint8_t> data) {
  RawBlock b = make_block(key, std::move(data));
  for (auto& x : blocks) {
    if (x.key == key) {
      x = std::move(b);
      return;
    }
  }
  blocks.push_back(std::move(b));
}

std::string blend_name(const std::string& key) {
  for (const auto& [k, n] : kBlend) {
    if (key == k) return n;
  }
  return {};
}
std::string blend_key(const std::string& name) {
  for (const auto& [k, n] : kBlend) {
    if (name == n) return k;
  }
  return {};
}

// --- reading ---

RawPsd RawPsd::parse(std::vector<uint8_t> file) {
  RawPsd d;
  d.original_ = Bytes(std::move(file));
  Reader r(d.original_);
  if (r.tag() != "8BPS") throw PsdError(ErrorCode::not_a_psd, "Not a Photoshop document (PSD/PSB)");
  d.version_ = r.u16();
  r.take(6);
  d.channels_ = r.u16();
  d.height_ = r.u32();
  d.width_ = r.u32();
  d.depth_ = r.u16();
  r.u16();  // colour mode: read_header() has checked that it's RGB
  if (d.version_ != 1 && d.version_ != 2) throw PsdError(ErrorCode::not_a_psd, "Not a Photoshop document (PSD/PSB)");
  if (d.channels_ < 3) damaged("an RGB document needs three channels");
  const bool psb = d.version_ == 2;
  d.color_data_ = r.take(r.u32());
  d.resources_ = r.take(r.u32());

  Reader section(r.take(r.uint(psb ? 8 : 4)));
  d.merged_ = r.take(r.left());
  Bytes body;
  if (section.left()) {
    const size_t start = section.pos();
    body = section.take(section.uint(psb ? 8 : 4));
    d.main_layer_info_ = section.since(start);
  }
  if (section.left() >= 4) {
    const size_t start = section.pos();
    section.take(section.u32());
    d.global_mask_ = section.since(start);
  }
  d.globals_ = read_blocks(section, psb, 4, d.globals_tail_);
  for (size_t i = 0; i < d.globals_.size() && body.size < 2; ++i) {
    const RawBlock& b = d.globals_[i];
    if ((b.key != "Lr16" && b.key != "Lr32") || b.data_size < 2) continue;
    d.layers_block_ = int(i);
    body = b.raw.slice(b.data_at, b.raw.size - b.data_at);
  }
  if (body.size >= 2) d.parse_layers(body);
  if (d.layers_.empty()) d.adopt_background();
  return d;
}

void RawPsd::parse_layers(const Bytes& body) {
  const bool psb = version_ == 2;
  Reader r(body);
  const int16_t count = int16_t(r.u16());
  merged_alpha_ = count < 0;
  std::vector<RawRecord> records;
  std::vector<uint64_t> sizes;
  for (int i = 0; i < std::abs(int(count)); ++i) records.push_back(read_record(r, psb, sizes));
  size_t k = 0;
  for (auto& rec : records) {
    for (auto& c : rec.channels) c.data = r.take(sizes[k++]);
  }
  layer_padding_ = r.take(r.left());

  // Records run bottom to top; a divider opens a group and its folder record, above, closes it.
  std::vector<std::vector<RawLayer>> open(1);
  std::vector<RawRecord> dividers;
  for (auto& rec : records) {
    const uint32_t section = section_type(rec);
    if (section == 3) {
      if (open.size() > kMaxDepth) damaged("groups are nested too deeply");
      dividers.push_back(std::move(rec));
      open.emplace_back();
      continue;
    }
    RawLayer l;
    l.id = next_id_++;
    if (section == 1 || section == 2) {
      if (dividers.empty()) damaged("a group has no beginning");
      l.group = true;
      l.divider = std::move(dividers.back());
      dividers.pop_back();
      l.children = std::move(open.back());
      open.pop_back();
      std::reverse(l.children.begin(), l.children.end());
    }
    l.record = std::move(rec);
    open.back().push_back(std::move(l));
  }
  if (!dividers.empty()) damaged("a group has no end");
  layers_ = std::move(open.front());
  std::reverse(layers_.begin(), layers_.end());
}

// A document with only a flattened image gets it as a "Background" layer, as in Photoshop. The
// merged section holds each channel in the same encoding as a layer's channel.
void RawPsd::adopt_background() {
  Reader r(merged_);
  if (r.left() < 2) return;
  const uint16_t compression = r.u16();
  const uint64_t row = uint64_t(width_) * depth_ / 8;
  RawRecord rec = plain_record("Background", 0x08);
  rec.bottom = int32_t(height_);
  rec.right = int32_t(width_);
  std::vector<Bytes> counts, data;
  if (compression == 0) {
    for (int c = 0; c < 3; ++c) data.push_back(r.take(row * height_));
  } else if (compression == 1) {
    const int width = version_ == 1 ? 2 : 4;
    std::vector<uint64_t> total(3, 0);
    for (uint16_t c = 0; c < channels_; ++c) {
      const Bytes b = r.take(uint64_t(height_) * uint64_t(width));
      if (c >= 3) continue;
      Reader rows(b);
      for (uint32_t y = 0; y < height_; ++y) total[c] += rows.uint(width);
      counts.push_back(b);
    }
    for (int c = 0; c < 3; ++c) data.push_back(r.take(total[size_t(c)]));
  } else {
    unsupported("The document has no layers and its flattened image is ZIP-compressed, which isn't supported");
  }
  for (size_t c = 0; c < 3; ++c) {
    Rope ch;
    ch.add(Writer().uint(compression, 2));
    if (!counts.empty()) ch.add(counts[c]);
    ch.add(data[c]);
    rec.channels.push_back({int16_t(c), Bytes(ch.flatten())});
  }
  RawLayer l;
  l.id = next_id_++;
  l.record = std::move(rec);
  layers_.push_back(std::move(l));
  if (depth_ != 8) use_layers_block();
  // Not an edit: until something else changes, saving writes the file as it was.
}

RawPsd RawPsd::create(uint32_t width, uint32_t height, uint16_t depth, bool psb) {
  RawPsd d;
  d.version_ = psb ? 2 : 1;
  d.width_ = width;
  d.height_ = height;
  d.depth_ = depth;
  d.channels_ = 3;
  d.edited_ = d.restructured_ = true;
  Rope res;
  Writer dpi;  // 72 pixels per inch
  for (int i = 0; i < 2; ++i) dpi.uint(72u << 16, 4).uint(1, 2).uint(1, 2);
  add_resource(res, 1005, dpi.v);
  Writer v;  // version info: a real merged image, written and read by psd-node
  v.uint(1, 4).uint(1, 1);
  for (int i = 0; i < 2; ++i) {
    v.uint(8, 4);
    for (char c : std::string("psd-node")) v.uint(uint8_t(c), 2);
  }
  add_resource(res, 1057, v.uint(1, 4).v);
  d.resources_ = Bytes(res.flatten());
  d.global_mask_ = Writer().uint(0, 4);
  if (depth != 8) d.use_layers_block();
  return d;
}

// 16- and 32-bit documents keep their layers in an Lr16 / Lr32 block.
void RawPsd::use_layers_block() {
  const std::string key = depth_ == 16 ? "Lr16" : "Lr32";
  globals_.erase(std::remove_if(globals_.begin(), globals_.end(), [&](const RawBlock& b) { return b.key == key; }), globals_.end());
  main_layer_info_ = Writer().uint(0, version_ == 2 ? 8 : 4);
  if (!global_mask_.size) global_mask_ = Writer().uint(0, 4);
  layers_block_ = 0;
  // Its header is written by serialize(); this one is only there to say how long it is.
  RawBlock b;
  b.key = key;
  b.raw = Writer().tag("8BIM").tag(key).uint(0, version_ == 2 ? 8 : 4);
  b.data_at = b.raw.size;
  globals_.insert(globals_.begin(), std::move(b));
  rebuilt_block_ = true;
}

// --- looking up ---

namespace {
template <typename Layers, typename Layer>
Layer* locate_in(Layers& layers, uint32_t id, uint32_t parent_id, Layers** siblings, uint32_t* parent) {
  for (auto& l : layers) {
    if (l.id == id) {
      if (siblings) *siblings = &layers;
      if (parent) *parent = parent_id;
      return &l;
    }
    if (Layer* found = locate_in<Layers, Layer>(l.children, id, l.id, siblings, parent)) return found;
  }
  return nullptr;
}
[[noreturn]] void no_such_layer() {
  throw PsdError(ErrorCode::layer_not_found, "The layer is no longer in the document");
}
}  // namespace

RawLayer* RawPsd::locate(uint32_t id, std::vector<RawLayer>** siblings, uint32_t* parent) {
  RawLayer* l = locate_in<std::vector<RawLayer>, RawLayer>(layers_, id, 0, siblings, parent);
  if (!l) no_such_layer();
  return l;
}
const RawLayer* RawPsd::locate(uint32_t id, const std::vector<RawLayer>** siblings, uint32_t* parent) const {
  const RawLayer* l = locate_in<const std::vector<RawLayer>, const RawLayer>(layers_, id, 0, siblings, parent);
  if (!l) no_such_layer();
  return l;
}

std::vector<uint32_t> RawPsd::roots() const {
  std::vector<uint32_t> out;
  for (const auto& l : layers_) out.push_back(l.id);
  return out;
}

LayerInfoView RawPsd::info(uint32_t id) const {
  LayerInfoView v;
  const std::vector<RawLayer>* siblings = nullptr;
  const RawLayer* l = locate(id, &siblings, &v.parent);
  const RawRecord& r = l->record;
  v.id = id;
  v.index = uint32_t(l - siblings->data());
  v.name = name_of(r);
  v.type = type_of(*l);
  v.blend_mode = blend_name(blend_of(r));
  if (v.blend_mode.empty()) v.blend_mode = "normal";
  v.x = r.left;
  v.y = r.top;
  v.width = uint32_t(std::max<int64_t>(0, int64_t(r.right) - r.left));
  v.height = uint32_t(std::max<int64_t>(0, int64_t(r.bottom) - r.top));
  v.opacity = r.opacity / 255.0;
  const RawBlock* fill = r.find("iOpa");
  v.fill = fill && fill->data_size ? fill->data()[0] / 255.0 : 1.0;
  v.visible = !(r.flags & 0x02);
  v.clipped = r.clipping != 0;
  const RawBlock* lock = r.find("lspf");
  v.locked = lock && lock->data_size >= 4 && ((lock->data()[0] & 0x80) || (lock->data()[3] & 7) == 7);
  for (const auto& c : l->children) v.children.push_back(c.id);
  return v;
}

uint32_t RawPsd::find(const std::string& path) const {
  const std::function<uint32_t(const std::vector<RawLayer>&, const std::string&)> walk =
      [&](const std::vector<RawLayer>& layers, const std::string& prefix) -> uint32_t {
    for (const auto& l : layers) {
      const std::string p = prefix + name_of(l.record);
      if (p == path) return l.id;
      if (l.group && path.compare(0, p.size() + 1, p + "/") == 0) {
        if (const uint32_t id = walk(l.children, p + "/")) return id;
      }
    }
    return 0;
  };
  return walk(layers_, "");
}

void RawPsd::check_parent(uint32_t parent) const {
  if (parent && !locate(parent)->group) unsupported("The parent isn't a group", name_of(locate(parent)->record));
}

// --- editing ---

void RawPsd::apply(RawLayer& layer, const LayerEdit& e) const {
  RawRecord& r = layer.record;
  const std::string name = name_of(r);
  if (e.blend_mode) {
    const std::string key = blend_key(*e.blend_mode);
    if (key.empty()) unsupported("Unknown blend mode: " + *e.blend_mode, name);
    if (key == "pass" && !layer.group) unsupported("Only groups can use the pass-through blend mode", name);
    r.blend = key == "pass" ? "norm" : key;
    if (layer.group) {
      const RawBlock* old = section_of(r);
      const std::string block_key = old ? old->key : "lsct";
      std::vector<uint8_t> data(old->data(), old->data() + old->data_size);
      if (data.size() < 12) data.resize(12);
      std::memcpy(data.data() + 4, "8BIM", 4);
      std::memcpy(data.data() + 8, key.data(), 4);
      r.set_block(block_key.c_str(), std::move(data));
    }
  }
  if (e.x || e.y) {
    // Text, shapes and smart objects also hold their position in descriptors and paths.
    if (std::string(type_of(layer)) != "pixel" || has_any(r, {"vmsk", "vsms", "vogk"})) {
      unsupported("Only pixel layers without a vector mask can be moved", name);
    }
    const int64_t dx = e.x ? int64_t(*e.x) - r.left : 0, dy = e.y ? int64_t(*e.y) - r.top : 0;
    auto shifted = [&](int32_t v, int64_t by) {
      const int64_t s = int64_t(v) + by;
      if (s < -kMaxOffset || s > 2 * int64_t(kMaxOffset)) unsupported("The position is too far from the canvas", name);
      return int32_t(s);
    };
    // The pixel mask moves along, unless it's stored relative to the layer.
    if (r.mask.size >= 18 && !(r.mask.data()[17] & 1)) {
      Reader m(r.mask);
      Writer w;
      for (int i = 0; i < 4; ++i) w.uint(uint32_t(shifted(m.i32(), i % 2 ? dx : dy)), 4);
      w.v.insert(w.v.end(), r.mask.data() + 16, r.mask.data() + r.mask.size);
      r.mask = w;
    }
    r.top = shifted(r.top, dy);
    r.bottom = shifted(r.bottom, dy);
    r.left = shifted(r.left, dx);
    r.right = shifted(r.right, dx);
  }
  if (e.name) set_name(r, *e.name);
  if (e.opacity) r.opacity = uint8_t(std::lround(*e.opacity * 255));
  if (e.fill) r.set_block("iOpa", {uint8_t(std::lround(*e.fill * 255)), 0, 0, 0});
  if (e.visible) r.flags = uint8_t(*e.visible ? r.flags & ~0x02 : r.flags | 0x02);
  if (e.clipped) r.clipping = *e.clipped ? 1 : 0;
  if (e.locked) {
    r.set_block("lspf", {uint8_t(*e.locked ? 0x80 : 0), 0, 0, 0});
    r.flags = uint8_t(*e.locked ? r.flags | 0x01 : r.flags & ~0x01);
  }
}

void RawPsd::edit(uint32_t id, const LayerEdit& e) {
  RawLayer* l = locate(id);
  RawLayer copy;  // so a failed edit changes nothing
  copy.group = l->group;
  copy.record = l->record;
  apply(copy, e);
  l->record = std::move(copy.record);
  edited_ = true;
}

void RawPsd::remove(uint32_t id) {
  std::vector<RawLayer>* siblings = nullptr;
  RawLayer* l = locate(id, &siblings);
  siblings->erase(siblings->begin() + (l - siblings->data()));
  edited_ = restructured_ = true;
}

void RawPsd::move(uint32_t id, uint32_t parent, uint32_t index) {
  std::vector<RawLayer>* siblings = nullptr;
  RawLayer* l = locate(id, &siblings);
  check_parent(parent);
  if (parent == id || (parent && locate_in<std::vector<RawLayer>, RawLayer>(l->children, parent, 0, nullptr, nullptr))) {
    unsupported("A group can't be moved into itself", name_of(l->record));
  }
  RawLayer moved = std::move(*l);
  siblings->erase(siblings->begin() + (l - siblings->data()));
  insert(std::move(moved), parent, index);
}

uint32_t RawPsd::insert(RawLayer layer, uint32_t parent, uint32_t index) {
  std::vector<RawLayer>& into = parent ? locate(parent)->children : layers_;
  const uint32_t id = layer.id;
  into.insert(into.begin() + ptrdiff_t(std::min<size_t>(index, into.size())), std::move(layer));
  edited_ = restructured_ = true;
  return id;
}

// Photoshop's own layer ID ('lyid'), unique in the document.
uint32_t RawPsd::new_layer_id() {
  uint32_t top = 0;
  each_record_bottom_up(layers_, [&](const RawRecord& r) {
    if (const RawBlock* b = r.find("lyid"); b && b->data_size >= 4) {
      top = std::max(top, Reader(b->raw.slice(b->data_at, 4)).u32());
    }
  });
  return top + 1;
}

uint32_t RawPsd::add_group(const LayerEdit& e, uint32_t parent, uint32_t index) {
  check_parent(parent);
  RawLayer l;
  l.group = true;
  l.record = plain_record("Group", 0x18);
  l.divider = plain_record("</Layer group>", 0x18);
  for (RawRecord* r : {&l.record, &l.divider}) {
    for (int c = -1; c < 3; ++c) r->channels.push_back({int16_t(c), Bytes(std::vector<uint8_t>{0, 0})});
  }
  l.record.set_block("lsct", Writer().uint(1, 4).tag("8BIMpass").v);
  l.divider.set_block("lsct", Writer().uint(3, 4).v);
  const uint32_t lyid = new_layer_id();
  l.divider.set_block("lyid", Writer().uint(lyid, 4).v);
  l.record.set_block("lyid", Writer().uint(lyid + 1, 4).v);
  apply(l, e);
  l.id = next_id_++;
  return insert(std::move(l), parent, index);
}

uint32_t RawPsd::add_pixels(RawRecord pixels, const LayerEdit& e, uint32_t parent, uint32_t index) {
  check_parent(parent);
  RawLayer l;
  l.record = plain_record("Layer", 0x08);
  l.record.channels = std::move(pixels.channels);
  l.record.right = pixels.right;
  l.record.bottom = pixels.bottom;
  l.record.set_block("lyid", Writer().uint(new_layer_id(), 4).v);
  apply(l, e);
  l.id = next_id_++;
  return insert(std::move(l), parent, index);
}

// --- writing ---

int16_t RawPsd::layer_count() const {
  size_t n = 0;
  each_record_bottom_up(layers_, [&](const RawRecord&) { ++n; });
  if (n > 32767) throw PsdError(ErrorCode::too_large, "The document has too many layers");
  return int16_t(merged_alpha_ ? -int(n) : int(n));
}

// The image resources, without what an edit makes wrong: the thumbnail, and (when layers were
// added, removed or moved) lists with one entry per layer. Photoshop makes them again.
Bytes RawPsd::updated_resources() const {
  Rope out;
  uint32_t top_id = 0;
  each_record_bottom_up(layers_, [&](const RawRecord& r) {
    if (const RawBlock* b = r.find("lyid"); b && b->data_size >= 4) top_id = std::max(top_id, Reader(b->raw.slice(b->data_at, 4)).u32());
  });
  const bool ok = each_resource(resources_, [&](uint16_t id, const Bytes& data, const Bytes& whole) {
    if (id == 1033 || id == 1036) return;  // thumbnail
    if (restructured_ && (id == 1024 || id == 1026 || id == 1069 || id == 1072)) return;
    std::vector<uint8_t> v(data.data(), data.data() + data.size);
    if (id == 1057 && v.size() >= 5) {
      v[4] = 1;  // the merged image is real
    } else if (id == 1044 && v.size() == 4) {  // seed for new layer IDs
      if (Reader(data).u32() >= top_id) return out.add(whole);
      v = Writer().uint(top_id, 4).v;
    } else {
      return out.add(whole);
    }
    add_resource(out, id, v);
  });
  return ok ? Bytes(out.flatten()) : resources_;
}

Rope RawPsd::serialize(size_t* layer_count_at) const {
  const bool psb = version_ == 2;
  const int wide = psb ? 8 : 4;
  Rope records, pixels, body;
  each_record_bottom_up(layers_, [&](const RawRecord& r) { write_record(r, psb, records, pixels); });
  body.add(Writer().uint(uint16_t(layer_count()), 2));
  body.add(std::move(records));
  body.add(std::move(pixels));
  if (edited_ || rebuilt_block_) {
    body.add(Writer().zeros((4 - body.size() % 4) % 4));
  } else {
    body.add(layer_padding_);
  }

  Rope section;
  size_t count_at = 0;
  if (layers_block_ < 0) {
    section.add(Writer().uint(body.size(), wide));
    count_at = section.size();
    section.add(std::move(body));
  } else {
    section.add(main_layer_info_);
  }
  if (global_mask_.size) {
    section.add(global_mask_);
  } else if (edited_) {
    section.add(Writer().uint(0, 4));
  }
  for (size_t i = 0; i < globals_.size(); ++i) {
    const RawBlock& b = globals_[i];
    if (int(i) != layers_block_) {
      section.add(b.raw);
      continue;
    }
    if (edited_ || rebuilt_block_) {
      section.add(Writer().tag("8BIM").tag(b.key).uint(body.size(), wide));
    } else {
      section.add(b.raw.slice(0, b.data_at));
    }
    count_at = section.size();
    section.add(std::move(body));
  }
  section.add(globals_tail_);

  const Bytes resources = edited_ ? updated_resources() : resources_;
  Rope out;
  out.add(Writer().tag("8BPS").uint(version_, 2).zeros(6).uint(channels_, 2).uint(height_, 4).uint(width_, 4).uint(depth_, 2).uint(3, 2));
  out.add(Writer().uint(color_data_.size, 4));
  out.add(color_data_);
  out.add(Writer().uint(resources.size, 4));
  out.add(resources);
  out.add(Writer().uint(section.size(), wide));
  if (layer_count_at) *layer_count_at = out.size() + count_at;
  out.add(std::move(section));
  if (!psb && out.size() > size_t(2) * 1024 * 1024 * 1024) {
    throw PsdError(ErrorCode::too_large, "The document is over 2 GB, the most a PSD file can hold");
  }
  return out;
}

Rope RawPsd::merged(const Canvas& canvas, bool& add_alpha) const {
  bool transparent = false;
  for (size_t i = 3; i < canvas.rgba.size() && !transparent; i += 4) transparent = canvas.rgba[i] < 1.0f;
  // Alpha channels the user saved in the document come after RGB and the merged transparency.
  const size_t known = merged_alpha_ ? 4 : 3;
  const size_t extras = channels_ > known ? channels_ - known : 0;
  add_alpha = transparent && !merged_alpha_ && extras == 0;
  const size_t planes = merged_alpha_ || add_alpha ? 4 : 3;

  const size_t row = size_t(width_) * depth_ / 8;
  uint16_t compression = depth_ == 32 ? 0 : 1;
  Bytes extra_counts, extra_data;
  if (extras) {  // copied as they are, so the section keeps its compression
    Reader r(merged_);
    compression = r.u16();
    if (compression > 1) unsupported("The document's saved alpha channels are ZIP-compressed, which isn't supported");
    if (compression == 0) {
      r.take(uint64_t(row) * height_ * known);
      extra_data = r.take(uint64_t(row) * height_ * extras);
    } else {
      const int w = version_ == 1 ? 2 : 4;
      uint64_t before = 0, after = 0;
      Reader first(r.take(uint64_t(height_) * known * size_t(w)));
      while (first.left()) before += first.uint(w);
      extra_counts = r.take(uint64_t(height_) * extras * size_t(w));
      Reader rest(extra_counts);
      while (rest.left()) after += rest.uint(w);
      r.take(before);
      extra_data = r.take(after);
    }
  }

  PackedRows packed;
  std::vector<uint8_t> line(row);
  for (size_t c = 0; c < planes; ++c) {
    for (uint32_t y = 0; y < height_; ++y) {
      const float* src = canvas.rgba.data() + size_t(y) * width_ * 4;
      for (uint32_t x = 0; x < width_; ++x, src += 4) {
        // Photoshop stores the merged colours blended onto white.
        const float v = c == 3 ? src[3] : src[c] * src[3] + (1.0f - src[3]);
        put_sample(line.data() + size_t(x) * depth_ / 8, v, depth_);
      }
      if (compression == 1) {
        packed.add(line.data(), row, version_);
      } else {
        packed.data.insert(packed.data.end(), line.begin(), line.end());
      }
    }
  }
  Rope out;
  out.add(Writer().uint(compression, 2));
  out.add(packed.counts);
  out.add(extra_counts);
  out.add(Bytes(std::move(packed.data)));
  out.add(extra_data);
  return out;
}

RawRecord encode_pixels(RowSource& image, uint16_t depth, uint16_t version) {
  const uint32_t w = image.width(), h = image.height();
  const size_t sample = depth / 8, row = size_t(w) * sample;
  std::array<PackedRows, 4> packed;
  std::array<std::vector<uint8_t>, 4> plain;
  std::vector<uint8_t> line(row);
  constexpr uint32_t kStrip = 64;
  std::vector<float> px(size_t(w) * std::min(h, kStrip) * 4);
  for (uint32_t y = 0; y < h; y += kStrip) {
    const uint32_t n = std::min(kStrip, h - y);
    image.read_rows(y, n, px.data());
    for (uint32_t k = 0; k < n; ++k) {
      for (size_t c = 0; c < 4; ++c) {
        const float* src = px.data() + size_t(k) * w * 4 + c;
        for (uint32_t x = 0; x < w; ++x, src += 4) {
          put_sample(line.data() + x * sample, depth == 32 && c < 3 ? srgb_to_linear(*src) : *src, depth);
        }
        if (depth == 8) {
          packed[c].add(line.data(), row, version);
        } else {
          plain[c].insert(plain[c].end(), line.begin(), line.end());
        }
      }
    }
  }
  RawRecord out;
  out.right = int32_t(w);
  out.bottom = int32_t(h);
  for (const int16_t id : {int16_t(-1), int16_t(0), int16_t(1), int16_t(2)}) {
    const size_t c = id < 0 ? 3 : size_t(id);
    std::vector<uint8_t> data;
    if (depth == 8) {
      data = {0, 1};
      data.insert(data.end(), packed[c].counts.v.begin(), packed[c].counts.v.end());
      data.insert(data.end(), packed[c].data.begin(), packed[c].data.end());
    } else {
      std::unique_ptr<libdeflate_compressor, void (*)(libdeflate_compressor*)> z(libdeflate_alloc_compressor(6),
                                                                                 libdeflate_free_compressor);
      if (!z) throw std::bad_alloc();
      data.resize(2 + libdeflate_zlib_compress_bound(z.get(), plain[c].size()));
      data[0] = 0;
      data[1] = 2;
      const size_t size = libdeflate_zlib_compress(z.get(), plain[c].data(), plain[c].size(), data.data() + 2, data.size() - 2);
      if (size == 0) throw PsdError(ErrorCode::internal, "Couldn't compress the layer's pixels");
      data.resize(2 + size);
      data.shrink_to_fit();
      plain[c] = {};
    }
    out.channels.push_back({id, Bytes(std::move(data))});
  }
  return out;
}

}  // namespace psdnative
