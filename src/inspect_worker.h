// inspect(): reads the template on a libuv pool thread (see PromiseWorker).
#pragma once

#include <string>

#include "core_types.h"
#include "promise_worker.h"

namespace psdnative {

class InspectWorker final : public PromiseWorker {
 public:
  // Copies its inputs: Run() never touches JS values.
  InspectWorker(Napi::Env env, std::string template_path, Limits limits);

 private:
  void Run() override;
  Napi::Value Result(Napi::Env env) override;

  std::string template_path_;
  Limits limits_;
  InspectResult result_;
};

}  // namespace psdnative
