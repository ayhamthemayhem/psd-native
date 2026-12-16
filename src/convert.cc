#include "convert.h"

#include <cmath>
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

}  // namespace psdnative
