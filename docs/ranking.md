# How the ranking works

These are the exact rules. `src/ranking.cpp` and `reference/backtest.py` each implement them separately, and the tests compare the two. Change this file first, then both.

The factors, weights and thresholds were chosen in advance, from common practice. They were not fitted to any data, and they are not a claim that the ranking predicts returns.

## Which stocks are ranked

A stock must first be eligible: it traded today, has a full volume window, passes the price and volume limits, and has no announced merger or bankruptcy. It is ranked if it also has both of these:

- **64 daily bars**, which give 63 daily returns.
- **Four consecutive quarters** of statements, the newest ending at most 200 days ago. Quarters are consecutive if their ends are 75 to 105 days apart. For each quarter, the latest revision known at the time is used.

## Factors

Every factor is oriented so that higher is better. "Year" is the sum of the newest four quarters. "Year-ago quarter" is the fifth-newest, if it is consecutive.

| Group | Factor | Definition | Missing when |
| --- | --- | --- | --- |
| Fundamentals | `net_margin` | Year's net income / year's revenue | Revenue is not positive |
| | `revenue_growth` | Newest quarter's revenue / year-ago quarter's, less 1 | No year-ago quarter, or its revenue is not positive |
| | `earnings_growth` | (Newest quarter's net income - year-ago quarter's) / year-ago quarter's revenue | As above |
| | `return_on_equity` | Year's net income / newest equity | Equity is not positive |
| | `cash_flow_margin` | Year's free cash flow / year's revenue | Revenue is not positive |
| | `low_debt` | -(Newest debt / newest equity) | Equity is not positive |
| Momentum | `return_5d` | Total return over 5 trading days | |
| | `return_21d` | Over 21 trading days, about 30 calendar days | |
| | `return_63d` | Over 63 trading days, about 90 calendar days | |
| | `trend_50d` | Total return index / its mean over the last 50 days, less 1 | |
| | `rsi_14d` | 100 * sum of gains / sum of absolute returns, over 14 daily returns | Never: 50 if nothing moved |
| Valuation | `earnings_yield` | Year's net income / market value | The share count is not positive |
| | `sales_yield` | Year's revenue / market value | As above |
| | `cash_flow_yield` | Year's free cash flow / market value | As above |
| Risk | `low_volatility` | -(standard deviation of the 63 daily returns, dividing by 63) | |
| | `low_beta` | -(covariance with the market / variance of the market) | The market did not move |
| | `low_drawdown` | -(largest fall from a peak within the 64 days) | |
| | `liquidity` | Mean of close * volume over the last 63 bars | |

Notes:

- **Earnings growth** is divided by revenue, not by earnings, because a loss a year ago would turn the sign around.
- **Valuation** uses yields, not multiples such as price to earnings, because a multiple jumps from very high to negative when earnings cross zero.
- **Return relative to the market** is in the original specification but left out. Every stock's return would shift by the same amount, so its rank would not change.
- **Daily total return**: hold one share from the previous bar's close. Apply the splits and dividends that took effect after that bar and up to this one, in stored order. The return is (shares * close + cash) / previous close, less 1.
- **Market return** on a date: the mean daily return of the ranked stocks that have one for that date. A stock's covariance and the market's variance are both taken over the stock's own 63 dates.
- **Market value**: today's close * shares outstanding in the newest quarter's statement * the ratio of every split since. A split counts as since if the open of the day it took effect is after the statement became known.

## From factors to a score

1. **Percentile.** Each value becomes 100 * (number of lower values + half the number of other equal values) / (number of values - 1), so the best is 100 and the worst is 0. A single value gets 50.
2. **Comparison group.** Fundamentals and valuation are compared within the sector if it has at least 10 ranked stocks, and otherwise with all ranked stocks. Momentum and risk are always compared with all ranked stocks.
3. **Missing values** get 50, which neither helps nor hurts.
4. **Group score.** The mean of its factors' percentiles.
5. **Score.** The weighted mean of the group scores, rounded to 9 decimals so that ties don't depend on floating-point error. The default weights are fundamentals 35, momentum 29, valuation 24 and risk 12. These are the original specification's weights after removing its 15% for news, for which there is no data.
6. **Order.** Highest score first, then lowest security id.

## Walk-forward choice of weights

At each decision, this strategy picks one of six sets of weights using only periods that have already ended:

- the default weights,
- equal weights,
- 70 for one group and 10 for each other group, once for each group.

A period runs from one decision to the next. Its **rank correlation** is the correlation between the percentiles of the scores and the percentiles of the returns that followed, over the stocks ranked at its start. It is 0 if there are fewer than 3 stocks or either side is constant.

The strategy uses the set with the highest mean rank correlation over every ended period, rounded to 9 decimals. The first in the list wins a tie. Until 12 periods have ended, it uses the default weights.

The **return that followed** a decision starts at the stock's first open after it and ends at the latest close known at the next decision, including splits, dividends and merger payments. A bankruptcy counts as a total loss. If the stock never traded again, the return starts at its last close.

## Evaluation

`signalforge evaluate` runs three strategies over the same days, with the same costs:

- **Ranking**: the stocks with the highest scores, with the default weights.
- **Walk-forward**: the same with the weights chosen as above.
- **Benchmark**: equal holdings of every ranked stock. Beating it takes better choices, not merely owning stocks.

Decisions start after 315 trading days, because growth needs five quarters of statements. Nothing before that is measured.

| Figure | Definition |
| --- | --- |
| Annual return | Compounded, with 252 trading days a year |
| Turnover | Half the traded value / mean equity, per year |
| Excess return | Mean daily difference from the benchmark * 252 |
| Information ratio | Excess return / annualized standard deviation of the daily difference |
| t-statistic | Mean / standard error. Beyond about 2 is unlikely to be luck, if it was the only thing tried |
| Win rate | Share of periods in which the strategy beat the benchmark |
