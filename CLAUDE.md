# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

SignalForge is a C++20 engine that ranks stocks and backtests the ranking using only what was known on each simulated day. The repository is named SignalAlert; the project, namespace, include directory and binary are all `signalforge`. The README holds the roadmap and its status. Keep both current when a milestone changes.

## Commands

```bash
cmake --preset release -DSIGNALFORGE_WERROR=ON   # Presets: debug, release, sanitize, thread, benchmark
cmake --build --preset release
ctest --preset release

# One test or group
ctest --preset release -R '^reference\.eventful'
./build/release/tests/signalforge_tests --gtest_filter='FutureScramble.*'

# Run a backtest, then check it against the Python reference
./build/release/signalforge backtest --out out/demo --days 750
python3 reference/backtest.py out/demo

# Rank stocks, or compare the ranking with a benchmark and check one strategy
./build/release/signalforge rank --out out/rank
./build/release/signalforge evaluate --out out/evaluation
python3 reference/backtest.py out/evaluation/walk_forward out/evaluation/market

# Test many settings in parallel, with a check against luck
./build/release/signalforge sweep --out out/sweep

# Data races, and benchmarks
cmake --preset thread && cmake --build --preset thread && ctest --preset thread
cmake --preset benchmark && cmake --build --preset benchmark
./build/benchmark/benchmarks/signalforge_benchmarks --benchmark_filter=Sweep

# After changing the evaluation: t-statistics must average 0 when there is no signal
python3 tools/check_evaluation.py build/release/signalforge --securities 200 --signal 0 --half-spread 0 --impact 0

# Import real data that is already in data/sharadar, then check it against SEC filings
./build/release/signalforge import --from data/sharadar --out data/market
python3 tools/check_sec_filings.py data/market data/sec

# Filing reader: build the test set, read it with fixed rules, score the answers
python3 -m filing_reader.build --contact EMAIL
python3 -m filing_reader.baseline --out out/baseline.jsonl
python3 -m filing_reader.score out/baseline.jsonl
python3 -m filing_reader.read --model ID --input-price X --output-price Y --dry-run   # Without --dry-run it costs money.
python3 tests/filing_reader_test.py

# News reader: its results and all commands are in docs/news-reader.md
python3 -m news_reader.reaction   # Needs data/news, which the user downloads with their own keys.
python3 tests/news_reader_test.py
python3 -m news_reader.daily --no-rating   # Updates the report. Downloads Sharadar and Alpaca data.
python3 -m news_reader.track      # Compares the rankings in out/history with later returns.

# Format, as CI checks it
git ls-files '*.cpp' '*.hpp' | xargs clang-format-18 -i
```

CI builds the `release` and `sanitize` presets with GCC 13 and Clang 18, with warnings as errors, and checks formatting with clang-format 18. It also runs the parallel tests under ThreadSanitizer, and the benchmarks on pull requests. Run `release`, `sanitize`, `thread` and the formatter before pushing. The Clang sanitizer build also needs `libclang-rt-18-dev`. To change compiler, set `CC` and `CXX` and delete that preset's folder in `build/` first.

Source and test files are listed by name in `CMakeLists.txt` and `tests/CMakeLists.txt`, so add new ones there.

## Architecture

```
generate_synthetic_market or load_sharadar -> MarketData -> validate -> PointInTimeStore
PointInTimeStore -> as_of(cutoff) -> MarketView -> Ranker -> run_backtest -> CSV files
CSV files -> reference/backtest.py repeats the run and compares
```

- **`models.hpp`** defines plain rows. `MarketData` tables have a required sort order, given in the comments there and enforced by `validate()`.
- **`load_sharadar`** converts vendor tables to `MarketData`. Sharadar restates history for later splits, so the importer converts prices, volumes, dividends and share counts back to what was true on the day. `sharadar.hpp` lists the approximations. CTest checks it by a round trip through a generated market with delistings and trading halts.
- **`PointInTimeStore`** owns the data and has two audiences. Strategies may only use `as_of(cutoff)`, which returns a `MarketView`. `bar_on()` and `actions_on()` are for the simulator, because they expose the current day.
- **`run_backtest`** runs each day in a fixed order: corporate actions, fills at the open, valuation at the close, then scoring and queuing orders for the next open. The order is what stops a decision from using the price it trades at.
- **`Ranker`** scores all eligible securities together, because factors are compared between stocks. `Scorer` scores one at a time and is wrapped by `score_each`. `net_margin_score` exists only to test the engine.
- **`score_factors`** in `ranking.cpp` computes the 18 factors and four group scores. `docs/ranking.md` holds the exact rules.
- **`make_ranker`** in `strategy.cpp` builds each strategy. The walk-forward one remembers earlier decisions, so make a new one for every backtest.
- **`evaluate`** runs the ranking, the walk-forward version and an equal-weight benchmark over the same days with the same costs.
- **`run_sweep`** runs many backtests on `parallel_for`. `FactorTable` computes factor scores once per date and shares them, because they don't depend on weights, positions or costs. `reality_check` corrects the best result for the number of tries.
- **`reference/backtest.py`** is an independent, deliberately slow version of the engine. CTest runs it on every strategy, on generated markets and an imported one.
- **`filing_reader/`** is a Python package beside the engine. It measures how well a program reads earnings releases. `docs/filing-reader.md` explains the test set and every number. `read.py` asks a model through a provider with `settings()` and `ask()`. `bedrock.py` is the only file that needs boto3.
- **`news_reader/`** rates news with a model and compares the ratings with a person and with market moves. It reuses the runner and the provider of the filing reader.

- **`exchange/`** (`include/signalforge/exchange`, `src/exchange`) is a limit order book server, apart
  from the ranking engine. `docs/exchange.md` explains it and its measurements. Linux only.

## Rules that keep results honest

- Never ask for, print or store a cloud key. The user runs paid models on their own computer.
- In the filing reader, develop prompts and rules on the `dev` split only. Score the `test` split once, when they are final, and report that number.
- Don't change the news prompt because of the 120 articles that a person rated, or the rules in `news_reader/reaction.py` because of its results. The same holds for the rules of the track record in `docs/track-record.md`.
- Every row that can become public later than the date it describes has a `known_at`. Never infer availability from `date`, `effective` or `period_end`.
- Never pass `PointInTimeStore`, `MarketData` or a delisting date to a scorer. A delisting reaches a strategy only as an announced corporate action.
- Key everything by `SecurityId`. Tickers are renamed and reused.
- Prices are as traded, not adjusted for splits or dividends. The simulator applies corporate actions to holdings and to queued orders.
- A restatement is a new row with a higher `revision`. Never overwrite the first-reported figures.
- A change to trading or ranking goes into both the C++ and `reference/backtest.py`. For ranking, change `docs/ranking.md` first. Write the Python from the intended rule, not by translating the C++, or both will share the same bug. Never loosen its tolerance to make a test pass.
- Do not tune the default weights, factors or thresholds on results. Any choice made from data belongs in the walk-forward strategy, which only sees periods that have ended.
- `shares_outstanding` is as of `known_at`, not `period_end`. Market value must apply only the splits after that.
- Do not weaken `FutureScramble`, `PlantedSignal` or `BacktestAccounting`. If one fails, suspect the engine first. When adding a field to a model, extend `scramble_after` in `tests/backtester_property_test.cpp` to cover it.

## Reproducibility

- Use `signalforge::Random`, not `<random>` distributions, which differ between standard libraries.
- In the market generator, each kind of event draws from its own `Stream`. Give a new kind its own stream, added at the end of the enum, so existing seeds keep their data.
- Results must be byte-identical at every thread count. In `parallel_for`, write only to a place of the index's own, combine results in index order, and give each index its own `Random` stream.
- Anything that affects factor scores must be part of `FactorTable`'s inputs or its eligibility check.
- Never quote the best row of a sweep without its reality check.
- Iterate in a defined order wherever floating-point sums are involved. This is why positions are in a `std::map`.

## Known limits

- The free Sharadar sample, which is all that `tools/fetch_sharadar.py` downloads, holds only companies that are still listed. Results on it have survivorship bias and must not be presented as evidence that a strategy works.
- Importing delisted companies has only been tested on made-up tables that follow the vendor's documentation. Check it against real delistings before relying on it.
- The importer stops on `adrratiosplit`, `spacmerger` and `spacunitseparation`.
- A delisting without a reason, or by an exchange or regulator, counts as a bankruptcy. Deals that are not purely for cash pay the last close.
- A stock can be held on days when it does not trade. It is then worth its last close, less any split or dividend since, in both the engine and the reference.
- Session times are fixed in UTC and ignore daylight saving. The importer stamps every bar 21:00 UTC, and `validate()` rejects earlier times.
- Sharadar gives no announcement dates for splits and dividends, so they count as known from the start of the day they take effect. Filings count as known from the day after they were filed.
- The filing reader has been scored on the `test` split: 70.5% for the fixed rules and 94.4% for Amazon Nova 2 Lite. Don't change the rules or the prompt because of these results, or they stop being held-out ones.
- The news ratings don't predict returns of the next 5 days, so they must not be presented as a signal. `docs/news-reader.md` has the numbers.
- Statements are quarterly. A trailing-year figure needs four consecutive quarters.
- Prices are as traded, so any return over several days must be adjusted with the splits and dividends in the `MarketView`.

## Scope decisions

Where the original project specification differs from the README, the README wins.

- The core must work with every language model integration disabled. Model output never changes a score.
- The AI feature is the filing reader, not a semantic news cache. Models run through Amazon Bedrock first, behind an interface that another provider can implement. Tests and CI must not need a model or a key.
- Models are keyed by `SecurityId`, although the specification uses tickers.
- Simulation is daily. Do not build an order book from daily bars.
- Python is for the reference, data tools and experiments, not the engine.
- Never publish an illustrative number from the specification as a measured result.

## Data

Generated output goes in `data/` or `out/`, which are ignored by git. This repository is public: never commit licensed market data, API keys or excerpts of vendor rows, including in tests, which should use the synthetic market, `HandMarket` or made-up files. This covers the news and prices in `data/news` too. Do not read licensed rows into a conversation. Write a script that reports counts or pass and fail instead. Do not run `tools/fetch_sharadar.py` unless the user has said they accept Sharadar's terms.

## Style

Google style with a 100-column limit. Names spell out what they hold. Comments give reasons and guarantees, not restatements of the code. Public functions document what they throw. Checks on floating-point input are written so that NaN fails.
