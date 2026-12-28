#include "signalforge/exchange/server.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <exception>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#include "signalforge/exchange/journal.hpp"
#include "signalforge/exchange/spsc_ring.hpp"

namespace signalforge::exchange {
namespace {

struct Inbound {
  std::uint64_t session{};
  Command command{};
};
struct Outbound {
  std::uint64_t session{};
  Event event{};
};

constexpr std::size_t kRingSize = 1 << 14;
constexpr std::size_t kReadCommands = 128;
constexpr std::size_t kMaxSessions = 64;
constexpr std::size_t kMaxUnsent = 8U << 20;

// Spins while there is work, and sleeps briefly after a quiet spell to leave the core free.
class Backoff {
 public:
  void idle() {
    if (++spins_ < 2000) {
      std::this_thread::yield();
    } else {
      std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
  }
  void busy() { spins_ = 0; }

 private:
  int spins_ = 0;
};

struct Session {
  std::uint64_t id{};
  int socket = -1;
  std::array<char, kReadCommands * sizeof(Command)> in{};
  std::size_t in_size = 0;
  std::vector<char> out;
  std::size_t sent = 0;

  Session() = default;
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;
  ~Session() {
    if (socket >= 0) ::close(socket);
  }
  void drop() {
    if (socket >= 0) ::close(socket);
    socket = -1;
  }
};

struct Socket {
  int fd = -1;
  ~Socket() {
    if (fd >= 0) ::close(fd);
  }
};

int listen_on(std::uint16_t& port) {
  Socket listener{::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)};
  const int yes = 1;
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(port);
  socklen_t length = sizeof address;
  auto* generic = reinterpret_cast<sockaddr*>(&address);
  if (listener.fd < 0 ||
      ::setsockopt(listener.fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes) != 0 ||
      ::bind(listener.fd, generic, length) != 0 || ::listen(listener.fd, 16) != 0 ||
      ::getsockname(listener.fd, generic, &length) != 0) {
    throw std::runtime_error(std::string("cannot listen: ") + std::strerror(errno));
  }
  port = ntohs(address.sin_port);
  const int fd = listener.fd;
  listener.fd = -1;
  return fd;
}

// The matching thread: journal a batch, then apply it, then publish the events.
void match(OrderBook<>& book, Journal& journal, SpscRing<Inbound>& inbound,
           SpscRing<Outbound>& outbound, const std::atomic<bool>& stop) {
  std::array<Inbound, Journal::kBatch> batch;
  Backoff backoff;
  while (!stop.load(std::memory_order_relaxed)) {
    std::size_t count = 0;
    while (count < batch.size() && inbound.try_pop(batch[count])) ++count;
    if (count == 0) {
      backoff.idle();
      continue;
    }
    backoff.busy();
    for (std::size_t i = 0; i < count; ++i) journal.append(batch[i].command);
    journal.flush();
    for (std::size_t i = 0; i < count; ++i) {
      book.apply(batch[i].command, [&](const Event& event) {
        while (!outbound.try_push({batch[i].session, event})) {
          if (stop.load(std::memory_order_relaxed)) return;
          std::this_thread::yield();
        }
      });
    }
  }
}

// The network thread.
void serve(int listener, SpscRing<Inbound>& inbound, SpscRing<Outbound>& outbound,
           const std::atomic<bool>& stop, const std::atomic<bool>& failed) {
  std::vector<std::unique_ptr<Session>> sessions;
  std::vector<pollfd> polled;
  std::uint64_t next_id = 1;
  Backoff backoff;
  while (!stop.load(std::memory_order_relaxed) && !failed.load(std::memory_order_relaxed)) {
    bool worked = false;

    Outbound reply;
    for (std::size_t i = 0; i < kRingSize && outbound.try_pop(reply); ++i) {
      worked = true;
      for (const auto& session : sessions) {
        if (session->id != reply.session || session->socket < 0) continue;
        const auto* bytes = reinterpret_cast<const char*>(&reply.event);
        session->out.insert(session->out.end(), bytes, bytes + sizeof reply.event);
        // A client that stops reading must not use up the memory.
        if (session->out.size() - session->sent > kMaxUnsent) session->drop();
      }
    }

    polled.clear();
    polled.push_back({listener, POLLIN, 0});
    for (const auto& session : sessions) polled.push_back({session->socket, POLLIN, 0});
    if (::poll(polled.data(), polled.size(), 0) < 0 && errno != EINTR) {
      throw std::runtime_error(std::string("poll failed: ") + std::strerror(errno));
    }

    for (std::size_t i = 0; i < sessions.size(); ++i) {
      Session& session = *sessions[i];
      const bool readable = (polled[i + 1].revents & (POLLIN | POLLHUP | POLLERR)) != 0;
      // Read only what surely fits in the ring. A client that sends faster than the book
      // can take is slowed by TCP.
      if (session.socket >= 0 && readable && inbound.free_space() >= kReadCommands) {
        const ssize_t got = ::recv(session.socket, session.in.data() + session.in_size,
                                   session.in.size() - session.in_size, 0);
        if (got > 0) {
          worked = true;
          session.in_size += static_cast<std::size_t>(got);
          std::size_t used = 0;
          for (; used + sizeof(Command) <= session.in_size; used += sizeof(Command)) {
            Inbound message{session.id, {}};
            std::memcpy(&message.command, session.in.data() + used, sizeof(Command));
            inbound.try_push(message);
          }
          std::memmove(session.in.data(), session.in.data() + used, session.in_size - used);
          session.in_size -= used;
        } else if (got == 0 || (errno != EAGAIN && errno != EINTR)) {
          session.drop();
        }
      }
      if (session.socket >= 0 && session.sent < session.out.size()) {
        const ssize_t sent = ::send(session.socket, session.out.data() + session.sent,
                                    session.out.size() - session.sent, MSG_NOSIGNAL);
        if (sent > 0) {
          worked = true;
          session.sent += static_cast<std::size_t>(sent);
          if (session.sent == session.out.size()) {
            session.out.clear();
            session.sent = 0;
          } else if (session.sent > (1U << 20)) {
            session.out.erase(session.out.begin(),
                              session.out.begin() + static_cast<std::ptrdiff_t>(session.sent));
            session.sent = 0;
          }
        } else if (errno != EAGAIN && errno != EINTR) {
          session.drop();
        }
      }
    }
    std::erase_if(sessions, [](const auto& session) { return session->socket < 0; });

    if ((polled[0].revents & POLLIN) != 0) {
      const int client = ::accept4(listener, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
      if (client >= 0) {
        if (sessions.size() >= kMaxSessions) {
          ::close(client);
        } else {
          const int yes = 1;
          ::setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof yes);
          auto session = std::make_unique<Session>();
          session->id = next_id++;
          session->socket = client;
          session->out.reserve(1U << 20);
          sessions.push_back(std::move(session));
          worked = true;
        }
      }
    }
    worked ? backoff.busy() : backoff.idle();
  }
}

}  // namespace

void run_server(const ServerOptions& options, const std::atomic<bool>& stop,
                void (*ready)(std::uint16_t port), std::string& snapshot) {
  OrderBook<> book(options.limits);
  Journal journal(options.journal_path, options.sync,
                  [&](const Command& command) { book.apply(command, [](const Event&) {}); });
  std::uint16_t port = options.port;
  const Socket listener{listen_on(port)};
  SpscRing<Inbound> inbound(kRingSize);
  SpscRing<Outbound> outbound(kRingSize);

  std::atomic<bool> finished{false};
  std::atomic<bool> failed{false};
  std::exception_ptr matching_error;
  std::thread matcher([&] {
    try {
      match(book, journal, inbound, outbound, finished);
    } catch (...) {
      matching_error = std::current_exception();
      failed.store(true);
    }
  });
  try {
    if (ready != nullptr) ready(port);
    serve(listener.fd, inbound, outbound, stop, failed);
  } catch (...) {
    finished.store(true);
    matcher.join();
    throw;
  }
  finished.store(true);
  matcher.join();
  if (matching_error) std::rethrow_exception(matching_error);
  snapshot.clear();
  book.snapshot(snapshot);
}

std::string recover(const ServerOptions& options, std::uint64_t& commands) {
  OrderBook<> book(options.limits);
  const Journal journal(options.journal_path, false,
                        [&](const Command& command) { book.apply(command, [](const Event&) {}); });
  commands = journal.size();
  std::string snapshot;
  book.snapshot(snapshot);
  return snapshot;
}

}  // namespace signalforge::exchange
