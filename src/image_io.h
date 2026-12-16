// Image file I/O for the core, via OpenImageIO (which PhotoshopAPI already links). No
// PhotoshopAPI, no Node.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "core_types.h"
#include "fit.h"

namespace psdnative {

// Open artwork (PNG, JPEG or WebP) for fitting: checks the file, its size, format and dimensions
// against `limits` before decoding anything, then decodes rows as fit_artwork() asks for them.
// Rows are straight RGBA floats, sRGB-encoded, EXIF orientation applied. Throws PsdError:
// file_not_found, too_large (limits), artwork_invalid (also later, from read_rows()).
std::unique_ptr<RowSource> open_artwork(const std::string& path, const Limits& limits);

// The same, decoded whole into memory (tools and tests).
ImageF read_artwork(const std::string& path, const Limits& limits);

// Write straight-alpha 8-bit RGBA as PNG (psd_cli output).
void write_png_rgba8(const std::string& path, const uint8_t* rgba, uint32_t width, uint32_t height);

// Read a PNG as straight RGBA floats without any of the checks above (tests and tools).
ImageF read_png_straight(const std::string& path);

}  // namespace psdnative
