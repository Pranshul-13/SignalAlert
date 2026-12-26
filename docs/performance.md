# Performance

`signalforge sweep` runs 54 backtests of 500 generated stocks over ten years. It takes **1.2 seconds on 4 hardware threads**, down from 23.2 seconds when each backtest works alone on one thread.

## Results

Median of 3 runs on a GitHub Actions machine: Intel Xeon 6975P-C, 2 cores with 2 threads each, GCC 13. Repeated runs differed by less than 1%.

| | Time | Against the row above | Against the first row |
| --- | ---: | ---: | ---: |
| Each backtest scores its own stocks, 1 thread | 23.21 s | | |
| Shared factor scores, 1 thread | 3.24 s | 7.2x | 7.2x |
| Shared factor scores, 2 threads | 1.61 s | 2.0x | 14.4x |
| Shared factor scores, 4 threads | 1.18 s | 1.4x | 19.7x |

The last step gains less because that machine has only 2 physical cores. Nothing has been measured on more than 2 cores yet.

| Single operations, 1 thread | Time |
| --- | ---: |
| Generate the market, 0.9 million daily bars | 201 ms |
| Score 350 eligible stocks on one date, 18 factors each | 1.8 ms |
| One backtest with a decision every 5 days | 0.9 s |

To repeat them:

```bash
cmake --preset benchmark
cmake --build --preset benchmark
./build/benchmark/benchmarks/signalforge_benchmarks --benchmark_repetitions=5 --benchmark_report_aggregates_only=true
```

CI runs the same benchmarks on every pull request.

## How it got faster

**Profile first.** Callgrind showed that a ranking backtest spent 95% of its time on factor scores.

**Share the scores.** They depend on the date and the eligible stocks, not on the weights, the number of holdings or the costs. `FactorTable` computes them once for each date. Each date still uses its own point-in-time view, so sharing cannot leak the future. A backtest with other eligibility limits is refused.

**Then add threads.** Scoring the dates, running the backtests and resampling for the check against luck are each a loop of independent steps. `parallel_for` hands the next index to whichever thread is free. There is no queue, because all the work is known in advance.

**Results don't depend on threads.** Each step writes only to its own place, results are combined in a fixed order, and each resample has its own random stream. Tests compare the output files byte for byte at 1, 2, 3, 7 and 8 threads, and CI runs the parallel code under ThreadSanitizer.

**What did not help.** Keeping the dates of all price bars in compact arrays, to make lookups cheaper, saved only 5% and was removed. What remains is mostly scoring, and reading the 20-day price window of every stock at each decision.

## The best of many backtests

Trying many settings and reporting the best one is an easy way to be fooled. The sweep therefore reports White's reality check: how often the best of all the backtests would look this good if none had any skill. It resamples the daily returns in blocks, using the same days for all backtests, because they are similar to each other.

Share of generated markets in which the best of 54 backtests has a p-value below 5%:

| Hidden signal | Markets | As if it were the only one tried | Reality check |
| --- | ---: | ---: | ---: |
| None | 200 | 44% | 4% |
| None, without trading costs | 1000 | 62% | 7.7% |
| Default (0.0005 a day) | 200 | 93% | 43% |
| Strong (0.002 a day) | 200 | 100% | 100% |

**A known weakness.** Without skill or costs, the check should be fooled in 5% of markets, but it was in 7.7%. The cause is bankruptcies. A portfolio that happened to avoid them looks safer than it is, and resampling cannot show a disaster that is missing from the history. Without delistings the share is 5.5%, over 400 markets. Treat a p-value just below 5% as weak evidence.

```bash
python3 tools/check_sweep.py build/release/signalforge --signal 0 --resamples 1000
```
