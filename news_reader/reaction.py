"""Checks ratings against the market: did prices move the way the news was rated?

Usage: python3 -m news_reader.reaction

The rules were fixed before any price was downloaded:

- News counts for the first trading day whose close, 16:00 in New York, comes after it was known.
- A company's news of a day adds up: good is plus, bad is minus. For the model, times importance.
- A move is the stock's return minus the return of a fund that holds the whole market.
- The measure is the rank correlation between news and move, over all days on which a company had
  news. 0 means no relation. Intervals come from drawing the weeks again at random.

Main question: does the model fit the moves of the same day better than counting words does? That
measures reading, not usefulness, because news may also report a move that has happened already.
Only the last measure starts after the news was known, so only it could help to choose stocks.
"""

import argparse
import bisect
import collections
import datetime
import json
import random
from pathlib import Path
from zoneinfo import ZoneInfo

from news_reader import agree, alpaca, rating
from news_reader.prices import MARKET

NEW_YORK = ZoneInfo("America/New_York")
OPEN, CLOSE = datetime.time(9, 30), datetime.time(16, 0)
DAYS_AFTER = 5
DAYS_PER_BLOCK = 5
RESAMPLES = 4000
SIGN = {"good": 1, "bad": -1, "neutral": 0}
MEASURES = {
    "same": "Same day",
    "open": "Open to close, news before the open",
    "after": f"Next {DAYS_AFTER} days, from the next open",
}


def news_by_day(ratings, texts, days):
    """Adds up the news as {"all" or "early": {(day index, company): [model, words]}}.

    Early news was known before the market opened on its day.
    """
    closes = [datetime.datetime.combine(day, CLOSE, NEW_YORK) for day in days]
    sums = {part: collections.defaultdict(lambda: [0, 0]) for part in ("all", "early")}
    for row in ratings:
        known_at = alpaca.moment(row["known_at"])
        index = bisect.bisect_right(closes, known_at)
        if index == len(days):
            continue
        values = (
            SIGN[row["effect"]] * row["importance"],
            SIGN[agree.by_words(texts[row["id"]])],
        )
        early = known_at < datetime.datetime.combine(days[index], OPEN, NEW_YORK)
        for part in ("all", "early") if early else ("all",):
            total = sums[part][index, row["company"]]
            for reader, value in enumerate(values):
                total[reader] += value
    return sums


def moves(prices, days, measure):
    """Each company's return minus the market's, as {(day index, company): return}."""

    def change(symbol, index):
        first, last = index, index
        if measure == "same":
            first -= 1
        elif measure == "after":
            first, last = index + 1, index + DAYS_AFTER
        if first < 0 or last >= len(days):
            return None
        bars = prices.get(symbol, {})
        start, end = bars.get(days[first].isoformat()), bars.get(days[last].isoformat())
        if not start or not end:
            return None
        return end[1] / start[1 if measure == "same" else 0] - 1

    found = {}
    for index in range(len(days)):
        market = change(MARKET, index)
        for company in alpaca.COMPANIES:
            own = change(company, index)
            if own is not None and market is not None:
                found[index, company] = own - market
    return found


def ranks(values):
    """Ranks from 0, with the mean rank for equal values."""
    order = sorted(range(len(values)), key=values.__getitem__)
    result = [0.0] * len(values)
    start = 0
    while start < len(order):
        end = start
        while end + 1 < len(order) and values[order[end + 1]] == values[order[start]]:
            end += 1
        for place in range(start, end + 1):
            result[order[place]] = (start + end) / 2
        start = end + 1
    return result


def correlation(sums):
    count, x, y, xx, yy, xy = sums
    spread = (count * xx - x * x) * (count * yy - y * y)
    return (count * xy - x * y) / spread**0.5 if spread > 0 else 0.0


def compare(news, move):
    """Rank correlations of model and words with the moves, and their difference.

    Each comes with a 95% interval, from drawing blocks of days again.
    """
    keys = sorted(key for key in news if key in move)
    moved = ranks([move[key] for key in keys])
    readers = [ranks([news[key][reader] for key in keys]) for reader in (0, 1)]
    blocks = collections.defaultdict(lambda: [[0.0] * 6, [0.0] * 6])
    middle = (len(keys) - 1) / 2  # Keeps the sums small and exact.
    for place, (day, _) in enumerate(keys):
        y = moved[place] - middle
        for sums, ranked in zip(blocks[day // DAYS_PER_BLOCK], readers):
            x = ranked[place] - middle
            for part, value in enumerate((1, x, y, x * x, y * y, x * y)):
                sums[part] += value
    listed = [blocks[block] for block in sorted(blocks)]

    def results(chosen):
        model, words = (
            correlation([sum(block[reader][part] for block in chosen) for part in range(6)])
            for reader in (0, 1)
        )
        return model, words, model - words

    generator = random.Random(1)
    drawn = [results(generator.choices(listed, k=len(listed))) for _ in range(RESAMPLES)]
    intervals = []
    for values in zip(*drawn):
        ordered = sorted(values)
        intervals.append((ordered[RESAMPLES // 40], ordered[-RESAMPLES // 40 - 1]))
    return len(keys), list(zip(results(listed), intervals))


def main():
    parser = argparse.ArgumentParser(description="Compare ratings with market moves.")
    parser.add_argument("--data", type=Path, default=Path("data/news"))
    options = parser.parse_args()
    ratings = alpaca.load(options.data / "ratings.jsonl")
    path = options.data / "prices.json"
    if not ratings or not path.exists():
        raise SystemExit("Run news_reader.rate and news_reader.prices first.")
    prices = json.loads(path.read_text("utf-8"))
    texts = {a["id"]: rating.text(a) for a in alpaca.load(options.data / "articles.jsonl")}
    days = [datetime.date.fromisoformat(day) for day in sorted(prices[MARKET])]
    news = news_by_day(ratings, texts, days)
    print(f"{len(ratings):,} ratings, {len(days)} trading days, {days[0]} to {days[-1]}")
    for measure, title in MEASURES.items():
        part = news["early" if measure == "open" else "all"]
        count, found = compare(part, moves(prices, days, measure))
        print(f"\n{title} ({count:,} company days with news)")
        for name, (value, (low, high)) in zip(("Model", "Counting words", "Difference"), found):
            print(f"  {name:<16}{value:+.3f}   95% interval {low:+.3f} to {high:+.3f}")


if __name__ == "__main__":
    main()
