// Tiny row-parallel loop for the core's own pixel work (resampling, compositing).
//
// Threads per call are capped by PSD_NATIVE_THREADS (default: min(hardware threads, 8)). The
// core runs inside a libuv pool thread, so total threads = concurrent renders x this cap; the
// README tells callers to keep render concurrency low.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace psdnative {

inline unsigned core_threads() {
  static const unsigned n = [] {
    if (const char* env = std::getenv("PSD_NATIVE_THREADS")) {
      const long v = std::strtol(env, nullptr, 10);
      if (v >= 1 && v <= 256) return static_cast<unsigned>(v);
    }
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    return std::min(hw, 8u);
  }();
  return n;
}

// Calls fn(begin, end) on disjoint row ranges covering [0, rows). Small jobs run inline.
// fn must not throw.
template <typename Fn>
void parallel_rows(size_t rows, size_t work_per_row, Fn&& fn) {
  const unsigned max_threads = core_threads();
  const size_t total = rows * std::max<size_t>(work_per_row, 1);
  size_t threads = std::min<size_t>(max_threads, rows);
  if (total < (size_t(1) << 16)) threads = 1;  // not worth a thread
  if (threads <= 1) {
    fn(size_t(0), rows);
    return;
  }
  std::vector<std::thread> pool;
  pool.reserve(threads - 1);
  const size_t chunk = (rows + threads - 1) / threads;
  for (size_t t = 1; t < threads; ++t) {
    const size_t b = t * chunk;
    const size_t e = std::min(rows, b + chunk);
    if (b >= e) break;
    pool.emplace_back([&fn, b, e] { fn(b, e); });
  }
  fn(size_t(0), std::min(rows, chunk));
  for (auto& th : pool) th.join();
}

// For uneven work: runs worker(claim) on up to core_threads() threads. claim(i) hands out the
// indices [0, count) one at a time and returns false once they run out, so a worker can set up
// per-thread state once and loop. The first exception a worker throws stops the hand-out and is
// rethrown here after every thread has finished.
template <typename Worker>
void parallel_claim(size_t count, Worker&& worker) {
  std::atomic<size_t> next{0};
  std::atomic<bool> failed{false};
  std::exception_ptr error;
  std::mutex error_mutex;
  auto claim = [&](size_t& i) {
    if (failed.load(std::memory_order_relaxed)) return false;
    i = next.fetch_add(1, std::memory_order_relaxed);
    return i < count;
  };
  auto run = [&] {
    try {
      worker(claim);
    } catch (...) {
      std::lock_guard<std::mutex> lock(error_mutex);
      if (!error) error = std::current_exception();
      failed = true;
    }
  };
  const size_t threads = std::min<size_t>(core_threads(), count);
  std::vector<std::thread> pool;
  if (threads > 1) pool.reserve(threads - 1);
  for (size_t t = 1; t < threads; ++t) {
    try {
      pool.emplace_back(run);
    } catch (...) {
      break;  // couldn't start a thread: the ones running (and this one) share the work
    }
  }
  run();
  for (auto& th : pool) th.join();
  if (error) std::rethrow_exception(error);
}

}  // namespace psdnative
