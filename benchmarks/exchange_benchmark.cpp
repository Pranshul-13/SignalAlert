// What the memory pool and the lock-free ring save, against the obvious alternatives.
#include <benchmark/benchmark.h>

#include <condition_variable>
#include <mutex>
#include <queue>
#include <thread>

#include "signalforge/exchange/order_book.hpp"
#include "signalforge/exchange/order_flow.hpp"
#include "signalforge/exchange/spsc_ring.hpp"

namespace signalforge::exchange {
namespace {

template <class Allocator>
void apply_orders(benchmark::State& state) {
  const auto commands = make_order_flow(1'000'000, 1);
  for (auto _ : state) {
    state.PauseTiming();
    {
      OrderBook<Allocator> book;
      state.ResumeTiming();
      std::uint64_t events = 0;
      for (const Command& command : commands) {
        book.apply(command, [&](const Event&) { ++events; });
      }
      benchmark::DoNotOptimize(events);
      state.PauseTiming();
    }
    state.ResumeTiming();
  }
  state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(commands.size()));
}

// The usual bounded queue with a lock.
class MutexQueue {
 public:
  void push(const Command& value) {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return queue_.size() < 16'384; });
    queue_.push(value);
    changed_.notify_one();
  }
  Command pop() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return !queue_.empty(); });
    const Command value = queue_.front();
    queue_.pop();
    changed_.notify_one();
    return value;
  }

 private:
  std::mutex mutex_;
  std::condition_variable changed_;
  std::queue<Command> queue_;
};

class Ring {
 public:
  void push(const Command& value) {
    while (!ring_.try_push(value)) std::this_thread::yield();
  }
  Command pop() {
    Command value;
    while (!ring_.try_pop(value)) std::this_thread::yield();
    return value;
  }

 private:
  SpscRing<Command> ring_{16'384};
};

// Passes a million commands from one thread to another.
template <class Queue>
void hand_over(benchmark::State& state) {
  constexpr int kCount = 1'000'000;
  for (auto _ : state) {
    Queue queue;
    std::thread producer([&] {
      Command command;
      for (int i = 0; i < kCount; ++i) queue.push(command);
    });
    for (int i = 0; i < kCount; ++i) benchmark::DoNotOptimize(queue.pop());
    producer.join();
  }
  state.SetItemsProcessed(state.iterations() * kCount);
}

BENCHMARK(apply_orders<PoolAllocator>)->Unit(benchmark::kMillisecond);
BENCHMARK(apply_orders<HeapAllocator>)->Unit(benchmark::kMillisecond);
BENCHMARK(hand_over<MutexQueue>)->Unit(benchmark::kMillisecond)->UseRealTime();
BENCHMARK(hand_over<Ring>)->Unit(benchmark::kMillisecond)->UseRealTime();

}  // namespace
}  // namespace signalforge::exchange
