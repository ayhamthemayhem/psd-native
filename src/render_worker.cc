#include "render_worker.h"

#include <utility>

#include "convert.h"
#include "pipeline.h"

namespace psdnative {

RenderWorker::RenderWorker(Napi::Env env, RenderRequest request)
    : PromiseWorker(env, "psd_native.render"), request_(std::move(request)) {}

void RenderWorker::Run() { result_ = render(request_); }

Napi::Value RenderWorker::Result(Napi::Env env) { return to_js(env, result_); }

}  // namespace psdnative
