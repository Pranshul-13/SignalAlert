// The order book server. Run with --help for the options.
#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

#include "signalforge/exchange/server.hpp"

namespace {

std::atomic<bool> stop_requested{false};
static_assert(std::atomic<bool>::is_always_lock_free);

void request_stop(int) { stop_requested.store(true); }

void announce(std::uint16_t port) { std::cout << "listening on port " << port << std::endl; }

constexpr const char* kUsage =
    "usage: signalforge_exchange --journal FILE [--port N] [--sync] [--snapshot FILE]\n"
    "                            [--replay-only]\n";

}  // namespace

int main(int argc, char** argv) {
  namespace exchange = signalforge::exchange;
  try {
    exchange::ServerOptions options;
    std::string snapshot_path;
    bool replay_only = false;
    for (int i = 1; i < argc; ++i) {
      const std::string name = argv[i];
      const auto value = [&]() -> std::string {
        if (++i >= argc) throw std::invalid_argument(name + " needs a value");
        return argv[i];
      };
      if (name == "--journal") {
        options.journal_path = value();
      } else if (name == "--snapshot") {
        snapshot_path = value();
      } else if (name == "--port") {
        const int port = std::stoi(value());
        if (port < 0 || port > 65535) throw std::invalid_argument("bad port");
        options.port = static_cast<std::uint16_t>(port);
      } else if (name == "--sync") {
        options.sync = true;
      } else if (name == "--replay-only") {
        replay_only = true;
      } else if (name == "--help") {
        std::cout << kUsage;
        return EXIT_SUCCESS;
      } else {
        throw std::invalid_argument("unknown option " + name);
      }
    }
    if (options.journal_path.empty()) throw std::invalid_argument("--journal is required");

    std::string snapshot;
    if (replay_only) {
      std::uint64_t commands = 0;
      snapshot = exchange::recover(options, commands);
      std::cout << "replayed " << commands << " commands\n";
    } else {
      std::signal(SIGINT, request_stop);
      std::signal(SIGTERM, request_stop);
      exchange::run_server(options, stop_requested, announce, snapshot);
    }
    if (!snapshot_path.empty()) {
      std::ofstream file(snapshot_path, std::ios::binary);
      file << snapshot;
      if (!file) throw std::runtime_error("cannot write " + snapshot_path);
    }
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << "error: " << error.what() << '\n' << kUsage;
    return EXIT_FAILURE;
  }
}
