// JS <-> C++ conversion for the Node-API glue. Main thread only (it uses Napi values).
#pragma once

#include <napi.h>

#include <string>
#include <vector>

#include "core_types.h"
#include "errors.h"

namespace psdnative {

// A JS Error with `code` and, when there is one, `layerPath`.
Napi::Error to_js_error(Napi::Env env, const ErrorInfo& error);

// `{ maxBytes?, maxEdge? }` or undefined. lib/index.ts validates first; this re-checks and throws
// a TypeError, so a direct caller of the binary can't pass nonsense into the core.
Limits limits_from_js(Napi::Env env, const Napi::Value& opts);

// The request lib/index.ts passes to the binary's render(): { templatePath, slots: [{ name,
// artworkPath, fit, background? }], hideLayers } (slots as an array: no prototype or key-order
// surprises). Throws a TypeError for anything malformed.
RenderRequest render_request_from_js(Napi::Env env, const Napi::Value& request, const Napi::Value& opts);

// A positive whole number no larger than `max`, or a TypeError naming `name`.
uint64_t positive_int(Napi::Env env, const Napi::Value& v, const char* name, double max);

Napi::Array to_js(Napi::Env env, const std::vector<Warning>& warnings);
Napi::Object to_js(Napi::Env env, const InspectResult& result);

// Moves `result.rgba` into a Buffer without copying it (freed when V8 collects the Buffer; V8 is
// told about the memory with AdjustExternalMemory).
Napi::Object to_js(Napi::Env env, RenderResult& result);

}  // namespace psdnative
