# News reader

A language model rates news about 30 large companies: good, bad or neutral for the company, with an importance from 1 to 3. This page says how well that works. Short answer: the model reads clear news like a person does, but its ratings don't predict returns. So they don't change the ranking.

## Data

- **News:** 10,899 articles from Alpaca, April 29 to December 26, 2026. Alpaca had no older ones on the account used. Each names one company, and an article counts as known from its last change.
- **Model:** Amazon Nova 2 Lite. AWS gives October 2025 as the end of its knowledge, so it can't know what happened after an article. It gave a usable rating for 10,839 articles, for about $2.32 by the prices given to the program.
- **Prices:** daily, from Alpaca, adjusted for splits and dividends. The backtester doesn't use them.

Articles and prices are licensed. They stay in `data/news`, which git ignores, and the programs print only counts and results.

## Agreement with a person

One person rated 120 articles, chosen by a hash of their IDs, with the same definitions as the model and without seeing its ratings. 119 of them have a rating by the model.

| Method | Agrees | 95% interval | Kappa |
|---|---:|---:|---:|
| Amazon Nova 2 Lite | 70.6% | 62% to 78% | 0.50 |
| Counting good and bad words | 68.1% | 59% to 76% | 0.46 |
| Always "good" | 59.7% | 51% to 68% | 0.00 |

The model is not measurably better than counting words here. When the person and the model both take a side, they agree 54 of 56 times. Most disagreements are small items that the person calls good and the model neutral. The prompt was written before these ratings and has not been changed because of them.

## Agreement with the market

The rules are in `news_reader/reaction.py` and were committed before any price was downloaded. The measure is the rank correlation between a company's news of a day and its return minus the market's. 0 means no relation.

| Return measured over | Model | Counting words | Difference |
|---|---:|---:|---:|
| Same day | +0.045 (+0.013 to +0.078) | +0.010 (-0.019 to +0.039) | +0.035 (+0.001 to +0.068) |
| Open to close, news before the open | +0.024 (-0.002 to +0.050) | -0.007 (-0.042 to +0.028) | +0.031 (-0.006 to +0.064) |
| Next 5 days, from the next open | -0.026 (-0.069 to +0.015) | -0.017 (-0.060 to +0.026) | -0.009 (-0.048 to +0.030) |

- The model's ratings fit the moves of the same day a little, and better than counting words, but only just. On made-up data without any difference, this interval missed 0 in 7.5% of 200 trials instead of 5%.
- News may report a move that has already happened, so the first row measures reading, not prediction.
- The last row is the one that could help to choose stocks, and it shows nothing. The period is 8 months and the 30 companies are large and still listed, so a small effect could be missed.

## Running it

The keys stay in the environment of the terminal. See `docs/filing-reader.md` for the AWS part.

```bash
python3 -m news_reader.alpaca      # Download the news. Needs APCA_API_KEY_ID and APCA_API_SECRET_KEY.
python3 -m news_reader.rate --model ID --input-price X --output-price Y --dry-run
python3 -m news_reader.label       # Rate a sample yourself, in the browser.
python3 -m news_reader.agree       # Compare the model with yourself.
python3 -m news_reader.prices      # Download prices.
python3 -m news_reader.reaction    # Compare the ratings with the market.

./build/release/signalforge rank --from data/sharadar --out out/rank
python3 -m news_reader.report --rank out/rank   # Write out/report.html: the ranking with its news.
```

## The daily report

One command does the steps above that the report needs: it downloads the Sharadar tables and the
recent news, rates what has no rating yet, ranks, and writes `out/report.html`.

```bash
python3 -m news_reader.daily              # Needs the Alpaca and Bedrock keys in the environment.
python3 -m news_reader.daily --no-rating  # Needs only the Alpaca keys, and costs nothing.
```

- It needs the `signalforge` program in `engine/` or `build/release/`, or `--engine PATH`. On
  Windows that is `signalforge.exe`, which the CI job `windows program` builds.
- A story counts once on the page: ratings of a company that agree, came within 3 days and share
  60% of the words of their headlines, or have the same headline. Different figures keep them
  apart. This catches near repeats, not a story told in other words. It changes the News number,
  never the ranking.
- Only articles from the 14 days on the page are rated, and `--max-cost` (1 dollar) limits a run.
- News and ratings go to `data/daily`, so `data/news` and the results above stay as they are.
- The first ranking of each day of prices is kept in `out/history` and not overwritten. It is a
  record to compare with what happened later. It is a file on your computer, so it proves nothing
  to anyone else. [track-record.md](track-record.md) explains the command that compares it.

New AWS accounts may send 20 requests a minute, so 20 articles share a request. The whole run took about half an hour.
