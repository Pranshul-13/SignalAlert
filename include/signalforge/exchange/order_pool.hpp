#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "signalforge/exchange/messages.hpp"

namespace signalforge::exchange {

// A resting order, linked to the others at its price in the order they arrived.
struct Order {
  Order* previous{};
  Order* next{};
  std::uint64_t id{};
  std::int64_t price{};
  std::uint32_t remaining{};
  Side side{};
};

// Takes all its memory when made. Neither call allocates.
class PoolAllocator {
 public:
  explicit PoolAllocator(std::size_t capacity) : orders_(capacity) {
    for (Order& order : orders_) release(&order);
  }
  // The caller must not take more orders than the capacity.
  Order* acquire() {
    Order* order = free_;
    free_ = order->next;
    return order;
  }
  void release(Order* order) {
    order->next = free_;
    free_ = order;
  }

 private:
  std::vector<Order> orders_;
  Order* free_{};
};

// The ordinary heap, kept to measure what the pool saves.
class HeapAllocator {
 public:
  explicit HeapAllocator(std::size_t) {}
  Order* acquire() { return new Order; }
  void release(Order* order) { delete order; }
};

}  // namespace signalforge::exchange
