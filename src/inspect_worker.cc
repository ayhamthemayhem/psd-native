#include "inspect_worker.h"

#include <utility>

#include "pipeline.h"

namespace psdnative {

InspectWorker::InspectWorker(Napi::Env env, std::string template_path, Limits limits)
    : PromiseWorker(env, "psd_native.inspect"), template_path_(std::move(template_path)), limits_(limits) {}

void InspectWorker::Run() { result_ = inspect(template_path_, limits_); }

Napi::Value InspectWorker::Result(Napi::Env env) { return to_js(env, result_); }

}  // namespace psdnative
