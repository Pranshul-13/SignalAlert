// Sends made-up orders to the server at a fixed rate and reports how long replies take.
//
// The time of an order runs from when it was due to be sent to when its last reply was read, so a
// stall counts against every order that had to wait for it. It covers both TCP stacks on the same
// computer. It is not a measurement on the wire, which needs timestamps from network hardware.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "signalforge/exchange/order_flow.hpp"

int main(int argc, char** argv) {
  using namespace signalforge::exchange;
  using Clock = std::chrono::steady_clock;
  try {
    int port = 0;
    double rate = 100'000;
    double seconds = 10;
    for (int i = 1; i + 1 < argc; i += 2) {
      const std::string name = argv[i];
      if (name == "--port") {
        port = std::stoi(argv[i + 1]);
      } else if (name == "--rate") {
        rate = std::stod(argv[i + 1]);
      } else if (name == "--seconds") {
        seconds = std::stod(argv[i + 1]);
      } else {
        throw std::invalid_argument("unknown option " + name);
      }
    }
    if (port <= 0 || port > 65535 || !(rate > 0) || !(seconds > 0) || !(rate * seconds < 5e7)) {
      throw std::invalid_argument(
          "usage: signalforge_exchange_load --port N [--rate R] [--seconds S]");
    }
    const auto total = static_cast<std::size_t>(rate * seconds);
    const std::vector<Command> commands = make_order_flow(total, 1);

    const int socket = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(static_cast<std::uint16_t>(port));
    const int yes = 1;
    if (socket < 0 ||
        ::connect(socket, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0) {
      throw std::runtime_error("cannot connect");
    }
    ::setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof yes);

    std::vector<std::int64_t> latency(total);
    std::vector<char> buffer(1 << 16);
    std::size_t held = 0;
    std::size_t sent_bytes = 0;
    std::size_t done = 0;
    const double interval = 1e9 / rate;
    const auto start = Clock::now();
    const auto due = [&](std::size_t i) {
      return static_cast<std::int64_t>(static_cast<double>(i) * interval);
    };
    const auto now = [&] {
      return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    };
    const auto* out = reinterpret_cast<const char*>(commands.data());
    const std::size_t out_size = total * sizeof(Command);

    while (done < total) {
      const std::int64_t time = now();
      const std::size_t owed =
          std::min(total, static_cast<std::size_t>(static_cast<double>(time) / interval) + 1);
      if (sent_bytes < owed * sizeof(Command)) {
        const ssize_t sent = ::send(socket, out + sent_bytes, owed * sizeof(Command) - sent_bytes,
                                    MSG_DONTWAIT | MSG_NOSIGNAL);
        if (sent > 0) {
          sent_bytes += static_cast<std::size_t>(sent);
        } else if (errno != EAGAIN && errno != EINTR) {
          throw std::runtime_error("send failed");
        }
      }
      const ssize_t got = ::recv(socket, buffer.data() + held, buffer.size() - held, MSG_DONTWAIT);
      if (got == 0 || (got < 0 && errno != EAGAIN && errno != EINTR)) {
        throw std::runtime_error("the server closed the connection");
      }
      if (got > 0) {
        const std::int64_t received = now();
        held += static_cast<std::size_t>(got);
        std::size_t used = 0;
        for (; used + sizeof(Event) <= held; used += sizeof(Event)) {
          Event event;
          std::memcpy(&event, buffer.data() + used, sizeof event);
          if (event.type != EventType::Done || event.tag >= total) continue;
          latency[event.tag] = received - due(event.tag);
          ++done;
        }
        std::memmove(buffer.data(), buffer.data() + used, held - used);
        held -= used;
      } else if (sent_bytes == out_size || now() < due(owed)) {
        pollfd wait{socket, POLLIN, 0};
        ::poll(&wait, 1, 0);
        ::sched_yield();
      }
    }
    const double elapsed = static_cast<double>(now()) / 1e9;
    ::close(socket);

    std::sort(latency.begin(), latency.end());
    const auto at = [&](double share) {
      const auto i = static_cast<std::size_t>(share * static_cast<double>(total - 1));
      return static_cast<double>(latency[i]) / 1000.0;
    };
    std::cout << "orders " << total << ", target " << rate << "/s, achieved "
              << static_cast<double>(total) / elapsed << "/s\n"
              << "microseconds: p50 " << at(0.5) << ", p99 " << at(0.99) << ", p99.9 " << at(0.999)
              << ", max " << at(1.0) << '\n';
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << "error: " << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
