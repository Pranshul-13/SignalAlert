#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "signalforge/exchange/messages.hpp"
#include "signalforge/exchange/order_pool.hpp"

namespace signalforge::exchange {

struct BookLimits {
  std::int64_t min_price = 1;
  std::int64_t max_price = 65'536;
  std::size_t max_orders = 1'000'000;
};

// Finds resting orders by id. Open addressing in a table of fixed size, so it never allocates.
class OrderIndex {
 public:
  explicit OrderIndex(std::size_t max_orders)
      : slots_(std::bit_ceil(max_orders * 2 + 2)), mask_(slots_.size() - 1) {}

  Order* find(std::uint64_t id) const {
    for (std::size_t slot = home(id); slots_[slot] != nullptr; slot = (slot + 1) & mask_) {
      if (slots_[slot]->id == id) return slots_[slot];
    }
    return nullptr;
  }
  // The id must not be present.
  void insert(Order* order) {
    std::size_t slot = home(order->id);
    while (slots_[slot] != nullptr) slot = (slot + 1) & mask_;
    slots_[slot] = order;
  }
  // The id must be present.
  void erase(std::uint64_t id) {
    std::size_t hole = home(id);
    while (slots_[hole]->id != id) hole = (hole + 1) & mask_;
    // Move later entries of the run back, so that a search never stops early at the hole.
    for (std::size_t slot = (hole + 1) & mask_; slots_[slot] != nullptr;
         slot = (slot + 1) & mask_) {
      const std::size_t wanted = home(slots_[slot]->id);
      if (((slot - wanted) & mask_) >= ((slot - hole) & mask_)) {
        slots_[hole] = slots_[slot];
        hole = slot;
      }
    }
    slots_[hole] = nullptr;
  }

 private:
  std::size_t home(std::uint64_t id) const {
    return static_cast<std::size_t>((id * 0x9E3779B97F4A7C15ULL) >> 20) & mask_;
  }
  std::vector<Order*> slots_;
  std::size_t mask_;
};

// One instrument's limit order book with price-time priority: the best price trades first, and
// orders at one price trade in the order they arrived. A trade happens at the resting price.
template <class Allocator = PoolAllocator>
class OrderBook {
 public:
  // Throws std::invalid_argument for an empty or unreasonably wide price range, or no orders.
  explicit OrderBook(const BookLimits& limits = {})
      : limits_(checked(limits)),
        allocator_(limits.max_orders),
        index_(limits.max_orders),
        levels_(static_cast<std::size_t>(limits.max_price - limits.min_price + 1)),
        bids_(levels_.size()),
        asks_(levels_.size()) {}
  OrderBook(const OrderBook&) = delete;
  OrderBook& operator=(const OrderBook&) = delete;
  ~OrderBook() {
    for (Level& level : levels_) {
      while (level.head != nullptr) {
        Order* order = level.head;
        level.head = order->next;
        allocator_.release(order);
      }
    }
  }

  // Calls sink(const Event&) for each result. The last one is always Done.
  template <class Sink>
  void apply(const Command& command, Sink&& sink) {
    if (command.type == CommandType::New) {
      add(command, sink);
    } else if (command.type == CommandType::Cancel) {
      cancel(command, sink);
    } else {
      reject(command, RejectReason::BadMessage, sink);
    }
    sink(event(EventType::Done, command));
  }

  std::size_t size() const { return size_; }

  // Appends every resting order, by rising price and then by time, as fixed little-endian
  // fields: price (8 bytes), id (8), remaining quantity (4), side (1). Two books that will
  // behave the same produce the same bytes.
  void snapshot(std::string& out) const {
    for (const Level& level : levels_) {
      for (const Order* order = level.head; order != nullptr; order = order->next) {
        append(out, order->price);
        append(out, order->id);
        append(out, order->remaining);
        append(out, order->side);
      }
    }
  }

 private:
  struct Level {
    Order* head{};
    Order* tail{};
  };

  // One bit for each price that has orders on a side.
  class Prices {
   public:
    explicit Prices(std::size_t count) : words_((count + 63) / 64) {}
    void set(std::size_t i) { words_[i / 64] |= std::uint64_t{1} << (i % 64); }
    void clear(std::size_t i) { words_[i / 64] &= ~(std::uint64_t{1} << (i % 64)); }
    std::ptrdiff_t lowest() const {
      for (std::size_t w = 0; w < words_.size(); ++w) {
        if (words_[w] != 0) {
          return static_cast<std::ptrdiff_t>(w * 64) + std::countr_zero(words_[w]);
        }
      }
      return -1;
    }
    std::ptrdiff_t highest() const {
      for (std::size_t w = words_.size(); w-- > 0;) {
        if (words_[w] != 0) {
          return static_cast<std::ptrdiff_t>(w * 64) + 63 - std::countl_zero(words_[w]);
        }
      }
      return -1;
    }

   private:
    std::vector<std::uint64_t> words_;
  };

  static const BookLimits& checked(const BookLimits& limits) {
    if (limits.min_price > limits.max_price || limits.max_orders == 0 || limits.min_price < 0 ||
        limits.max_price - limits.min_price >= (1 << 24)) {
      throw std::invalid_argument("bad order book limits");
    }
    return limits;
  }

  template <class T>
  static void append(std::string& out, const T& value) {
    out.append(reinterpret_cast<const char*>(&value), sizeof value);
  }

  static Event event(EventType type, const Command& command) {
    Event result;
    result.type = type;
    result.tag = command.tag;
    result.order_id = command.order_id;
    return result;
  }

  template <class Sink>
  static void reject(const Command& command, RejectReason reason, Sink& sink) {
    Event result = event(EventType::Rejected, command);
    result.reason = reason;
    sink(result);
  }

  template <class Sink>
  void add(const Command& command, Sink& sink) {
    const bool buy = command.side == Side::Buy;
    const bool rests = command.time_in_force == TimeInForce::GoodTillCancel;
    if ((!buy && command.side != Side::Sell) ||
        (!rests && command.time_in_force != TimeInForce::ImmediateOrCancel)) {
      return reject(command, RejectReason::BadMessage, sink);
    }
    if (command.price < limits_.min_price || command.price > limits_.max_price) {
      return reject(command, RejectReason::BadPrice, sink);
    }
    if (command.quantity == 0) return reject(command, RejectReason::BadQuantity, sink);
    if (index_.find(command.order_id) != nullptr) {
      return reject(command, RejectReason::DuplicateOrder, sink);
    }
    // Refused before it can trade, so that an order is never filled in part and then refused.
    if (rests && size_ == limits_.max_orders) {
      return reject(command, RejectReason::BookFull, sink);
    }
    sink(event(EventType::Accepted, command));

    const auto limit = static_cast<std::ptrdiff_t>(command.price - limits_.min_price);
    std::uint32_t remaining = command.quantity;
    while (remaining > 0) {
      const std::ptrdiff_t best = buy ? asks_.lowest() : bids_.highest();
      if (best < 0 || (buy ? best > limit : best < limit)) break;
      Order* maker = levels_[static_cast<std::size_t>(best)].head;
      const std::uint32_t filled = std::min(remaining, maker->remaining);
      remaining -= filled;
      maker->remaining -= filled;
      Event trade = event(EventType::Trade, command);
      trade.maker_order_id = maker->id;
      trade.price = maker->price;
      trade.quantity = filled;
      sink(trade);
      if (maker->remaining == 0) remove(maker);
    }
    if (remaining == 0) return;
    if (!rests) {
      Event cancelled = event(EventType::Cancelled, command);
      cancelled.quantity = remaining;
      return sink(cancelled);
    }

    Order* order = allocator_.acquire();
    *order = {nullptr, nullptr, command.order_id, command.price, remaining, command.side};
    const auto at = static_cast<std::size_t>(limit);
    Level& level = levels_[at];
    order->previous = level.tail;
    (level.tail != nullptr ? level.tail->next : level.head) = order;
    level.tail = order;
    (buy ? bids_ : asks_).set(at);
    index_.insert(order);
    ++size_;
  }

  template <class Sink>
  void cancel(const Command& command, Sink& sink) {
    Order* order = index_.find(command.order_id);
    if (order == nullptr) return reject(command, RejectReason::UnknownOrder, sink);
    Event cancelled = event(EventType::Cancelled, command);
    cancelled.price = order->price;
    cancelled.quantity = order->remaining;
    remove(order);
    sink(cancelled);
  }

  void remove(Order* order) {
    const auto at = static_cast<std::size_t>(order->price - limits_.min_price);
    Level& level = levels_[at];
    (order->previous != nullptr ? order->previous->next : level.head) = order->next;
    (order->next != nullptr ? order->next->previous : level.tail) = order->previous;
    if (level.head == nullptr) (order->side == Side::Buy ? bids_ : asks_).clear(at);
    index_.erase(order->id);
    allocator_.release(order);
    --size_;
  }

  BookLimits limits_;
  Allocator allocator_;
  OrderIndex index_;
  std::vector<Level> levels_;
  Prices bids_;
  Prices asks_;
  std::size_t size_{};
};

}  // namespace signalforge::exchange
