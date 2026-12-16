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
#if defined(__GLIBC__)
#include <malloc.h>
#elif defined(__APPLE__)
#include <malloc/malloc.h>
#endif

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
#if defined(__GLIBC__)
    // Hand the operation's freed memory back to the OS. glibc keeps freed memory in its per-thread
    // arenas, and raises its mmap threshold as large blocks are freed, so image-sized buffers end
    // up in arenas that never shrink: without this, 200 renders of a poster grow RSS by 250-400 MB
    // on Linux (+60 MB with it). Costs ~3% of a render.
    malloc_trim(0);
#elif defined(__APPLE__)
    // The same for macOS's allocator, which may keep freed blocks resident: on GitHub's macos-15
    // runner 200 renders grew RSS by 270 MB (+50 MB on macOS 26). No measurable cost.
    malloc_zone_pressure_relief(nullptr, 0);
#endif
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
