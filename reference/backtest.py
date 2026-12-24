#!/usr/bin/env python3
"""Reference backtester: a slow, plain version of the C++ engine, used only to check it.

Usage: backtest.py DIR

DIR is the output of `signalforge backtest`. This reads the market and the config from it, repeats
the backtest without looking at the C++ results, then compares the two. Dates and share counts must
match exactly. Other numbers must agree to a relative tolerance of 1e-9, or to 1e-6 near zero. Exits
with 1 if anything differs.

It rescans the raw rows for every question instead of keeping indexes or running totals, so that a
bookkeeping mistake in the engine is unlikely to be repeated here.
"""

import csv
import json
import math
import sys
from pathlib import Path

DECISION_TIME = "T23:00:00Z"
TOLERANCE = 1e-9


def read_table(path):
    with open(path, newline="") as file:
        return list(csv.DictReader(file))


def group_by_security(rows):
    groups = {}
    for row in rows:
        groups.setdefault(int(row["security_id"]), []).append(row)
    return groups


def truncate(shares):
    """Drops the fraction of a share, forgiving floating-point error just below a whole number."""
    nearest = round(shares)
    return nearest if abs(shares - nearest) < 1e-9 else math.trunc(shares)


class Reference:
    def __init__(self, directory):
        market = directory / "market"
        self.config = json.loads((directory / "backtest.json").read_text())
        self.calendar = [row["date"] for row in read_table(market / "calendar.csv")]
        self.securities = [int(row["security_id"]) for row in read_table(market / "securities.csv")]
        self.bars = {
            security: {row["date"]: row for row in rows}
            for security, rows in group_by_security(read_table(market / "bars.csv")).items()
        }
        self.actions = group_by_security(read_table(market / "actions.csv"))
        self.statements = group_by_security(read_table(market / "statements.csv"))

        self.cash = self.config["initial_cash"]
        self.shares = {}  # Security to whole shares held.
        self.queue = []
        self.orders, self.fills, self.effects, self.equity = [], [], [], []

    def run(self):
        for number, today in enumerate(self.calendar):
            for security in self.securities:
                for action in self.actions.get(security, []):
                    if action["effective"] == today:
                        self.apply_action(security, action, today)
            for order in self.queue:
                self.fill(order, today)
            self.queue = []
            total = self.record_equity(today)
            if number % self.config["rebalance_days"] == 0:
                self.queue = self.decide(today, total)
                for order in self.queue:
                    self.orders.append(
                        (today, order["security"], order["shares"], order["daily_shares"])
                    )

    def last_close(self, security, before):
        """Most recent close before a date. Every listed day has a bar in the synthetic market."""
        earlier = [date for date in self.bars[security] if date < before]
        return float(self.bars[security][max(earlier)]["close"])

    def apply_action(self, security, action, today):
        kind, value = action["type"], float(action["value"])
        for order in self.queue:
            if order["security"] == security:
                if kind == "split":
                    order["shares"] = truncate(order["shares"] * value)
                    order["daily_shares"] *= value
                elif kind in ("cash_merger", "bankruptcy"):
                    order["shares"] = 0

        held = self.shares.get(security, 0)
        if held == 0:
            return
        after = held
        if kind == "split":
            after = truncate(held * value)
            left_over = max(held * value - after, 0)
            paid = left_over * self.last_close(security, today) / value
        elif kind == "cash_dividend":
            paid = held * value
        elif kind == "cash_merger":
            after, paid = 0, held * value
        elif kind == "bankruptcy":
            recovered = 1 - self.config["delisting_loss"]
            after, paid = 0, held * self.last_close(security, today) * recovered
        else:
            raise ValueError(f"unknown action {kind}")
        self.shares[security] = after
        self.cash += paid
        self.effects.append((today, security, kind, held, after, paid))

    def fill(self, order, today):
        security, wanted = order["security"], order["shares"]
        bar = self.bars[security].get(today)
        if bar is None or wanted == 0:
            return
        opening = float(bar["open"])

        def cost(count):
            share_of_volume = count / order["daily_shares"]
            return self.config["half_spread"] + self.config["impact"] * math.sqrt(share_of_volume)

        if wanted < 0:
            count = min(-wanted, self.shares.get(security, 0))
            if count == 0:
                return
            price = opening - opening * cost(count)
            self.cash += count * price
            self.shares[security] -= count
            self.fills.append((today, security, -count, opening, price))
            return

        price = opening + opening * cost(wanted)
        count = wanted if wanted * price <= self.cash else math.floor(self.cash / price)
        if count == 0:
            return
        price = opening + opening * cost(count)
        self.cash -= count * price
        self.shares[security] = self.shares.get(security, 0) + count
        self.fills.append((today, security, count, opening, price))

    def record_equity(self, today):
        holdings = sum(
            count * float(self.bars[security][today]["close"])
            for security, count in self.shares.items()
            if count
        )
        self.equity.append((today, self.cash, holdings, self.cash + holdings))
        return self.cash + holdings

    def decide(self, today, total):
        cutoff = today + DECISION_TIME
        ranked, daily_shares, closes = [], {}, {}
        for security in self.securities:
            known = [b for b in self.bars[security].values() if b["known_at"] <= cutoff]
            if not known or known[-1]["date"] != today:
                continue
            window = known[-self.config["volume_window"] :]
            dollars = sum(float(b["close"]) * int(b["volume"]) for b in window) / len(window)
            closes[security] = float(known[-1]["close"])
            daily_shares[security] = dollars / closes[security]

            announced = {
                a["type"] for a in self.actions.get(security, []) if a["known_at"] <= cutoff
            }
            score = self.net_margin(security, cutoff)
            if (
                len(window) == self.config["volume_window"]
                and closes[security] >= self.config["min_price"]
                and dollars >= self.config["min_dollar_volume"]
                and not announced & {"cash_merger", "bankruptcy"}
                and score is not None
            ):
                ranked.append((-score, security))
        ranked.sort()
        chosen = [security for _, security in ranked[: self.config["positions"]]]

        budget = total * (1 - self.config["cash_buffer"]) / self.config["positions"]
        sells, buys = [], []
        others = [s for s, count in self.shares.items() if count and s not in chosen]
        for security in chosen + sorted(others):
            if security not in closes:
                continue
            target = math.floor(budget / closes[security]) if security in chosen else 0
            change = target - self.shares.get(security, 0)
            limit = math.floor(self.config["max_participation"] * daily_shares[security])
            change = max(-limit, min(limit, change))
            if change:
                (buys if change > 0 else sells).append(
                    {
                        "security": security,
                        "shares": change,
                        "daily_shares": daily_shares[security],
                    }
                )
        return sorted(sells, key=lambda order: order["security"]) + buys

    def net_margin(self, security, cutoff):
        known = [s for s in self.statements.get(security, []) if s["known_at"] <= cutoff]
        if not known:
            return None
        newest = max(known, key=lambda s: (s["period_end"], int(s["revision"])))
        revenue = float(newest["revenue"])
        return float(newest["net_income"]) / revenue if revenue > 0 else None


def same(expected, actual):
    if isinstance(expected, float):
        # Cash can come close to zero, where a relative tolerance alone would be too strict.
        return math.isclose(expected, float(actual), rel_tol=TOLERANCE, abs_tol=1e-6)
    return str(expected) == actual


def compare(name, expected, path):
    with open(path, newline="") as file:
        actual = list(csv.reader(file))[1:]
    for number, (mine, theirs) in enumerate(zip(expected, actual), start=1):
        if len(mine) != len(theirs) or not all(map(same, mine, theirs)):
            print(f"{name}: row {number} differs\n  reference {mine}\n  engine    {theirs}")
            return False
    if len(expected) != len(actual):
        print(f"{name}: the reference has {len(expected)} rows and the engine {len(actual)}")
        return False
    print(f"{name}: {len(expected)} rows match")
    return True


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: backtest.py DIR")
    directory = Path(sys.argv[1])
    reference = Reference(directory)
    reference.run()
    if not reference.fills:
        sys.exit("no trades were made, so there is nothing to compare")
    results = [
        compare("orders", reference.orders, directory / "orders.csv"),
        compare("fills", reference.fills, directory / "fills.csv"),
        compare("action effects", reference.effects, directory / "action_effects.csv"),
        compare("equity", reference.equity, directory / "equity.csv"),
    ]
    sys.exit(0 if all(results) else 1)


if __name__ == "__main__":
    main()
