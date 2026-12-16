// Node-API entry point. Registers version(); inspect() and render() are added in steps 4 and 5.
// Like all of the Node glue, it never includes PhotoshopAPI: it only calls the core.
#include <napi.h>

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

Napi::Object Init(Napi::Env env, Napi::Object exports) {
  exports.Set("version", Napi::Function::New(env, Version, "version"));
  return exports;
}

}  // namespace
}  // namespace psdnative

// The macro pastes its argument into an identifier, so it needs an unqualified name.
using psdnative::Init;
NODE_API_MODULE(psd_native, Init)
