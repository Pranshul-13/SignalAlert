# SignalForge

A stock research engine in C++20. It ranks stocks and backtests the ranking using only what was known on each simulated day.

> **Status: early development.** It can rank stocks on 18 factors, backtest the ranking, compare it with a benchmark and test many settings in parallel, and a separate Python version checks every trade. Real prices and company financials can be imported, and were checked against SEC filings. There are no meaningful results on real stocks yet, because the free data sample holds only companies that survived. A language model reads figures from earnings releases with 94.4% accuracy on held-out companies, and rates news, which is shown beside the ranking. One command updates a daily report of the ranking with the news beside it.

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

### Rank stocks and evaluate the ranking

```bash
./build/release/signalforge rank --out out/rank
./build/release/signalforge evaluate --out out/evaluation
python3 reference/backtest.py out/evaluation/ranking out/evaluation/market
```

`rank` lists the highest and lowest scores on the market's last day and writes every factor to `ranking.csv`. The score combines fundamentals (35), momentum (29), valuation (24) and risk (12). These weights were chosen in advance, not fitted. [docs/ranking.md](docs/ranking.md) defines every factor and rule.

`evaluate` trades the ranking every 21 days, after costs, and compares it with equal holdings of every ranked stock. It also runs a walk-forward version, which chooses its weights using only periods that have already ended. The last command repeats one of the three backtests in Python.

**Can the evaluation be trusted?** `tools/check_evaluation.py` runs it on 200 synthetic markets of 200 stocks. An evaluation that reports luck as skill, or misses a real signal, would show up here:

| Hidden signal | Ranking correlation: mean t-statistic | Markets where it is above 2 | Excess return: mean t-statistic | Markets where it is above 2 |
| --- | ---: | ---: | ---: | ---: |
| None, without trading costs | -0.05 | 1.5% | -0.05 | 1.0% |
| None | -0.05 | 1.5% | -0.44 | 0.5% |
| Default (0.0005 a day) | 2.52 | 67% | 1.16 | 26% |
| Strong (0.002 a day) | 12.51 | 100% | 8.45 | 100% |

With nothing to find, the ranking trails the benchmark by its trading costs. With the weak default signal, about four years of trading is usually too short to prove an excess return, even though the signal is there. These figures say nothing about real stocks.

```bash
python3 tools/check_evaluation.py build/release/signalforge --securities 200 --signal 0
```

### Try many settings at once

```bash
./build/release/signalforge sweep --out out/sweep
```

`sweep` runs every combination of six weightings, three numbers of holdings and three trading intervals in parallel. The results are identical at every thread count.

It then checks whether the best of them is better than luck. On the default market, the best of 54 backtests has a 1.0% chance of looking that good without skill if it were the only one tried. After counting all 54, the chance is 18.6%, so it proves nothing.

With 500 stocks over ten years, a sweep takes 1.2 seconds on a 2-core machine with 4 hardware threads, against 23.2 seconds on one thread without sharing factor scores between backtests. [docs/performance.md](docs/performance.md) has the measurements and how to repeat them.

### Run a backtest

```bash
./build/release/signalforge backtest --out out/demo --days 750
python3 reference/backtest.py out/demo
```

The first command generates a market and trades it: every five days it moves towards equal holdings of the 20 stocks with the highest net margin. It writes the orders, fills, effects of corporate actions and daily values as CSV files. The second command repeats the backtest in Python from the market files and reports any difference. Run `signalforge --help` for the options.

Trades happen at the next open, never at a price the decision could have seen. They pay a spread and a price impact that grows with order size, and are limited to 1% of the stock's average daily volume. By default a bankruptcy loses the whole holding.

Scoring by net margin alone exists to test the engine. It is not meant as a strategy. `--strategy ranking` uses the full ranking.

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

**Delisted companies** are imported too. Holders of a company bought for cash get the recorded cash per share. Holders in other deals get the last closing price, which already reflects the deal. A bankruptcy, a removal by the exchange or a delisting without a reason loses the whole holding, unless `--delisting-loss` says otherwise. The importer stops with an error if the records contradict each other.

This part has only been tested on made-up tables that follow [Sharadar's documentation](https://sharadar.com/docs/actions), because the free sample has no delisted companies. For the same reason, a backtest on the sample says nothing about how good a strategy is. Changes to a depositary receipt's ratio and mergers of blank-check companies are not supported yet.

### What the synthetic market contains

- Stock splits, dividends, cash mergers and bankruptcies.
- Late listings, ticker changes and tickers reused by a different company.
- Quarterly statements published weeks after the quarter ends, some of them later restated.
- A hidden signal in first-reported net margins that predicts returns. `--signal 0` turns it off, leaving a market where nothing is predictable.

It is simplified: every weekday is a trading day, and session times ignore daylight saving.

## Why

Backtests often look better than they should because they use information nobody had at the time. A company's December results, published in February, should not influence a trade in January. Stocks that were later delisted should not vanish from the past.

SignalForge is built to prevent those errors, and to include tests that show it does.

## Design

```mermaid
flowchart LR
    A[Market data and<br/>company financials] --> B[Point-in-time store]
    B -->|"as_of(cutoff)"| C[Factors]
    C --> D[Ranking]
    D --> E[Backtester]
    D --> F[Daily report]
    G[Company filings] --> H[LLM filing reader]
    H --> I[Accuracy report]
```

**Point-in-time store.** Each record keeps the period it describes and the time it became known. All reads go through `as_of(cutoff)`, which returns nothing that became known later.

**Factors and ranking.** Each stock is scored on fundamentals, momentum, valuation and risk, relative to the other ranked stocks. Fundamentals and valuation are compared within the sector when it is large enough. The backtester and the daily report run the same ranking code.

**Backtester.** Each simulated day runs in a fixed order, so a decision can't use the price it trades at:

1. Apply splits, dividends, mergers and delistings.
2. Fill the previous evening's orders at the open, with costs.
3. Value the portfolio at the close.
4. Rank stocks using data known by the evening cutoff.
5. Queue orders for the next open.

**Filing reader.** A language model extracts seven figures from earnings releases, and its accuracy is measured against the company's later quarterly filing. The test set has 270 real releases of 30 companies. On the 20 companies held out from all tuning, Amazon Nova 2 Lite reads 94.4% of 996 figures correctly. A reader with fixed rules and no model reaches 70.5%. On copies with changed figures it does equally well, so it reads instead of remembering. It is measured on its own and is not part of the daily report. [docs/filing-reader.md](docs/filing-reader.md) explains the measurements.

**News reader.** The same model rates news about 30 companies as good, bad or neutral. Its 10,839 ratings were compared with a person and with the market, by rules fixed before any price was seen. They fit the moves of the same day a little (rank correlation 0.045) and those of the next 5 days not at all. So news is shown beside a stock's score and never changes it. `docs/news-reader.md` has the results.

**Track record.** The daily command saves each ranking before the next open. `python3 -m news_reader.track` compares the saved rankings with the returns that followed, by rules fixed before any result was seen. It gives no verdict before 12 separate periods of 21 trading days, about a year. [docs/track-record.md](docs/track-record.md) has the rules and the reasons.

## How it is checked

All of these run in CI.

| Test | What must hold |
| --- | --- |
| Reference match | A separate, simple Python version produces the same trades, with prices and daily values equal to a relative tolerance of 1e-9 |
| Future scramble | Randomizing all data after day T leaves every decision up to T unchanged |
| Planted signal | The engine and the evaluation find a signal hidden in synthetic data, and find none in pure noise |
| Accounting | Trades and corporate actions alone explain the cash and holdings of every day, and splits and dividends create no profit |
| Determinism | A sweep writes identical files at every thread count, and ThreadSanitizer finds no data races |

## Order book server

A second component: a price-time priority limit order book with a binary TCP protocol, lock-free
queues between its threads and a write-ahead log for crash recovery.
[docs/exchange.md](docs/exchange.md) has the design, the measurements and their limits.

## Roadmap

Each milestone must pass its check before the next one starts.

| | Milestone | Done when |
| --- | --- | --- |
| ☑ | **1. Skeleton:** CMake, CI, data models, synthetic market generator | CI passes on a clean clone |
| ☑ | **2. Backtester** on synthetic data, with the Python reference | Reference, scramble and accounting tests pass |
| ☑ | **3. Real market data** | Sampled values match the original SEC filings |
| ☑ | **4. Factors and ranking** | One command produces the full evaluation |
| ☑ | **5. Performance:** benchmarks and parallel parameter sweeps | Someone else can reproduce the synthetic results |
| ☑ | **6. Filing reader** | Accuracy is reported on filings held out from prompt tuning |
| ☑ | **7. Daily report:** the ranking of real companies with their news beside it | One command updates it with the newest prices and news |

## Tools

C++20, CMake, GoogleTest and Google Benchmark are in use. DuckDB may follow. Python is used for the reference backtester, the filing and news readers, the daily command and data tools. The target environment is Ubuntu, including WSL2.

## Data

The tests and examples run on the synthetic market, so they need no paid data or API key. Licensed market data is not committed.

## Disclaimer

SignalForge is a research and engineering project. It is not investment advice, and it does not place trades.
