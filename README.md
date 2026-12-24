# SignalForge

A stock research engine in C++20. It ranks stocks and backtests the ranking using only what was known on each simulated day.

> **Status: design stage.** This repository contains only this README so far. Everything below is planned, and there are no results yet.

## Why

Backtests often look better than they should because they use information nobody had at the time. A company's December results, published in February, should not influence a trade in January. Stocks that were later delisted should not vanish from the past.

SignalForge is built to prevent those errors, and to include tests that show it does.

## How it will work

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

## How it will be checked

| Test | What must hold |
| --- | --- |
| Reference match | A separate, simple Python version produces the same trades and equity curve, within a stated tolerance |
| Future scramble | Randomizing all data after day T leaves every decision up to T unchanged |
| Planted signal | The engine finds a signal hidden in synthetic data, and finds none in pure noise |
| Accounting | Cash plus holdings equals equity every day, and splits and dividends create no profit |
| Determinism | Results are identical at every thread count |

## Roadmap

Each milestone must pass its check before the next one starts.

| | Milestone | Done when |
| --- | --- | --- |
| ☐ | **1. Skeleton:** CMake, CI, data models, synthetic market generator | CI passes on a clean clone |
| ☐ | **2. Backtester** on synthetic data, with the Python reference | Reference, scramble and accounting tests pass |
| ☐ | **3. Real market data** | Sampled values match the original SEC filings |
| ☐ | **4. Factors and ranking** | One command produces the full evaluation |
| ☐ | **5. Performance:** benchmarks and parallel parameter sweeps | Someone else can reproduce the synthetic results |
| ☐ | **6. Filing reader** | Accuracy is reported on filings held out from prompt tuning |
| ☐ | **7. Daily report** | To be defined |

## Planned tools

C++20, CMake, GoogleTest, Google Benchmark and DuckDB. Python is used only for the reference backtester and experiments. The target environment is Ubuntu, including WSL2.

Build instructions will be added with milestone 1.

## Data

The repository will ship with a synthetic market generator, so the tests and examples need no paid data or API key. Licensed market data will not be committed.

## Disclaimer

SignalForge is a research and engineering project. It is not investment advice, and it does not place trades.
