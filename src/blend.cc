#include "blend.h"

#include <algorithm>
#include <cmath>

namespace psdnative {

namespace {

inline float clamp01(float v) noexcept { return std::clamp(v, 0.0f, 1.0f); }

inline float color_dodge(float a, float b) noexcept {
  if (a <= 0.0f) return 0.0f;
  if (b >= 1.0f) return 1.0f;
  return std::min(1.0f, a / (1.0f - b));
}

inline float color_burn(float a, float b) noexcept {
  if (a >= 1.0f) return 1.0f;
  if (b <= 0.0f) return 0.0f;
  return 1.0f - std::min(1.0f, (1.0f - a) / b);
}

inline float hard_light(float a, float b) noexcept {
  return b <= 0.5f ? 2.0f * a * b : 1.0f - 2.0f * (1.0f - a) * (1.0f - b);
}

// Soft light as written in the spec (the W3C / PDF formulation).
inline float soft_light(float a, float b) noexcept {
  if (b <= 0.5f) return a - (1.0f - 2.0f * b) * a * (1.0f - a);
  const float d = a <= 0.25f ? ((16.0f * a - 12.0f) * a + 4.0f) * a : std::sqrt(a);
  return a + (2.0f * b - 1.0f) * (d - a);
}

// Non-separable helpers (W3C compositing spec, which follows Photoshop's luminosity weights).
inline float lum(const float c[3]) noexcept { return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]; }

inline void clip_color(float c[3]) noexcept {
  const float l = lum(c);
  const float n = std::min({c[0], c[1], c[2]});
  const float x = std::max({c[0], c[1], c[2]});
  if (n < 0.0f) {
    for (int i = 0; i < 3; ++i) c[i] = l + (c[i] - l) * l / (l - n);
  }
  if (x > 1.0f) {
    for (int i = 0; i < 3; ++i) c[i] = l + (c[i] - l) * (1.0f - l) / (x - l);
  }
}

inline void set_lum(const float c[3], float l, float out[3]) noexcept {
  const float d = l - lum(c);
  float t[3] = {c[0] + d, c[1] + d, c[2] + d};
  clip_color(t);
  out[0] = t[0];
  out[1] = t[1];
  out[2] = t[2];
}

inline float sat(const float c[3]) noexcept {
  return std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]});
}

inline void set_sat(const float c[3], float s, float out[3]) noexcept {
  int imax = 0, imin = 0;
  for (int i = 1; i < 3; ++i) {
    if (c[i] > c[imax]) imax = i;
    if (c[i] < c[imin]) imin = i;
  }
  if (imax == imin) {
    out[0] = out[1] = out[2] = 0.0f;
    return;
  }
  const int imid = 3 - imax - imin;
  const float cmax = c[imax], cmin = c[imin], cmid = c[imid];
  out[imid] = (cmid - cmin) * s / (cmax - cmin);
  out[imax] = s;
  out[imin] = 0.0f;
}

}  // namespace

std::string_view blend_mode_name(BlendMode mode) noexcept {
  switch (mode) {
    case BlendMode::pass_through: return "pass through";
    case BlendMode::normal: return "normal";
    case BlendMode::dissolve: return "dissolve";
    case BlendMode::darken: return "darken";
    case BlendMode::multiply: return "multiply";
    case BlendMode::color_burn: return "color burn";
    case BlendMode::linear_burn: return "linear burn";
    case BlendMode::darker_color: return "darker color";
    case BlendMode::lighten: return "lighten";
    case BlendMode::screen: return "screen";
    case BlendMode::color_dodge: return "color dodge";
    case BlendMode::linear_dodge: return "linear dodge (add)";
    case BlendMode::lighter_color: return "lighter color";
    case BlendMode::overlay: return "overlay";
    case BlendMode::soft_light: return "soft light";
    case BlendMode::hard_light: return "hard light";
    case BlendMode::vivid_light: return "vivid light";
    case BlendMode::linear_light: return "linear light";
    case BlendMode::pin_light: return "pin light";
    case BlendMode::hard_mix: return "hard mix";
    case BlendMode::difference: return "difference";
    case BlendMode::exclusion: return "exclusion";
    case BlendMode::subtract: return "subtract";
    case BlendMode::divide: return "divide";
    case BlendMode::hue: return "hue";
    case BlendMode::saturation: return "saturation";
    case BlendMode::color: return "color";
    case BlendMode::luminosity: return "luminosity";
  }
  return "unknown";
}

bool blend_mode_supported(BlendMode mode) noexcept {
  // Dissolve needs Photoshop's noise pattern; pass through only means something for groups.
  return mode != BlendMode::dissolve && mode != BlendMode::pass_through;
}

bool blend_mode_separable(BlendMode mode) noexcept {
  switch (mode) {
    case BlendMode::darker_color:
    case BlendMode::lighter_color:
    case BlendMode::hue:
    case BlendMode::saturation:
    case BlendMode::color:
    case BlendMode::luminosity:
      return false;
    default:
      return true;
  }
}

float blend_channel(BlendMode mode, float a, float b) noexcept {
  switch (mode) {
    case BlendMode::multiply: return a * b;
    case BlendMode::screen: return a + b - a * b;
    case BlendMode::overlay: return hard_light(b, a);
    case BlendMode::soft_light: return soft_light(a, b);
    case BlendMode::hard_light: return hard_light(a, b);
    case BlendMode::darken: return std::min(a, b);
    case BlendMode::lighten: return std::max(a, b);
    case BlendMode::linear_dodge: return std::min(a + b, 1.0f);
    case BlendMode::color_dodge: return color_dodge(a, b);
    case BlendMode::color_burn: return color_burn(a, b);
    case BlendMode::linear_burn: return std::max(a + b - 1.0f, 0.0f);
    case BlendMode::difference: return std::fabs(a - b);
    case BlendMode::exclusion: return a + b - 2.0f * a * b;
    case BlendMode::subtract: return std::max(a - b, 0.0f);
    case BlendMode::divide:
      if (b <= 0.0f) return a <= 0.0f ? 0.0f : 1.0f;
      return std::min(a / b, 1.0f);
    case BlendMode::vivid_light:
      // Photoshop tests the source first here: b = 0 gives 0 and b = 1 gives 1 whatever the backdrop
      // (unlike standalone color burn/dodge, which follow the W3C order). Measured on psd-tools'
      // blend-modes/vivid-light.psd.
      if (b <= 0.0f) return 0.0f;
      if (b >= 1.0f) return 1.0f;
      return b <= 0.5f ? 1.0f - std::min(1.0f, (1.0f - a) / (2.0f * b)) : std::min(1.0f, a / (2.0f * (1.0f - b)));
    case BlendMode::linear_light: return clamp01(a + 2.0f * b - 1.0f);
    case BlendMode::pin_light: return b <= 0.5f ? std::min(a, 2.0f * b) : std::max(a, 2.0f * b - 1.0f);
    case BlendMode::hard_mix:
      // A threshold of (W3C-ordered) vivid light: the backdrop's extremes win, otherwise a + b >= 1.
      // Measured on psd-tools' blend-modes/hard-mix.psd.
      if (a <= 0.0f) return 0.0f;
      if (a >= 1.0f) return 1.0f;
      return (a + b >= 1.0f) ? 1.0f : 0.0f;
    default: return b;
  }
}

void blend_rgb(BlendMode mode, const float a[3], const float b[3], float out[3]) noexcept {
  if (blend_mode_separable(mode)) {
    const float r = blend_channel(mode, a[0], b[0]);
    const float g = blend_channel(mode, a[1], b[1]);
    const float bl = blend_channel(mode, a[2], b[2]);
    out[0] = r;
    out[1] = g;
    out[2] = bl;
    return;
  }
  float t[3];
  switch (mode) {
    case BlendMode::darker_color:
      if (lum(b) < lum(a)) { t[0] = b[0]; t[1] = b[1]; t[2] = b[2]; }
      else { t[0] = a[0]; t[1] = a[1]; t[2] = a[2]; }
      break;
    case BlendMode::lighter_color:
      if (lum(b) > lum(a)) { t[0] = b[0]; t[1] = b[1]; t[2] = b[2]; }
      else { t[0] = a[0]; t[1] = a[1]; t[2] = a[2]; }
      break;
    case BlendMode::hue: {
      float s[3];
      set_sat(b, sat(a), s);
      set_lum(s, lum(a), t);
      break;
    }
    case BlendMode::saturation: {
      float s[3];
      set_sat(a, sat(b), s);
      set_lum(s, lum(a), t);
      break;
    }
    case BlendMode::color: set_lum(b, lum(a), t); break;
    case BlendMode::luminosity: set_lum(a, lum(b), t); break;
    default: t[0] = b[0]; t[1] = b[1]; t[2] = b[2]; break;
  }
  out[0] = t[0];
  out[1] = t[1];
  out[2] = t[2];
}

}  // namespace psdnative
