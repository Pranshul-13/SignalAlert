#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "signalforge/exchange/messages.hpp"

namespace signalforge::exchange {

// An append-only log of the commands, in the order they are applied. Replaying it into an empty
// book with the same limits rebuilds the book.
//
// After flush() returns, the commands survive the death of the process. They survive a power cut
// only with `sync`.
class Journal {
 public:
  static constexpr std::size_t kBatch = 256;

  // Opens or creates the log and passes each stored command to `replay`. A last record that a
  // crash left incomplete is cut off. Throws std::runtime_error if the file can't be used, is
  // not a journal, or is damaged before its end.
  Journal(const std::string& path, bool sync, const std::function<void(const Command&)>& replay);
  Journal(const Journal&) = delete;
  Journal& operator=(const Journal&) = delete;
  ~Journal();

  // Buffers a command. At most kBatch may be waiting for flush().
  void append(const Command& command);
  // Writes what is buffered. Throws std::runtime_error if it can't.
  void flush();
  // The number of commands stored or buffered.
  std::uint64_t size() const { return count_; }

 private:
  struct Record {
    std::uint64_t sequence{};
    Command command{};
    std::uint32_t crc{};
    std::uint32_t reserved{};
  };
  static_assert(sizeof(Record) == 48);

  int file_ = -1;
  bool sync_ = false;
  std::uint64_t count_ = 0;
  std::vector<Record> pending_;
};

}  // namespace signalforge::exchange
