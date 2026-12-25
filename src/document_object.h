// The JS object behind lib/document.ts: one editable document (RawPsd). Edits run on the main
// thread (they only change records); decoding, drawing and saving run on the libuv pool, on a copy
// of the document taken when the call was made (the copy shares its pixel data).
#pragma once

#include <napi.h>

#include "core_types.h"
#include "raw_psd.h"

namespace psdnative {

class DocumentObject final : public Napi::ObjectWrap<DocumentObject> {
 public:
  // Adds openDocument() and createDocument() to `exports`.
  static void Register(Napi::Env env, Napi::Object exports);
  static Napi::Object Wrap(Napi::Env env, RawPsd doc, const Limits& limits);

  explicit DocumentObject(const Napi::CallbackInfo& info);
  void Finalize(Napi::BasicEnv env) override;

  RawPsd& doc() { return doc_; }

 private:
  Napi::Value Info(const Napi::CallbackInfo& info);
  Napi::Value LayerInfo(const Napi::CallbackInfo& info);
  Napi::Value Find(const Napi::CallbackInfo& info);
  Napi::Value Edit(const Napi::CallbackInfo& info);
  Napi::Value Remove(const Napi::CallbackInfo& info);
  Napi::Value Move(const Napi::CallbackInfo& info);
  Napi::Value AddGroup(const Napi::CallbackInfo& info);
  Napi::Value AddImage(const Napi::CallbackInfo& info);
  Napi::Value Render(const Napi::CallbackInfo& info);
  Napi::Value Save(const Napi::CallbackInfo& info);

  RawPsd doc_;
  Limits limits_;
  int64_t external_ = 0;  // bytes reported to V8
};

}  // namespace psdnative
