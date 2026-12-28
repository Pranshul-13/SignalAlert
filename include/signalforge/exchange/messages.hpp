#pragma once

#include <bit>
#include <cstdint>
#include <type_traits>

namespace signalforge::exchange {

// Messages travel over TCP and into the journal as their bytes in memory.
static_assert(std::endian::native == std::endian::little);

enum class CommandType : std::uint8_t { New = 1, Cancel = 2 };
enum class Side : std::uint8_t { Buy = 1, Sell = 2 };
// Whether an unfilled remainder rests in the book or is cancelled at once.
enum class TimeInForce : std::uint8_t { GoodTillCancel = 0, ImmediateOrCancel = 1 };

struct Command {
  CommandType type{};
  Side side{};
  TimeInForce time_in_force{};
  std::uint8_t reserved_byte{};
  std::uint32_t tag{};  // Returned in every event that this command causes.
  std::uint64_t order_id{};
  std::int64_t price{};  // In ticks.
  std::uint32_t quantity{};
  std::uint32_t reserved{};
};

// Done is the last event of every command.
enum class EventType : std::uint8_t {
  Accepted = 1,
  Trade = 2,
  Cancelled = 3,
  Rejected = 4,
  Done = 5
};

enum class RejectReason : std::uint8_t {
  None = 0,
  BadMessage = 1,
  BadPrice = 2,
  BadQuantity = 3,
  DuplicateOrder = 4,
  UnknownOrder = 5,
  BookFull = 6
};

struct Event {
  EventType type{};
  RejectReason reason{};
  std::uint16_t reserved_short{};
  std::uint32_t tag{};
  std::uint64_t order_id{};
  std::uint64_t maker_order_id{};  // The resting order of a trade.
  std::int64_t price{};
  std::uint32_t quantity{};
  std::uint32_t reserved{};
};

static_assert(sizeof(Command) == 32 && std::is_trivially_copyable_v<Command>);
static_assert(sizeof(Event) == 40 && std::is_trivially_copyable_v<Event>);

}  // namespace signalforge::exchange
