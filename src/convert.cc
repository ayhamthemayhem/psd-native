#include "convert.h"

#include <cmath>
#include <memory>
#include <new>

#include "errors.h"

namespace psdnative {

ErrorInfo describe(std::exception_ptr error) {
  if (!error) return {"internal", "Unknown native error", ""};
  try {
    std::rethrow_exception(error);
  } catch (const PsdError& e) {
    return {to_string(e.code()), e.what(), e.layer_path()};
  } catch (const std::bad_alloc&) {
    return {"too_large", "Ran out of memory: the template or artwork is too large for this machine.", ""};
  } catch (const std::exception& e) {
    std::string message = e.what();
    return {"internal", message.empty() ? "Unknown native error" : message, ""};
  } catch (...) {
    return {"internal", "Unknown native error", ""};
  }
}

Napi::Error to_js_error(Napi::Env env, const ErrorInfo& error) {
  Napi::Error js = Napi::Error::New(env, error.message);
  Napi::Object o = js.Value();
  o.Set("code", error.code);
  if (!error.layer_path.empty()) o.Set("layerPath", error.layer_path);
  return js;
}

namespace {

// A positive whole number no larger than `max`, or a TypeError naming `name`.
uint64_t positive_int(Napi::Env env, const Napi::Value& v, const char* name, double max) {
  const double d = v.IsNumber() ? v.As<Napi::Number>().DoubleValue() : 0.0;
  if (!v.IsNumber() || !std::isfinite(d) || d < 1.0 || d > max || std::floor(d) != d) {
    throw Napi::TypeError::New(env, std::string(name) + " must be a positive whole number");
  }
  return static_cast<uint64_t>(d);
}

std::string string_at(Napi::Env env, const Napi::Object& o, const char* key, const char* name) {
  const Napi::Value v = o.Get(key);
  if (!v.IsString()) throw Napi::TypeError::New(env, std::string(name) + " must be a string");
  return v.As<Napi::String>().Utf8Value();
}

FitMode fit_from_js(Napi::Env env, const Napi::Value& v) {
  if (v.IsUndefined()) return FitMode::cover;
  const std::string s = v.IsString() ? v.As<Napi::String>().Utf8Value() : std::string();
  if (s == "cover") return FitMode::cover;
  if (s == "contain") return FitMode::contain;
  if (s == "stretch") return FitMode::stretch;
  throw Napi::TypeError::New(env, "fit must be 'cover', 'contain' or 'stretch'");
}

std::array<uint8_t, 4> background_from_js(Napi::Env env, const Napi::Value& v) {
  std::array<uint8_t, 4> rgba{0, 0, 0, 0};
  if (v.IsUndefined()) return rgba;
  const char* msg = "background must be [r, g, b, a] with whole numbers 0-255";
  if (!v.IsArray() || v.As<Napi::Array>().Length() != 4) throw Napi::TypeError::New(env, msg);
  const Napi::Array a = v.As<Napi::Array>();
  for (uint32_t i = 0; i < 4; ++i) {
    const Napi::Value c = a.Get(i);
    const double d = c.IsNumber() ? c.As<Napi::Number>().DoubleValue() : -1.0;
    if (!(d >= 0.0 && d <= 255.0) || std::floor(d) != d) throw Napi::TypeError::New(env, msg);
    rgba[i] = uint8_t(d);
  }
  return rgba;
}

}  // namespace

Limits limits_from_js(Napi::Env env, const Napi::Value& opts) {
  Limits limits;
  if (opts.IsUndefined()) return limits;
  if (!opts.IsObject() || opts.IsArray() || opts.IsFunction()) throw Napi::TypeError::New(env, "opts must be an object");
  const Napi::Object o = opts.As<Napi::Object>();
  const Napi::Value max_bytes = o.Get("maxBytes"), max_edge = o.Get("maxEdge");
  if (!max_bytes.IsUndefined()) limits.max_bytes = positive_int(env, max_bytes, "opts.maxBytes", 9007199254740991.0);
  if (!max_edge.IsUndefined()) limits.max_edge = uint32_t(positive_int(env, max_edge, "opts.maxEdge", 4294967295.0));
  return limits;
}

RenderRequest render_request_from_js(Napi::Env env, const Napi::Value& request, const Napi::Value& opts) {
  if (!request.IsObject() || request.IsArray()) throw Napi::TypeError::New(env, "request must be an object");
  const Napi::Object r = request.As<Napi::Object>();
  RenderRequest req;
  req.template_path = string_at(env, r, "templatePath", "request.templatePath");
  const Napi::Value slots = r.Get("slots");
  if (!slots.IsArray()) throw Napi::TypeError::New(env, "request.slots must be an array of slot entries");
  const Napi::Array sa = slots.As<Napi::Array>();
  for (uint32_t i = 0; i < sa.Length(); ++i) {
    const Napi::Value e = sa.Get(i);
    if (!e.IsObject()) throw Napi::TypeError::New(env, "each slot entry must be an object");
    const Napi::Object o = e.As<Napi::Object>();
    SlotInput in;
    in.artwork_path = string_at(env, o, "artworkPath", "artworkPath");
    in.fit = fit_from_js(env, o.Get("fit"));
    in.background = background_from_js(env, o.Get("background"));
    req.slots.emplace_back(string_at(env, o, "name", "slot name"), std::move(in));
  }
  const Napi::Value hide = r.Get("hideLayers");
  if (!hide.IsUndefined()) {
    if (!hide.IsArray()) throw Napi::TypeError::New(env, "request.hideLayers must be an array of strings");
    const Napi::Array ha = hide.As<Napi::Array>();
    for (uint32_t i = 0; i < ha.Length(); ++i) {
      const Napi::Value h = ha.Get(i);
      if (!h.IsString()) throw Napi::TypeError::New(env, "request.hideLayers must be an array of strings");
      req.hide_layers.push_back(h.As<Napi::String>().Utf8Value());
    }
  }
  req.limits = limits_from_js(env, opts);
  return req;  // require_slot stays on: a template without slots is no_design_slot
}

Napi::Array to_js(Napi::Env env, const std::vector<Warning>& warnings) {
  Napi::Array out = Napi::Array::New(env, warnings.size());
  for (uint32_t i = 0; i < warnings.size(); ++i) {
    Napi::Object w = Napi::Object::New(env);
    w.Set("code", warnings[i].code);
    w.Set("layerPath", warnings[i].layer_path);
    w.Set("message", warnings[i].message);
    out.Set(i, w);
  }
  return out;
}

Napi::Object to_js(Napi::Env env, const InspectResult& result) {
  Napi::Array slots = Napi::Array::New(env, result.slots.size());
  for (uint32_t i = 0; i < result.slots.size(); ++i) {
    const Slot& s = result.slots[i];
    Napi::Object o = Napi::Object::New(env);
    o.Set("name", s.name);
    o.Set("layerPath", s.layer_path);
    o.Set("width", s.width);
    o.Set("height", s.height);
    slots.Set(i, o);
  }
  Napi::Object out = Napi::Object::New(env);
  out.Set("width", result.width);
  out.Set("height", result.height);
  out.Set("bitDepth", result.bit_depth);
  out.Set("colorMode", "rgb");  // other colour modes are rejected (unsupported_color_mode)
  out.Set("slots", slots);
  out.Set("warnings", to_js(env, result.warnings));
  return out;
}

Napi::Object to_js(Napi::Env env, RenderResult& result) {
  auto pixels = std::make_unique<std::vector<uint8_t>>(std::move(result.rgba));
  const size_t size = pixels->size();
  Napi::Buffer<uint8_t> data = Napi::Buffer<uint8_t>::New(
      env, pixels->data(), size,
      [](Napi::Env finalize_env, uint8_t*, std::vector<uint8_t>* owned) {
        Napi::MemoryManagement::AdjustExternalMemory(finalize_env, -static_cast<int64_t>(owned->size()));
        delete owned;
      },
      pixels.get());
  pixels.release();  // the Buffer's finalizer owns it now
  Napi::MemoryManagement::AdjustExternalMemory(env, static_cast<int64_t>(size));

  Napi::Object timings = Napi::Object::New(env);
  timings.Set("loadMs", result.load_ms);
  timings.Set("replaceMs", result.replace_ms);
  timings.Set("compositeMs", result.composite_ms);
  Napi::Object out = Napi::Object::New(env);
  out.Set("width", result.width);
  out.Set("height", result.height);
  out.Set("channels", 4);
  out.Set("data", data);
  out.Set("warnings", to_js(env, result.warnings));
  out.Set("timings", timings);
  return out;
}

}  // namespace psdnative
