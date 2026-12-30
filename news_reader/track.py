"""Checks the saved rankings against what the stocks did afterwards.

Usage: python3 -m news_reader.track

It reads the records that news_reader.daily keeps in out/history, and the prices of its last run. It
downloads nothing, needs no key and prints no company or price.

The rules were fixed before any result was seen:

- A ranking counts from the first open in New York after it was saved, whatever day its prices are
  from. If several were saved before the same open, only the last one counts.
- The return that followed runs from that open to the close of the last day of the period, with
  splits, dividends and mergers. A bankruptcy loses everything. Costs are not included.
- The main measure is the rank correlation between score and return over 21 trading days, the
  interval at which `signalforge evaluate` trades. 0 means no relation. The 5 days are a side look.
- The second measure is the mean return of the 10 best scores less that of all ranked companies.
- Rankings of nearby days share most of their returns, so they are not separate evidence. The
  summary takes the first finished ranking, then the next one that starts after it ended, and so on.
- It gives no t-statistic for fewer than 12 such periods.
"""

import argparse
import bisect
import collections
import csv
import datetime
import json
import statistics
from pathlib import Path

from news_reader import alpaca, reaction

PERIODS = (21, 5)  # In trading days. The first is the main one.
TOP = 10
ENOUGH_PERIODS = 12
ROWS_SHOWN = 15

Market = collections.namedtuple("Market", "days bars actions")
Record = collections.namedtuple("Record", "prices_until recorded_at scores")
Result = collections.namedtuple("Result", "record start days correlation excess")


def read_market(directory):
    """Reads what the engine exported: prices as traded, and corporate actions, by security."""

    def rows(name):
        with (directory / name).open(encoding="utf-8") as file:
            yield from csv.DictReader(file)

    bars, actions = collections.defaultdict(dict), collections.defaultdict(list)
    for row in rows("bars.csv"):
        bars[row["security_id"]][row["date"]] = float(row["open"]), float(row["close"])
    for row in rows("actions.csv"):
        actions[row["security_id"]].append((row["effective"], row["type"], float(row["value"])))
    return Market([row["date"] for row in rows("calendar.csv")], dict(bars), dict(actions))


def read_records(history):
    """The saved rankings, oldest first. Folders without a finished record are left out."""
    records = []
    for path in sorted(history.glob("*/record.json")):
        times = json.loads(path.read_text("utf-8"))
        with (path.parent / "ranking.csv").open(encoding="utf-8") as file:
            scores = {row["security_id"]: float(row["score"]) for row in csv.DictReader(file)}
        recorded_at = alpaca.moment(times["recorded_at"])
        records.append(Record(times["prices_until"], recorded_at, scores))
    return sorted(records, key=lambda record: record.recorded_at)


def starts(records, days):
    """Pairs of a record and the index of the first day that opened after it was saved.

    The index is len(days) if no such day has prices yet. Raises ValueError if a record doesn't fit
    the calendar, because its period would then be the wrong one.
    """
    opens = [
        datetime.datetime.combine(
            datetime.date.fromisoformat(day), reaction.OPEN, reaction.NEW_YORK
        )
        for day in days
    ]
    by_start = {}
    for record in records:
        if record.prices_until not in days:
            raise ValueError(
                f"The prices don't cover {record.prices_until}. Run news_reader.daily."
            )
        start = bisect.bisect_right(opens, record.recorded_at)
        if days.index(record.prices_until) >= start:
            raise ValueError(f"The record of {record.prices_until} was saved before that day.")
        by_start[start] = record  # A later record for the same open replaces the earlier one.
    return [(record, start) for start, record in sorted(by_start.items())]


def return_after(market, security, first, last):
    """The return from the open of day `first` to the close of day `last`, both included.

    If the stock didn't trade on the first day, it starts at its next open. If it never traded
    again, it starts at its last close, so that a delisting still counts. Raises ValueError if the
    stock has no price at all, because leaving it out would flatter the ranking.
    """
    bars = market.bars.get(security, {})
    known = [day for day in sorted(bars) if day <= last]
    if not known:
        raise ValueError(f"Security {security} was ranked but has no prices.")
    later = [day for day in known if day >= first]
    if later:
        begin, paid = later[0], bars[later[0]][0]
    else:
        begin, paid = known[-1], bars[known[-1]][1]
    shares, cash = 1.0, 0.0
    for effective, kind, value in market.actions.get(security, []):
        if not begin < effective <= last:
            continue
        if kind == "split":
            shares *= value
        elif kind == "cash_dividend":
            cash += shares * value
        elif kind == "cash_merger":
            cash, shares = cash + shares * value, 0.0
        elif kind == "bankruptcy":
            shares = 0.0
        else:
            raise ValueError(f"Unknown corporate action: {kind}")
    return (shares * bars[known[-1]][1] + cash) / paid - 1


def rank_correlation(first, second):
    x, y = reaction.ranks(first), reaction.ranks(second)
    products = (sum(a * b for a, b in zip(*pair)) for pair in ((x, x), (y, y), (x, y)))
    return reaction.correlation((len(x), sum(x), sum(y), *products))


def judge(records, market, period):
    """One result for each record that has traded. `days` says how much of the period is over."""
    results = []
    for record, start in starts(records, market.days):
        days = min(period, len(market.days) - start)
        if days == 0:
            continue
        # The order of the engine: highest score first, then lowest security id.
        order = sorted(record.scores, key=lambda s: (-record.scores[s], int(s)))
        first, last = market.days[start], market.days[start + days - 1]
        returns = [return_after(market, security, first, last) for security in order]
        correlation = rank_correlation([record.scores[s] for s in order], returns)
        excess = statistics.fmean(returns[:TOP]) - statistics.fmean(returns)
        results.append(Result(record, start, days, correlation, excess))
    return results


def separate(results, period):
    """The finished results whose periods don't overlap, chosen from the oldest on."""
    chosen = []
    for result in results:
        if result.days == period and (not chosen or result.start >= chosen[-1].start + period):
            chosen.append(result)
    return chosen


def t_statistic(values):
    deviation = statistics.stdev(values)
    return statistics.fmean(values) / deviation * len(values) ** 0.5 if deviation > 0 else 0.0


def summary(results, period):
    """What the finished periods say, in lines of text."""
    finished = sum(result.days == period for result in results)
    chosen = separate(results, period)
    lines = [f"{period} days: {finished} finished, {len(chosen)} of them without overlap"]
    if not chosen:
        return lines
    for name, values, form in (
        ("Correlation", [result.correlation for result in chosen], "+.3f"),
        (f"Top {TOP} less all", [result.excess for result in chosen], "+.2%"),
    ):
        line = f"  {name:<20}{statistics.fmean(values):{form}} on average"
        if len(values) >= ENOUGH_PERIODS:
            line += f", t-statistic {t_statistic(values):+.1f}"
        lines.append(line)
    return lines


def describe(records, market):
    """The whole report as text."""
    main_period = PERIODS[0]
    found = {period: judge(records, market, period) for period in PERIODS}
    results = found[main_period]
    lines = [f"{len(records)} rankings saved, prices to {market.days[-1]}", ""]
    if results:
        lines.append(
            f"{'Prices to':<12}{'Counts from':<13}{'Days':<10}{'Correlation':<13}Top {TOP} less all"
        )
    for result in results[-ROWS_SHOWN:]:
        lines.append(
            f"{result.record.prices_until:<12}{market.days[result.start]:<13}"
            f"{f'{result.days} of {main_period}':<10}{result.correlation:<+13.3f}"
            f"{result.excess:+.2%}"
        )
    if len(results) > ROWS_SHOWN:
        lines.append(f"({len(results) - ROWS_SHOWN} older ones are not shown)")
    waiting = sum(start == len(market.days) for _, start in starts(records, market.days))
    if waiting:
        lines.append("The newest ranking counts from the next open.")
    lines.append("")
    for period in PERIODS:
        lines += summary(found[period], period)
    count = len(separate(results, main_period))
    if count < ENOUGH_PERIODS:
        lines += [
            "",
            f"Too early to say anything: {count} of at least {ENOUGH_PERIODS} separate periods of"
            f" {main_period} days have ended.",
        ]
    else:
        lines += [
            "",
            "Judge this once a year: a t-statistic beyond about 2 is unlikely to be luck, unless"
            " you look often. See docs/track-record.md.",
        ]
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description="Check saved rankings against later returns.")
    parser.add_argument("--history", type=Path, default=Path("out/history"))
    parser.add_argument("--market", type=Path, default=Path("out/rank/market"))
    options = parser.parse_args()
    records = read_records(options.history)
    if not records or not (options.market / "bars.csv").exists():
        raise SystemExit("There are no saved rankings or no prices. Run news_reader.daily first.")
    try:
        print(describe(records, read_market(options.market)))
    except ValueError as error:
        raise SystemExit(str(error)) from None


if __name__ == "__main__":
    main()
