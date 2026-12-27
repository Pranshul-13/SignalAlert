#include "signalforge/exchange/journal.hpp"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <stdexcept>

namespace signalforge::exchange {
namespace {

constexpr std::array<char, 8> kMagic = {'S', 'F', 'W', 'A', 'L', '0', '0', '1'};

std::uint32_t crc32(const void* data, std::size_t size) {
  static const std::array<std::uint32_t, 256> table = [] {
    std::array<std::uint32_t, 256> result{};
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t value = i;
      for (int bit = 0; bit < 8; ++bit) {
        value = (value >> 1) ^ ((value & 1U) != 0 ? 0xEDB88320U : 0U);
      }
      result[i] = value;
    }
    return result;
  }();
  const auto* bytes = static_cast<const unsigned char*>(data);
  std::uint32_t crc = 0xFFFFFFFFU;
  for (std::size_t i = 0; i < size; ++i) {
    crc = table[(crc ^ bytes[i]) & 0xFFU] ^ (crc >> 8);
  }
  return ~crc;
}

[[noreturn]] void fail(const std::string& what) {
  throw std::runtime_error("journal: " + what + ": " + std::strerror(errno));
}

void write_all(int file, const void* data, std::size_t size) {
  const auto* bytes = static_cast<const char*>(data);
  while (size > 0) {
    const ssize_t written = ::write(file, bytes, size);
    if (written < 0) {
      if (errno == EINTR) continue;
      fail("write failed");
    }
    bytes += written;
    size -= static_cast<std::size_t>(written);
  }
}

// Returns less than `size` only at the end of the file.
std::size_t read_up_to(int file, void* data, std::size_t size) {
  auto* bytes = static_cast<char*>(data);
  std::size_t done = 0;
  while (done < size) {
    const ssize_t got = ::read(file, bytes + done, size - done);
    if (got < 0) {
      if (errno == EINTR) continue;
      fail("read failed");
    }
    if (got == 0) break;
    done += static_cast<std::size_t>(got);
  }
  return done;
}

}  // namespace

Journal::Journal(const std::string& path, bool sync,
                 const std::function<void(const Command&)>& replay)
    : sync_(sync) {
  pending_.reserve(kBatch);
  file_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
  if (file_ < 0) fail("cannot open " + path);
  try {
    // Two writers would interleave their records.
    if (::flock(file_, LOCK_EX | LOCK_NB) != 0) fail("in use: " + path);
    struct stat status {};
    if (::fstat(file_, &status) != 0) fail("cannot stat " + path);
    const auto size = static_cast<std::uint64_t>(status.st_size);

    std::array<char, 8> magic{};
    const std::size_t header = read_up_to(file_, magic.data(), magic.size());
    if (std::memcmp(magic.data(), kMagic.data(), header) != 0) {
      throw std::runtime_error("journal: not a journal: " + path);
    }
    std::uint64_t end = kMagic.size();
    if (header < kMagic.size()) {
      // New, or cut off while it was being created.
      if (::ftruncate(file_, 0) != 0 || ::lseek(file_, 0, SEEK_SET) < 0) fail("reset");
      write_all(file_, kMagic.data(), kMagic.size());
    } else {
      Record record;
      while (read_up_to(file_, &record, sizeof record) == sizeof record) {
        const std::uint32_t expected = crc32(&record, offsetof(Record, crc));
        if (record.crc != expected || record.sequence != count_) {
          if (end + sizeof record < size) {
            throw std::runtime_error("journal: damaged record " + std::to_string(count_) + " in " +
                                     path);
          }
          break;
        }
        replay(record.command);
        ++count_;
        end += sizeof record;
      }
      if (::ftruncate(file_, static_cast<off_t>(end)) != 0 ||
          ::lseek(file_, static_cast<off_t>(end), SEEK_SET) < 0) {
        fail("cannot cut off the last record of " + path);
      }
    }
  } catch (...) {
    ::close(file_);
    throw;
  }
}

Journal::~Journal() {
  if (file_ >= 0) ::close(file_);
}

void Journal::append(const Command& command) {
  Record record;
  record.sequence = count_++;
  record.command = command;
  record.crc = crc32(&record, offsetof(Record, crc));
  pending_.push_back(record);
}

void Journal::flush() {
  if (pending_.empty()) return;
  write_all(file_, pending_.data(), pending_.size() * sizeof(Record));
  pending_.clear();
  if (sync_ && ::fdatasync(file_) != 0) fail("sync failed");
}

}  // namespace signalforge::exchange
