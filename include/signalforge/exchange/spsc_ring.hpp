#pragma once

#include <atomic>
#include <bit>
#include <cstddef>
#include <vector>

namespace signalforge::exchange {

// A bounded queue from exactly one producer thread to exactly one consumer thread, without locks.
template <class T>
class SpscRing {
 public:
  // The capacity is rounded up to a power of two.
  explicit SpscRing(std::size_t capacity)
      : slots_(std::bit_ceil(capacity)), mask_(slots_.size() - 1) {}

  bool try_push(const T& value) {
    const std::size_t tail = tail_.load(std::memory_order_relaxed);
    if (tail - seen_head_ == slots_.size()) {
      seen_head_ = head_.load(std::memory_order_acquire);
      if (tail - seen_head_ == slots_.size()) return false;
    }
    slots_[tail & mask_] = value;
    tail_.store(tail + 1, std::memory_order_release);
    return true;
  }

  bool try_pop(T& value) {
    const std::size_t head = head_.load(std::memory_order_relaxed);
    if (head == seen_tail_) {
      seen_tail_ = tail_.load(std::memory_order_acquire);
      if (head == seen_tail_) return false;
    }
    value = slots_[head & mask_];
    head_.store(head + 1, std::memory_order_release);
    return true;
  }

  // For the producer only: at least this many pushes will succeed.
  std::size_t free_space() {
    seen_head_ = head_.load(std::memory_order_acquire);
    return slots_.size() - (tail_.load(std::memory_order_relaxed) - seen_head_);
  }

 private:
  std::vector<T> slots_;
  std::size_t mask_;
  // Each side's index and its copy of the other's sit on their own cache line, so that the two
  // threads don't keep taking a line from each other.
  alignas(64) std::atomic<std::size_t> head_{0};
  std::size_t seen_tail_{0};
  alignas(64) std::atomic<std::size_t> tail_{0};
  std::size_t seen_head_{0};
};

}  // namespace signalforge::exchange
