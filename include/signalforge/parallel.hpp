#pragma once

#include <cstddef>
#include <functional>

namespace signalforge {

// Calls work(0) to work(count - 1), each once, on up to `threads` threads including the caller's.
// Threads take the next index when they are free, so uneven work stays balanced. Returns when all
// calls have ended.
//
// `work` must not depend on the order of calls or on the thread. It should write to a place of its
// own for each index, and results should be combined afterwards in index order, so that they are
// identical at every thread count.
//
// If calls throw, the rest are skipped and the exception with the lowest index is rethrown. Throws
// std::invalid_argument if `threads` is not positive.
void parallel_for(std::size_t count, int threads, const std::function<void(std::size_t)>& work);

// Number of threads the hardware can run at once, at least 1.
int hardware_threads();

}  // namespace signalforge
