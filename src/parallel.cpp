#include "signalforge/parallel.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace signalforge {

void parallel_for(std::size_t count, int threads, const std::function<void(std::size_t)>& work) {
  if (threads < 1) throw std::invalid_argument("threads must be positive");

  std::atomic<std::size_t> next{0};
  std::atomic<bool> failed{false};
  std::mutex mutex;
  std::size_t failed_index = std::numeric_limits<std::size_t>::max();
  std::exception_ptr failure;

  // Indices are handed out in order, so every index below a failed one has been started. Waiting
  // for those to end makes the lowest failure the same on every run.
  const auto run = [&] {
    while (!failed) {
      const std::size_t index = next++;
      if (index >= count) return;
      try {
        work(index);
      } catch (...) {
        const std::scoped_lock lock{mutex};
        if (index < failed_index) {
          failed_index = index;
          failure = std::current_exception();
        }
        failed = true;
      }
    }
  };
  {
    std::vector<std::jthread> helpers;
    const std::size_t useful = std::min(count, static_cast<std::size_t>(threads));
    for (std::size_t i = 1; i < useful; ++i) helpers.emplace_back(run);
    run();
  }  // Joins the helpers.
  if (failure) std::rethrow_exception(failure);
}

int hardware_threads() {
  return std::max(1, static_cast<int>(std::thread::hardware_concurrency()));
}

}  // namespace signalforge
