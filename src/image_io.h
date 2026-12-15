// Image file I/O for the core, via OpenImageIO (which PhotoshopAPI already links). No
// PhotoshopAPI, no Node.
#pragma once

#include <cstdint>
#include <string>

#include "core_types.h"
#include "fit.h"

namespace psdnative {

// Decode artwork (PNG, JPEG or WebP) into straight RGBA floats, sRGB-encoded, with EXIF
// orientation applied. Throws PsdError: file_not_found, too_large (limits), artwork_invalid.
ImageF read_artwork(const std::string& path, const Limits& limits);

// Write straight-alpha 8-bit RGBA as PNG (psd_cli output).
void write_png_rgba8(const std::string& path, const uint8_t* rgba, uint32_t width, uint32_t height);

// Read a PNG as straight RGBA floats without any of the checks above (tests and tools).
ImageF read_png_straight(const std::string& path);

}  // namespace psdnative
