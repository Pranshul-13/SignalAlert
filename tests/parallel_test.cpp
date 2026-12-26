#include "signalforge/parallel.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace signalforge {
namespace {

TEST(ParallelFor, CallsEveryIndexOnce) {
  for (const int threads : {1, 2, 3, 8, 64}) {
    std::vector<std::atomic<int>> calls(1000);
    parallel_for(calls.size(), threads, [&](std::size_t i) { ++calls[i]; });
    EXPECT_TRUE(std::ranges::all_of(calls, [](const auto& n) { return n == 1; })) << threads;
  }
  parallel_for(0, 4, [](std::size_t) { FAIL(); });
}

TEST(ParallelFor, UsesAllItsThreads) {
  // Every call waits for the others, so this ends only if all four run at the same time.
  std::atomic<int> waiting{0};
  std::atomic<bool> timed_out{false};
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
  parallel_for(4, 4, [&](std::size_t) {
    ++waiting;
    while (waiting < 4 && !timed_out) {
      if (std::chrono::steady_clock::now() > deadline) timed_out = true;
      std::this_thread::yield();
    }
  });
  EXPECT_FALSE(timed_out);
}

TEST(ParallelFor, RethrowsTheLowestFailure) {
  for (int repeat = 0; repeat < 200; ++repeat) {
    std::string message;
    try {
      parallel_for(100, 8, [](std::size_t i) {
        if (i % 10 == 7) throw std::runtime_error(std::to_string(i));
      });
    } catch (const std::runtime_error& error) {
      message = error.what();
    }
    ASSERT_EQ(message, "7");
  }
}

TEST(ParallelFor, StopsAfterAFailure) {
  std::atomic<int> calls{0};
  EXPECT_THROW(parallel_for(1'000'000, 1,
                            [&](std::size_t i) {
                              ++calls;
                              if (i == 5) throw std::runtime_error("stop");
                            }),
               std::runtime_error);
  EXPECT_EQ(calls, 6);
}

TEST(ParallelFor, RejectsBadThreadCounts) {
  EXPECT_THROW(parallel_for(1, 0, [](std::size_t) {}), std::invalid_argument);
  EXPECT_GE(hardware_threads(), 1);
}

}  // namespace
}  // namespace signalforge
