#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "signalforge/exchange/order_book.hpp"

namespace signalforge::exchange {

struct ServerOptions {
  std::uint16_t port = 0;  // 0 takes any free port.
  std::string journal_path;
  bool sync = false;  // Reach the disk before each reply.
  BookLimits limits;
};

// Serves one order book on 127.0.0.1 until `stop` is set. One thread reads and writes the
// sockets, and one owns the book and the journal. Two SPSC rings join them. A command is in the
// journal before its events are sent.
//
// There is no authentication or encryption, which is why it listens only on this computer, and
// any client may cancel any order.
//
// `ready` is called with the port once clients can connect. On return, `snapshot` holds the
// book. Throws std::runtime_error if the server can't start or the journal can't be written.
void run_server(const ServerOptions& options, const std::atomic<bool>& stop,
                void (*ready)(std::uint16_t port), std::string& snapshot);

// Rebuilds the book from a journal and returns its snapshot.
std::string recover(const ServerOptions& options, std::uint64_t& commands);

}  // namespace signalforge::exchange
