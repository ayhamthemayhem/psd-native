// Blend mode functions. Pure C++: no PhotoshopAPI, no Node.
//
// a = backdrop, b = layer (source), both straight (non-premultiplied) colour values in 0..1,
// gamma-encoded for 8/16-bit documents (Photoshop's default) and linear for 32-bit documents.
// The result is the blended colour before alpha compositing; composite.cc mixes it with the
// backdrop according to the backdrop's alpha and then does source-over.
#pragma once

#include <cstdint>
#include <string_view>

namespace psdnative {

enum class BlendMode : uint8_t {
  pass_through,  // groups only
  normal,
  dissolve,
  darken,
  multiply,
  color_burn,
  linear_burn,
  darker_color,
  lighten,
  screen,
  color_dodge,
  linear_dodge,
  lighter_color,
  overlay,
  soft_light,
  hard_light,
  vivid_light,
  linear_light,
  pin_light,
  hard_mix,
  difference,
  exclusion,
  subtract,
  divide,
  hue,
  saturation,
  color,
  luminosity,
};

std::string_view blend_mode_name(BlendMode mode) noexcept;

// True when composite.cc renders the mode itself. Anything else renders as normal and the
// caller adds a `blend_mode_unsupported` warning.
bool blend_mode_supported(BlendMode mode) noexcept;

// True for modes that work channel by channel.
bool blend_mode_separable(BlendMode mode) noexcept;

// Separable modes: one channel. Non-separable modes return b.
float blend_channel(BlendMode mode, float a, float b) noexcept;

// Any mode: one RGB pixel. out may alias a or b.
void blend_rgb(BlendMode mode, const float a[3], const float b[3], float out[3]) noexcept;

}  // namespace psdnative
