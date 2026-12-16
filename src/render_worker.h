// render(): replaces slots and composites on a libuv pool thread (see PromiseWorker).
#pragma once

#include "core_types.h"
#include "promise_worker.h"

namespace psdnative {

class RenderWorker final : public PromiseWorker {
 public:
  // Takes the request already copied out of JS (render_request_from_js): Run() never touches JS.
  RenderWorker(Napi::Env env, RenderRequest request);

 private:
  void Run() override;
  Napi::Value Result(Napi::Env env) override;

  RenderRequest request_;
  RenderResult result_;
};

}  // namespace psdnative
