# Order book server

A limit order book for one instrument with price-time priority, behind a binary TCP protocol, with
a write-ahead log. It is separate from the ranking engine: it takes orders sent to it, and builds
nothing from daily bars. Linux only.

```bash
cmake --preset release && cmake --build --preset release
./build/release/signalforge_exchange --journal out/orders.wal --port 9000
./build/release/signalforge_exchange_load --port 9000 --rate 100000 --seconds 10   # other shell
```

## How it works

```
clients -> network thread -> SPSC ring -> matching thread -> SPSC ring -> network thread
                                          journal, then book
```

- **Orders:** limit orders that rest or are cancelled at once if unfilled, and cancellations.
  Prices are whole ticks in a fixed range. There are no market orders or amendments.
- **Messages:** fixed size, 32 bytes in and 40 out (`messages.hpp`). Every command ends with a
  `Done` event.
- **No allocation in matching:** orders come from a pool made at the start, the id index is a fixed
  table, and price levels are an array. A test counts calls to `operator new`. This covers the book;
  the network thread still grows its send buffers when a client is slow.
- **Journal:** the matching thread writes a batch of commands before applying any of them, so no
  reply is sent for a command that isn't stored. Records carry a sequence number and a CRC. An
  incomplete last record is cut off; damage before it stops the server.
- **Security:** none. It listens on 127.0.0.1 only, and any client may cancel any order.

## Crash recovery

`tests/exchange_recovery_test.py` kills the server with `SIGKILL` while orders are arriving, at
three points, and replays the journal. The recovered book must equal, byte for byte, the book that
a separate Python version of the matching rules builds from the same stored commands. Every
answered command must be among them.

This shows recovery from the death of the process. Surviving a power cut needs `--sync`, which
calls `fdatasync` on each batch and has not been tested by cutting power. The server replays the
whole journal at each start: there are no checkpoints.

## Measurements

One run environment: a shared virtual machine with 2 cores (Intel Xeon at 2.1 GHz), GCC 13,
release build. The load generator ran on the same 2 cores. Expect other numbers elsewhere.

### Round trip latency

From when an order was due to be sent until its last reply was read, over loopback TCP, for 10
seconds. **This is not wire-to-wire latency**, which needs timestamps from network hardware.
Medians of 3 runs, in microseconds:

| Orders a second | p50 | p99 | p99.9 |
| ---: | ---: | ---: | ---: |
| 100,000 | 9.1 | 25 | 458 |
| 300,000 | 17.8 | 51 | 822 |
| 100,000 with `--sync` (1 run) | 155 | 601 | 2,944 |

The maximum rate has not been measured.

### Memory pool against the heap

A million commands applied to the book, without network or journal. Mean of 5 runs:

| | Commands a second | L1 data misses per command | Instructions, million |
| --- | ---: | ---: | ---: |
| `new` and `delete` | 4.15 million | 4.1 | 2,660 |
| Pool | 4.73 million | 3.0 | 2,516 |

The pool is **14% faster**. The misses are **simulated** by Valgrind's cachegrind, less the cost of
setting up, not read from hardware counters.

### Lock-free ring against a locked queue

A million commands passed between two threads: a `std::queue` with a mutex and condition variable
moved 3.7 million a second, the ring 327 million. This measures the hand-over alone, not the
server, whose other work is far slower than either.

Lock contention and hardware cache misses have not been profiled: `perf` was not available.

To repeat the two comparisons:

```bash
cmake --preset benchmark && cmake --build --preset benchmark
./build/benchmark/benchmarks/signalforge_benchmarks --benchmark_filter='apply_orders|hand_over' \
    --benchmark_repetitions=5 --benchmark_report_aggregates_only=true
```
