// Node-API entry point: version(), inspect(), render(), openDocument() and
// createDocument().
// Like all of the Node glue, it never includes PhotoshopAPI: it only calls the core.
#include <napi.h>

#include <string>
#include <utility>

#include "convert.h"
#include "document_object.h"
#include "inspect_worker.h"
#include "render_worker.h"
#include "pipeline.h"

namespace psdnative {
namespace {

// version(): { addon, photoshopApi, napi }. `napi` is the Node-API version the binary was built
// for (the minimum it needs), not the running Node's (that is process.versions.napi).
Napi::Value Version(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  Napi::Object out = Napi::Object::New(env);
  out.Set("addon", PSD_NATIVE_VERSION);
  out.Set("photoshopApi", photoshopapi_version());
  out.Set("napi", NAPI_VERSION);
  return out;
}

// inspect(templatePath: string, opts?: { maxBytes?, maxEdge? }): Promise<InspectResult>. Errors are
// rejections with .code; bad arguments throw a TypeError (lib/index.ts checks them first).
Napi::Value Inspect(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  if (info.Length() < 1 || !info[0].IsString()) throw Napi::TypeError::New(env, "templatePath must be a string");
  std::string path = info[0].As<Napi::String>().Utf8Value();
  const Limits limits = limits_from_js(env, info.Length() > 1 ? info[1] : env.Undefined());
  auto* worker = new InspectWorker(env, std::move(path), limits);  // deletes itself when done
  Napi::Promise promise = worker->Promise();
  worker->Queue();
  return promise;
}

// render(request, opts?): Promise<RenderResult>. `request` is the normalised form lib/index.ts builds
// (slots as an array of { name, artworkPath, fit, background }); see render_request_from_js.
Napi::Value Render(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  RenderRequest request = render_request_from_js(env, info.Length() > 0 ? info[0] : env.Undefined(),
                                                 info.Length() > 1 ? info[1] : env.Undefined());
  auto* worker = new RenderWorker(env, std::move(request));  // deletes itself when done
  Napi::Promise promise = worker->Promise();
  worker->Queue();
  return promise;
}

Napi::Object Init(Napi::Env env, Napi::Object exports) {
  exports.Set("version", Napi::Function::New(env, Version, "version"));
  exports.Set("inspect", Napi::Function::New(env, Inspect, "inspect"));
  exports.Set("render", Napi::Function::New(env, Render, "render"));
  DocumentObject::Register(env, exports);
  return exports;
}

}  // namespace
}  // namespace psdnative

// The macro pastes its argument into an identifier, so it needs an unqualified name.
using psdnative::Init;
NODE_API_MODULE(psd_native, Init)
