# Track record

`news_reader.daily` saves the first ranking of each day of prices before anyone knows what happens next. This command compares those rankings with what the stocks did afterwards:

```bash
python3 -m news_reader.track
```

It reads `out/history` and the prices of the last daily run. It needs no key and downloads nothing. It prints no company and no price, only dates and results. Windows also needs `python -m pip install tzdata`.

Unlike a backtest, this can't be tuned on the past. It is still a test on 30 large companies that are listed today, and the files are on your own computer, so it proves nothing to anyone else.

## Rules

They were fixed on December 30, 2026, before any result was seen. Don't change them because of the results. If the rules of the ranking change, start a new history, or two different rankings are mixed.

- **Start:** the first open in New York after the ranking was saved. Of several rankings saved before the same open, only the last one counts.
- **Return:** from that open to the close of the last day of the period, with splits, dividends, mergers and bankruptcies. Trading costs are not included.
- **Main measure:** the rank correlation between score and return over 21 trading days. 0 means no relation.
- **Second measure:** the mean return of the 10 best scores less that of all ranked companies.
- **Side look:** both measures over 5 trading days. It gives numbers sooner, but it is not the main test.
- **Separate periods:** the summary uses the first finished ranking, then the next one that starts after it ended, and so on. A ranking that is still running is shown, but not counted.
- **When to judge:** after 12 separate periods, about a year, and then once a year. Before 12, the command gives no t-statistic.

## Why so strict

These figures come from simulations of 30 stocks with independent returns, not from real stocks.

**Overlapping periods look like evidence.** Rankings of neighboring days are nearly the same and share most of their returns. With no skill at all, over a year of daily rankings, the t-statistic was beyond 2 in either direction in 64% of 300 trials if every ranking counted. With separate periods it was 5%.

**A year is short.** This is how often the t-statistic was above 2 in 1,500 trials:

| True rank correlation | 12 periods, 1 year | 24 | 36 | 60, 5 years |
|---|---:|---:|---:|---:|
| 0, no skill | 3% | 3% | 3% | 2% |
| 0.05 | 17% | 24% | 33% | 48% |
| 0.10 | 43% | 67% | 83% | 96% |

So a weak result after one year doesn't show that the ranking is useless, and only a strong effect would be clear by then.

**Looking often finds luck.** Checking after each period from the 12th to the 60th, a ranking without skill passes 2 at some point in 12% of trials.

## How it is checked

- The tests use made-up prices with results worked out by hand.
- On a generated market with many splits, dividends, mergers and bankruptcies, 11,934 returns were equal to those of `reference/backtest.py`, which was written separately.
