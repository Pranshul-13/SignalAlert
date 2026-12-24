# SignalForge

A stock research engine in C++20. It ranks stocks and backtests the ranking using only what was known on each simulated day.

> **Status: early development.** The synthetic market generator and the backtester exist, and a separate Python version checks every trade. Real prices and company financials can be imported, and were checked against SEC filings. The full ranking and the reports described below are planned, so there are no meaningful results on real stocks yet.

## Build and run

You need CMake 3.25 or newer, Ninja, Python 3.9 or newer, and GCC 13 or Clang 18. On Ubuntu 24.04, including WSL2:

```bash
sudo apt install build-essential cmake ninja-build git
git clone https://github.com/Pranshul-13/SignalAlert.git
cd SignalAlert
cmake --preset release
cmake --build --preset release
ctest --preset release
```

The first configure downloads GoogleTest. Use the `sanitize` preset to build with the address and undefined-behavior sanitizers.

Generate a synthetic market:

```bash
./build/release/signalforge generate --out data/demo --securities 100 --days 1260 --seed 1
```

This writes CSV files for the calendar, securities, tickers, price bars, corporate actions and financial statements, plus a `manifest.json` with the settings and a content hash. The same settings give the same hash for a given build.

### Run a backtest

```bash
./build/release/signalforge backtest --out out/demo --days 750
python3 reference/backtest.py out/demo
```

The first command generates a market and trades it: every five days it moves towards equal holdings of the 20 stocks with the highest net margin. It writes the orders, fills, effects of corporate actions and daily values as CSV files. The second command repeats the backtest in Python from the market files and reports any difference. Run `signalforge --help` for the options.

Trades happen at the next open, never at a price the decision could have seen. They pay a spread and a price impact that grows with order size, and are limited to 1% of the stock's average daily volume. By default a bankruptcy loses the whole holding.

Scoring by net margin alone exists to test the engine. It is not meant as a strategy.

### Import real data

The importer reads [Sharadar](https://sharadar.com/)'s price, corporate action and fundamentals tables. Its [free sample](https://sharadar.com/sample) covers 30 large companies over the last five years and needs no account, but downloading it means accepting its [terms](https://sharadar.com/terms), which allow personal use only.

```bash
python3 tools/fetch_sharadar.py data/sharadar
./build/release/signalforge import --from data/sharadar --out data/market
python3 tools/check_sec_filings.py data/market data/sec
```

The last command compares the imported statements with what the companies filed with the SEC. `signalforge backtest --from data/sharadar --out out/real` runs a backtest on the same data.

Sharadar restates old prices, volumes, dividends and share counts for every later split. The importer converts them back to what was true on the day. Filings count as known from the day after their filing date, because the time of day is not given.

On the free sample of December 24, 2026, covering 600 statements, 2,722 of the 2,783 values that could be compared match the filings exactly. Another 15 are within 0.5%. The rest are:

- **Amazon and IBM free cash flow** (39): their filings report sales of property under items of their own, which the check can't read.
- **Caterpillar share counts** (5): up to 2.2% away from the cover of its annual report. The cause is unknown.
- **Johnson & Johnson revenue for Q4 2023 and Honeywell revenue for Q4 2025** (2): about a third too low. Sharadar subtracts the first three quarters as first reported from an annual figure that leaves out a business separated during the year.

Total debt was not checked. Sharadar also adds sales of property to free cash flow for some companies and not for others, so that figure is not fully comparable between companies.

The importer stops with an error on delisted companies and mergers, which are not supported yet. The free sample holds only large companies that are still listed, so a backtest on it says nothing about how good a strategy is.

### What the synthetic market contains

- Stock splits, dividends, cash mergers and bankruptcies.
- Late listings, ticker changes and tickers reused by a different company.
- Quarterly statements published weeks after the quarter ends, some of them later restated.
- A hidden signal in first-reported net margins that predicts returns. `--signal 0` turns it off, leaving a market where nothing is predictable.

It is simplified: every weekday is a trading day, and session times ignore daylight saving.

## Why

Backtests often look better than they should because they use information nobody had at the time. A company's December results, published in February, should not influence a trade in January. Stocks that were later delisted should not vanish from the past.

SignalForge is built to prevent those errors, and to include tests that show it does.

## Planned design

```mermaid
flowchart LR
    A[Market data and<br/>company financials] --> B[Point-in-time store]
    B -->|"as_of(cutoff)"| C[Factors]
    C --> D[Ranking]
    D --> E[Backtester]
    D --> F[Daily report]
    G[Company filings] --> H[LLM filing reader]
    H --> F
```

**Point-in-time store.** Each record keeps the period it describes and the time it became known. All reads go through `as_of(cutoff)`, which returns nothing that became known later.

**Factors and ranking.** Each stock is scored on fundamentals, momentum, valuation and risk, relative to its sector. The backtester and the daily report run the same ranking code.

**Backtester.** Each simulated day runs in a fixed order, so a decision can't use the price it trades at:

1. Apply splits, dividends, mergers and delistings.
2. Fill the previous evening's orders at the open, with costs.
3. Value the portfolio at the close.
4. Score stocks using data known by the evening cutoff.
5. Queue orders for the next open.

**Filing reader.** A language model extracts figures from earnings releases, and its accuracy is measured against the company's later quarterly filing. Its output appears in the report but never changes the score.

## How it is checked

All of these run in CI except determinism, which arrives with parallel runs in milestone 5.

| Test | What must hold |
| --- | --- |
| Reference match | A separate, simple Python version produces the same trades, with prices and daily values equal to a relative tolerance of 1e-9 |
| Future scramble | Randomizing all data after day T leaves every decision up to T unchanged |
| Planted signal | The engine finds a signal hidden in synthetic data, and finds none in pure noise |
| Accounting | Trades and corporate actions alone explain the cash and holdings of every day, and splits and dividends create no profit |
| Determinism | Results are identical at every thread count |

## Roadmap

Each milestone must pass its check before the next one starts.

| | Milestone | Done when |
| --- | --- | --- |
| ☑ | **1. Skeleton:** CMake, CI, data models, synthetic market generator | CI passes on a clean clone |
| ☑ | **2. Backtester** on synthetic data, with the Python reference | Reference, scramble and accounting tests pass |
| ☑ | **3. Real market data** | Sampled values match the original SEC filings |
| ☐ | **4. Factors and ranking** | One command produces the full evaluation |
| ☐ | **5. Performance:** benchmarks and parallel parameter sweeps | Someone else can reproduce the synthetic results |
| ☐ | **6. Filing reader** | Accuracy is reported on filings held out from prompt tuning |
| ☐ | **7. Daily report** | To be defined |

## Tools

C++20, CMake and GoogleTest are in use. Google Benchmark and DuckDB will follow. Python is used only for the reference backtester and experiments. The target environment is Ubuntu, including WSL2.

## Data

The tests and examples run on the synthetic market, so they need no paid data or API key. Licensed market data is not committed.

## Disclaimer

SignalForge is a research and engineering project. It is not investment advice, and it does not place trades.
