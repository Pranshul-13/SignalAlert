#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <list>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "signalforge/exchange/journal.hpp"
#include "signalforge/exchange/order_book.hpp"
#include "signalforge/exchange/order_flow.hpp"
#include "signalforge/exchange/spsc_ring.hpp"

// Counts heap allocations, to show that applying a command makes none. AddressSanitizer has its own
// operator new, so the count and its test are left out there.
#if !defined(__SANITIZE_ADDRESS__)
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SIGNALFORGE_ASAN
#endif
#endif
#else
#define SIGNALFORGE_ASAN
#endif

#ifndef SIGNALFORGE_ASAN
namespace {
std::atomic<std::size_t> allocations{0};
}
[[gnu::noinline]] void* operator new(std::size_t size) {
  ++allocations;
  if (void* memory = std::malloc(size)) return memory;
  throw std::bad_alloc();
}
[[gnu::noinline]] void operator delete(void* memory) noexcept { std::free(memory); }
[[gnu::noinline]] void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
#endif

namespace signalforge::exchange {
namespace {

Command order(std::uint64_t id, Side side, std::int64_t price, std::uint32_t quantity,
              TimeInForce time_in_force = TimeInForce::GoodTillCancel) {
  Command command;
  command.type = CommandType::New;
  command.side = side;
  command.time_in_force = time_in_force;
  command.order_id = id;
  command.price = price;
  command.quantity = quantity;
  return command;
}

Command cancel(std::uint64_t id) {
  Command command;
  command.type = CommandType::Cancel;
  command.order_id = id;
  return command;
}

template <class Book>
std::vector<Event> apply(Book& book, const Command& command) {
  std::vector<Event> events;
  book.apply(command, [&](const Event& event) { events.push_back(event); });
  return events;
}

TEST(OrderBook, TradesBestPriceThenOldestOrderAtTheRestingPrice) {
  OrderBook<> book;
  apply(book, order(1, Side::Sell, 102, 5));
  apply(book, order(2, Side::Sell, 101, 5));
  apply(book, order(3, Side::Sell, 101, 5));
  const auto events = apply(book, order(4, Side::Buy, 105, 12));
  ASSERT_EQ(events.size(), 5U);  // Accepted, three trades, Done.
  EXPECT_EQ(events[1].maker_order_id, 2U);
  EXPECT_EQ(events[2].maker_order_id, 3U);
  EXPECT_EQ(events[3].maker_order_id, 1U);
  EXPECT_EQ(events[3].price, 102);
  EXPECT_EQ(events[3].quantity, 2U);
  EXPECT_EQ(book.size(), 1U);
}

TEST(OrderBook, CancelsWhatAnImmediateOrderCannotFill) {
  OrderBook<> book;
  apply(book, order(1, Side::Buy, 100, 3));
  const auto events = apply(book, order(2, Side::Sell, 100, 10, TimeInForce::ImmediateOrCancel));
  ASSERT_EQ(events.size(), 4U);
  EXPECT_EQ(events[2].type, EventType::Cancelled);
  EXPECT_EQ(events[2].quantity, 7U);
  EXPECT_EQ(book.size(), 0U);
}

TEST(OrderBook, RejectsBadCommandsWithoutChangingTheBook) {
  OrderBook<> book({1, 1000, 2});
  apply(book, order(1, Side::Buy, 100, 1));
  apply(book, order(2, Side::Buy, 100, 1));
  const auto reason = [&](const Command& command) { return apply(book, command)[0].reason; };
  EXPECT_EQ(reason(order(1, Side::Sell, 100, 1)), RejectReason::DuplicateOrder);
  EXPECT_EQ(reason(order(3, Side::Buy, 0, 1)), RejectReason::BadPrice);
  EXPECT_EQ(reason(order(3, Side::Buy, 1001, 1)), RejectReason::BadPrice);
  EXPECT_EQ(reason(order(3, Side::Buy, 100, 0)), RejectReason::BadQuantity);
  EXPECT_EQ(reason(order(3, Side::Sell, 100, 1)), RejectReason::BookFull);
  EXPECT_EQ(reason(cancel(9)), RejectReason::UnknownOrder);
  EXPECT_EQ(reason(Command{}), RejectReason::BadMessage);
  EXPECT_EQ(book.size(), 2U);
}

// The same rules written the simplest way: one list in arrival order, searched in full.
class SimpleBook {
 public:
  std::vector<Event> apply(const Command& command) {
    std::vector<Event> events;
    const auto add = [&](EventType type) -> Event& {
      Event event;
      event.type = type;
      event.tag = command.tag;
      event.order_id = command.order_id;
      events.push_back(event);
      return events.back();
    };
    const auto same = std::find_if(orders_.begin(), orders_.end(), [&](const Command& o) {
      return o.order_id == command.order_id;
    });
    if (command.type == CommandType::Cancel) {
      if (same == orders_.end()) {
        add(EventType::Rejected).reason = RejectReason::UnknownOrder;
      } else {
        Event& event = add(EventType::Cancelled);
        event.price = same->price;
        event.quantity = same->quantity;
        orders_.erase(same);
      }
    } else if (same != orders_.end()) {
      add(EventType::Rejected).reason = RejectReason::DuplicateOrder;
    } else {
      add(EventType::Accepted);
      const bool buy = command.side == Side::Buy;
      std::uint32_t left = command.quantity;
      while (left > 0) {
        auto best = orders_.end();
        for (auto it = orders_.begin(); it != orders_.end(); ++it) {
          if (it->side == command.side) continue;
          if (buy ? it->price > command.price : it->price < command.price) continue;
          if (best == orders_.end() || (buy ? it->price < best->price : it->price > best->price)) {
            best = it;
          }
        }
        if (best == orders_.end()) break;
        const std::uint32_t filled = std::min(left, best->quantity);
        Event& trade = add(EventType::Trade);
        trade.maker_order_id = best->order_id;
        trade.price = best->price;
        trade.quantity = filled;
        left -= filled;
        best->quantity -= filled;
        if (best->quantity == 0) orders_.erase(best);
      }
      if (left > 0 && command.time_in_force == TimeInForce::ImmediateOrCancel) {
        add(EventType::Cancelled).quantity = left;
      } else if (left > 0) {
        orders_.push_back(command);
        orders_.back().quantity = left;
      }
    }
    add(EventType::Done);
    return events;
  }

 private:
  std::list<Command> orders_;
};

TEST(OrderBook, MatchesASimpleBookOnRandomOrders) {
  for (std::uint64_t seed = 1; seed <= 5; ++seed) {
    OrderBook<> book;
    SimpleBook simple;
    for (const Command& command : make_order_flow(4000, seed)) {
      const auto got = apply(book, command);
      const auto expected = simple.apply(command);
      ASSERT_EQ(got.size(), expected.size()) << "seed " << seed << " tag " << command.tag;
      for (std::size_t i = 0; i < got.size(); ++i) {
        ASSERT_EQ(std::memcmp(&got[i], &expected[i], sizeof(Event)), 0)
            << "seed " << seed << " tag " << command.tag << " event " << i;
      }
    }
  }
}

#ifndef SIGNALFORGE_ASAN
TEST(OrderBook, AllocatesNothingAfterItIsMade) {
  OrderBook<> book({1, 65'536, 100'000});
  const auto commands = make_order_flow(100'000, 7);
  std::size_t trades = 0;
  const std::size_t before = allocations;
  for (const Command& command : commands) {
    book.apply(command, [&](const Event& event) { trades += event.type == EventType::Trade; });
  }
  EXPECT_EQ(allocations, before);
  EXPECT_GT(trades, 0U);
}
#endif

TEST(SpscRing, DeliversEverythingInOrderBetweenThreads) {
  SpscRing<std::uint64_t> ring(64);
  constexpr std::uint64_t kCount = 200'000;
  std::thread producer([&] {
    for (std::uint64_t i = 0; i < kCount; ++i) {
      while (!ring.try_push(i)) std::this_thread::yield();
    }
  });
  std::uint64_t expected = 0;
  std::uint64_t wrong = 0;
  while (expected < kCount) {
    std::uint64_t value = 0;
    if (ring.try_pop(value)) {
      wrong += value != expected++;
    } else {
      std::this_thread::yield();
    }
  }
  producer.join();
  EXPECT_EQ(wrong, 0U);
}

class JournalTest : public testing::Test {
 protected:
  void SetUp() override {
    path_ = std::filesystem::temp_directory_path() /
            ("signalforge_journal_" +
             std::string(testing::UnitTest::GetInstance()->current_test_info()->name()));
    std::filesystem::remove(path_);
  }
  void TearDown() override { std::filesystem::remove(path_); }

  std::vector<std::uint64_t> replay() {
    std::vector<std::uint64_t> ids;
    const Journal journal(path_.string(), false,
                          [&](const Command& command) { ids.push_back(command.order_id); });
    return ids;
  }
  void write(std::uint64_t count) {
    Journal journal(path_.string(), true, [](const Command&) {});
    for (std::uint64_t id = 1; id <= count; ++id) journal.append(cancel(id));
    journal.flush();
  }
  void damage(std::streamoff at) {
    std::fstream file(path_, std::ios::in | std::ios::out | std::ios::binary);
    file.seekp(at);
    file.put('\x7f');
  }
  std::filesystem::path path_;
};

TEST_F(JournalTest, ReplaysWhatWasFlushedAndAppendsAfterIt) {
  write(3);
  EXPECT_EQ(replay(), (std::vector<std::uint64_t>{1, 2, 3}));
  {
    Journal journal(path_.string(), false, [](const Command&) {});
    journal.append(cancel(4));
    journal.flush();
  }
  EXPECT_EQ(replay(), (std::vector<std::uint64_t>{1, 2, 3, 4}));
}

TEST_F(JournalTest, CutsOffAnIncompleteLastRecord) {
  write(3);
  std::filesystem::resize_file(path_, std::filesystem::file_size(path_) - 5);
  EXPECT_EQ(replay(), (std::vector<std::uint64_t>{1, 2}));
  EXPECT_EQ(std::filesystem::file_size(path_), 8U + 2U * 48U);
}

TEST_F(JournalTest, RefusesDamageBeforeTheEnd) {
  write(3);
  damage(8 + 20);
  EXPECT_THROW(replay(), std::runtime_error);
}

TEST_F(JournalTest, RefusesAnotherKindOfFileAndLeavesIt) {
  std::ofstream(path_) << "not a journal at all";
  EXPECT_THROW(replay(), std::runtime_error);
  EXPECT_EQ(std::filesystem::file_size(path_), 20U);
}

}  // namespace
}  // namespace signalforge::exchange
