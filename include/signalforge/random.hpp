#pragma once

#include <array>
#include <cstdint>

namespace signalforge {

// xoshiro256** seeded through SplitMix64. Standard library distributions differ between
// implementations, so the ones needed here are defined explicitly.
class Random {
 public:
  // Different streams of the same seed are independent for practical purposes.
  explicit Random(std::uint64_t seed, std::uint64_t stream = 0);

  std::uint64_t next();
  double uniform();                                           // [0, 1)
  double uniform(double low, double high);                    // [low, high)
  std::int64_t integer(std::int64_t low, std::int64_t high);  // [low, high]
  double normal();                                            // Mean 0, variance 1.
  bool chance(double probability);

 private:
  std::array<std::uint64_t, 4> state_{};
};

}  // namespace signalforge
