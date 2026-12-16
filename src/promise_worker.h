// Base for the addon's async operations: an AsyncWorker that settles a Promise.
//
// Run() executes on a libuv pool thread and may only use the core (no Napi). Whatever it throws
// is captured as an exception_ptr (node-addon-api itself only catches std::exception, and treats
// an empty error message as success) and classified on the main thread by describe(). Result()
// builds the JS value on the main thread; if that throws, the promise is rejected rather than left
// pending.
#pragma once

#include <napi.h>

#include <exception>

#include "convert.h"

namespace psdnative {

class PromiseWorker : public Napi::AsyncWorker {
 public:
  Napi::Promise Promise() { return deferred_.Promise(); }

 protected:
  PromiseWorker(Napi::Env env, const char* resource_name)
      : Napi::AsyncWorker(env, resource_name), deferred_(Napi::Promise::Deferred::New(env)) {}

  virtual void Run() = 0;                         // worker thread
  virtual Napi::Value Result(Napi::Env env) = 0;  // main thread

 private:
  void Execute() final {
    try {
      Run();
    } catch (...) {
      failure_ = std::current_exception();
      SetError("failed");  // any non-empty text: the real error is failure_
    }
  }

  void OnOK() final {
    try {
      deferred_.Resolve(Result(Env()));
    } catch (...) {
      Reject(std::current_exception());
    }
  }

  void OnError(const Napi::Error&) final { Reject(failure_); }

  void Reject(std::exception_ptr error) { deferred_.Reject(to_js_error(Env(), describe(error)).Value()); }

  Napi::Promise::Deferred deferred_;
  std::exception_ptr failure_;
};

}  // namespace psdnative
