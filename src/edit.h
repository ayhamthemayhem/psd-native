// Opening, drawing and saving editable documents (RawPsd): the operations behind openPsd().
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "core_types.h"
#include "raw_psd.h"

namespace psdnative {

RawPsd open_editable(const std::string& path, const Limits& limits);

// Draw the document as it is now, as Photoshop would show it: "@hide" names have no effect here.
RenderResult render_editable(const RawPsd& doc);

// Write the document. An unedited one is copied byte for byte. An edited one gets a new merged
// image. The file is written next to `path` and moved into place once it is complete (and, when
// edited, has been read back), so a failure never leaves half a file or loses the old one.
std::vector<Warning> save_editable(const RawPsd& doc, const std::string& path);

// A pixel layer's channels from an image file, or from 8-bit straight RGBA.
RawRecord load_image(const std::string& path, uint16_t depth, uint16_t version, const Limits& limits);
RawRecord load_rgba(const std::vector<uint8_t>& rgba, uint32_t width, uint32_t height, uint16_t depth, uint16_t version);

}  // namespace psdnative
