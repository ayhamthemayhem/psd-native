#include "edit.h"

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include "composite.h"
#include "errors.h"
#include "image_io.h"
#include "psd_document.h"

namespace psdnative {

namespace {

namespace fs = std::filesystem;

HeaderInfo header_of(const RawPsd& doc) {
  HeaderInfo h;
  h.version = doc.version();
  h.channels = doc.channels();
  h.width = doc.width();
  h.height = doc.height();
  h.depth = doc.depth();
  return h;
}

[[noreturn]] void write_failed(const std::string& path) {
  throw PsdError(ErrorCode::write_failed, "Couldn't write the file: " + path);
}

// Deletes the temporary file unless it was moved into place.
struct TempFile {
  fs::path path;
  bool keep = false;
  ~TempFile() {
    std::error_code ec;
    if (!keep) fs::remove(path, ec);
  }
};

class RgbaRows final : public RowSource {
 public:
  RgbaRows(const std::vector<uint8_t>& px, uint32_t w, uint32_t h) : px_(px), w_(w), h_(h) {}
  uint32_t width() const override { return w_; }
  uint32_t height() const override { return h_; }
  void read_rows(uint32_t y, uint32_t count, float* out) override {
    const uint8_t* src = px_.data() + size_t(y) * w_ * 4;
    for (size_t i = 0; i < size_t(count) * w_ * 4; ++i) out[i] = src[i] / 255.0f;
  }

 private:
  const std::vector<uint8_t>& px_;
  uint32_t w_, h_;
};

}  // namespace

RawPsd open_editable(const std::string& path, const Limits& limits) {
  const HeaderInfo h = read_header(path, limits);
  std::vector<uint8_t> bytes(size_t(h.file_bytes));
  std::ifstream in(path, std::ios::binary);
  if (!in || !in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()))) {
    throw PsdError(ErrorCode::file_not_found, "Can't read the document: " + path);
  }
  return RawPsd::parse(std::move(bytes));
}

RenderResult render_editable(const RawPsd& doc) {
  using Clock = std::chrono::steady_clock;
  const auto ms = [](Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); };
  RenderResult out;
  out.width = doc.width();
  out.height = doc.height();
  if (doc.empty()) {
    out.rgba.assign(size_t(doc.width()) * doc.height() * 4, 0);
    return out;
  }
  auto t = Clock::now();
  const auto parsed = PsdDocument::open_saved(doc.serialize().flatten(), header_of(doc));
  out.load_ms = ms(t);
  t = Clock::now();
  const auto tree = parsed->composite_tree({}, out.warnings);
  out.rgba = to_rgba8(composite(doc.width(), doc.height(), tree, out.warnings), parsed->linear());
  out.composite_ms = ms(t);
  return out;
}

std::vector<Warning> save_editable(const RawPsd& doc, const std::string& path) {
  if (doc.empty()) throw PsdError(ErrorCode::unsupported_edit, "A document needs at least one layer to be saved");
  std::error_code ec;
  fs::path target(path);
  if (fs::exists(target, ec)) {  // follow a symlink instead of replacing it
    const fs::path real = fs::canonical(target, ec);
    if (!ec) target = real;
    if (!fs::is_regular_file(target, ec)) write_failed(path);
  }
  static std::atomic<unsigned> counter{0};
  TempFile temp;
  temp.path = target;
  temp.path += ".psd-node-" + std::to_string(::getpid()) + "-" + std::to_string(counter++) + ".tmp";

  std::vector<Warning> warnings;
  auto append = [&](std::ostream& f, const Rope& rope) {
    for (const auto& p : rope.parts()) f.write(reinterpret_cast<const char*>(p.data()), std::streamsize(p.size));
  };
  size_t count_at = 0;
  {
    Rope rope;
    if (doc.edited()) {
      rope = doc.serialize(&count_at);
    } else {
      rope.add(doc.original());
    }
    std::ofstream f(temp.path, std::ios::binary | std::ios::trunc);
    if (f) append(f, rope);
    f.close();
    if (!f) write_failed(path);
  }
  if (doc.edited()) {
    Canvas canvas;
    {
      const auto parsed = PsdDocument::open_saved(temp.path.string(), header_of(doc));
      const auto tree = parsed->composite_tree({}, warnings);
      canvas = composite(doc.width(), doc.height(), tree, warnings);
    }
    bool add_alpha = false;
    const Rope merged = doc.merged(canvas, add_alpha);
    std::fstream f(temp.path, std::ios::binary | std::ios::in | std::ios::out);
    if (add_alpha) {
      auto put16 = [&](size_t at, uint16_t v) {
        const char b[2] = {char(v >> 8), char(v)};
        f.seekp(std::streamoff(at)).write(b, 2);
      };
      put16(12, uint16_t(doc.channels() + 1));
      put16(count_at, uint16_t(-doc.layer_count()));
    }
    f.seekp(0, std::ios::end);
    append(f, merged);
    f.close();
    if (!f) write_failed(path);
  }
  if (const auto st = fs::status(target, ec); !ec && fs::exists(st)) fs::permissions(temp.path, st.permissions(), ec);
  fs::rename(temp.path, target, ec);
  if (ec) write_failed(path);
  temp.keep = true;
  return warnings;
}

RawRecord load_image(const std::string& path, uint16_t depth, uint16_t version, const Limits& limits) {
  const auto image = open_artwork(path, limits);
  return encode_pixels(*image, depth, version);
}

RawRecord load_rgba(const std::vector<uint8_t>& rgba, uint32_t width, uint32_t height, uint16_t depth, uint16_t version) {
  RgbaRows rows(rgba, width, height);
  return encode_pixels(rows, depth, version);
}

}  // namespace psdnative
