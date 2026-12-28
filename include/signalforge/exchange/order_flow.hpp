#pragma once

#include <cstdint>
#include <vector>

#include "signalforge/exchange/messages.hpp"
#include "signalforge/random.hpp"

namespace signalforge::exchange {

// Made-up but repeatable orders around one price, for load tests and benchmarks: about 55% limit
// orders that mostly rest, 10% immediate orders and 35% cancellations of earlier orders, some of
// which have already traded.
inline std::vector<Command> make_order_flow(std::size_t count, std::uint64_t seed) {
  Random random(seed);
  std::vector<Command> commands(count);
  std::vector<std::uint64_t> open;
  std::uint64_t next_id = 1;
  for (std::size_t i = 0; i < count; ++i) {
    Command& command = commands[i];
    command.tag = static_cast<std::uint32_t>(i);
    const double kind = random.uniform();
    if (kind < 0.35 && !open.empty()) {
      const auto at =
          static_cast<std::size_t>(random.integer(0, static_cast<std::int64_t>(open.size()) - 1));
      command.type = CommandType::Cancel;
      command.order_id = open[at];
      open[at] = open.back();
      open.pop_back();
      continue;
    }
    command.type = CommandType::New;
    command.order_id = next_id++;
    command.side = random.chance(0.5) ? Side::Buy : Side::Sell;
    command.quantity = static_cast<std::uint32_t>(random.integer(1, 100));
    const bool immediate = kind >= 0.9;
    command.time_in_force =
        immediate ? TimeInForce::ImmediateOrCancel : TimeInForce::GoodTillCancel;
    const std::int64_t away = immediate ? random.integer(-10, 0) : random.integer(-2, 50);
    command.price = 32'768 + (command.side == Side::Buy ? -away : away);
    if (!immediate) open.push_back(command.order_id);
  }
  return commands;
}

}  // namespace signalforge::exchange
