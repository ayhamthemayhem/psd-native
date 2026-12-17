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
      // Kept here, not passed to SetError: node-addon-api would then build a Napi::Error before
      // OnError runs, which can itself throw while the environment is being torn down (below).
      failure_ = std::current_exception();
    }
#if defined(__GLIBC__)
    // Hand the operation's freed memory back to the OS. glibc keeps freed memory in its per-thread
    // arenas, and raises its mmap threshold as large blocks are freed, so image-sized buffers end
    // up in arenas that never shrink: without this, 200 renders of a poster grow RSS by 250-400 MB
    // on Linux (+60 MB with it). Costs ~3% of a render. macOS's allocator already hands freed
    // pages back (as reusable), so nothing is needed there.
    malloc_trim(0);
#endif
  }

  // Settles the promise on the main thread; called for success and failure alike, because Execute
  // never calls SetError. Nothing may be thrown out of here: node-addon-api would try to throw it
  // into JS, and when the environment is being torn down (a worker thread terminated, or exiting,
  // while the operation still ran) that fails too and the exception reaches std::terminate, which
  // aborts the whole process. In that state nobody can observe the promise any more, so a failure
  // to settle it is dropped.
  void OnOK() final {
    if (!failure_) {
      try {
        deferred_.Resolve(Result(Env()));
        return;
      } catch (...) {
        failure_ = std::current_exception();
      }
    }
    Reject();
  }

  void OnError(const Napi::Error&) final { Reject(); }  // not reached: SetError is never called

  void Reject() {
    try {
      deferred_.Reject(to_js_error(Env(), describe(failure_)).Value());
    } catch (...) {
    }
  }

  Napi::Promise::Deferred deferred_;
  std::exception_ptr failure_;
};

}  // namespace psdnative
