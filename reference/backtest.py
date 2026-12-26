#!/usr/bin/env python3
"""Reference backtester: a slow, plain version of the C++ engine, used only to check it.

Usage: backtest.py DIR [MARKET_DIR]

DIR is the output of `signalforge backtest`, or one strategy's directory from `signalforge
evaluate`. This reads the config from it and the market from MARKET_DIR, which is DIR/market unless
given. It repeats the backtest without looking at the C++ results, then compares the two. Dates and share counts must
match exactly. Other numbers must agree to a relative tolerance of 1e-9, or to 1e-6 near zero. Exits
with 1 if anything differs.

The ranking follows docs/ranking.md. It rescans the raw rows for every question instead of keeping indexes or running totals, so that a
bookkeeping mistake in the engine is unlikely to be repeated here.
"""

import csv
import datetime
import json
import math
import statistics
import sys
from pathlib import Path

DECISION_TIME = "T23:00:00Z"
OPEN_TIME = "T14:30:00Z"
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


def percentiles(values):
    """0 for the lowest and 100 for the highest. Missing values get 50."""
    present = [v for v in values if v is not None]
    if len(present) < 2:
        return [50.0] * len(values)
    result = []
    for v in values:
        if v is None:
            result.append(50.0)
            continue
        lower = sum(1 for other in present if other < v)
        ties = sum(1 for other in present if other == v) - 1
        result.append(100 * (lower + ties / 2) / (len(present) - 1))
    return result


def rank_correlation(first, second):
    if len(first) < 3 or len(set(first)) == 1 or len(set(second)) == 1:
        return 0.0
    return statistics.correlation(percentiles(first), percentiles(second))


def days_between(earlier, later):
    parse = datetime.date.fromisoformat
    return (parse(later) - parse(earlier)).days


def round_score(value):
    return math.floor(value * 1e9 + 0.5) / 1e9


FACTORS = {
    "fundamentals": (
        "net_margin", "revenue_growth", "earnings_growth",
        "return_on_equity", "cash_flow_margin", "low_debt",
    ),
    "momentum": ("return_5d", "return_21d", "return_63d", "trend_50d", "rsi_14d"),
    "valuation": ("earnings_yield", "sales_yield", "cash_flow_yield"),
    "risk": ("low_volatility", "low_beta", "low_drawdown", "liquidity"),
}  # fmt: skip


class Ranking:
    """Scores stocks by docs/ranking.md, from rows that were known at a cutoff."""

    def __init__(self, reference):
        self.bars = reference.bars
        self.actions = reference.actions
        self.statements = reference.statements
        self.sectors = reference.sectors
        default = reference.config["weights"]
        self.choices = {"default": default, "equal": [25, 25, 25, 25]}
        for position, group in enumerate(FACTORS):
            self.choices[group] = [70 if i == position else 10 for i in range(4)]
        self.periods = []

    @staticmethod
    def score(groups, choice):
        return round_score(sum(w * g for w, g in zip(choice, groups)) / sum(choice))

    def known_actions(self, security, cutoff):
        return [a for a in self.actions.get(security, []) if a["known_at"] <= cutoff]

    @staticmethod
    def grow(actions, after, until):
        """Shares and cash that one share turns into through actions in (after, until]."""
        shares, cash = 1.0, 0.0
        for a in actions:
            if not after < a["effective"] <= until:
                continue
            value = float(a["value"])
            if a["type"] == "split":
                shares *= value
            elif a["type"] == "cash_dividend":
                cash += shares * value
            elif a["type"] == "cash_merger":
                cash, shares = cash + shares * value, 0.0
            else:
                shares = 0.0
        return shares, cash

    def quarters(self, security, today, cutoff):
        """Four or five consecutive quarters, newest first, or None."""
        latest = {}
        for row in self.statements.get(security, []):
            if row["known_at"] <= cutoff:
                period = row["period_end"]
                if period not in latest or int(row["revision"]) > int(latest[period]["revision"]):
                    latest[period] = row
        ends = sorted(latest, reverse=True)[:5]
        count = 1
        while count < len(ends) and 75 <= days_between(ends[count], ends[count - 1]) <= 105:
            count += 1
        if count < 4 or len(ends) < 4 or days_between(ends[0], today) > 200:
            return None
        return [latest[end] for end in ends[:count]]

    def factors(self, security, today, cutoff):
        """All factors but beta, and the daily returns by date. None if it can't be ranked."""
        known = [b for b in self.bars[security].values() if b["known_at"] <= cutoff][-64:]
        quarters = self.quarters(security, today, cutoff)
        if len(known) < 64 or quarters is None:
            return None
        actions = self.known_actions(security, cutoff)

        returns = {}
        for before, now in zip(known, known[1:]):
            shares, cash = self.grow(actions, before["date"], now["date"])
            returns[now["date"]] = (shares * float(now["close"]) + cash) / float(
                before["close"]
            ) - 1
        daily = list(returns.values())
        # Value after each day of 1 invested at the first close.
        worth = [math.prod(1 + r for r in daily[:n]) for n in range(64)]
        gains = sum(r for r in daily[-14:] if r > 0)
        moves = sum(abs(r) for r in daily[-14:])
        values = {
            "return_5d": math.prod(1 + r for r in daily[-5:]) - 1,
            "return_21d": math.prod(1 + r for r in daily[-21:]) - 1,
            "return_63d": math.prod(1 + r for r in daily) - 1,
            "trend_50d": worth[-1] / statistics.fmean(worth[-50:]) - 1,
            "rsi_14d": 100 * gains / moves if moves else 50.0,
            "low_volatility": -statistics.pstdev(daily),
            "low_drawdown": min(worth[n] / max(worth[: n + 1]) - 1 for n in range(64)),
            "liquidity": statistics.fmean(
                float(b["close"]) * int(b["volume"]) for b in known[-63:]
            ),
        }

        def year(name):
            return sum(float(q[name]) for q in quarters[:4])

        newest = quarters[0]
        income, revenue, cash_flow = year("net_income"), year("revenue"), year("free_cash_flow")
        if revenue > 0:
            values["net_margin"] = income / revenue
            values["cash_flow_margin"] = cash_flow / revenue
        if len(quarters) == 5 and float(quarters[4]["revenue"]) > 0:
            base = float(quarters[4]["revenue"])
            values["revenue_growth"] = float(newest["revenue"]) / base - 1
            values["earnings_growth"] = (
                float(newest["net_income"]) - float(quarters[4]["net_income"])
            ) / base
        equity = float(newest["shareholders_equity"])
        if equity > 0:
            values["return_on_equity"] = income / equity
            values["low_debt"] = -float(newest["total_debt"]) / equity
        shares = int(newest["shares_outstanding"])
        for a in actions:
            if (
                a["type"] == "split"
                and a["effective"] + OPEN_TIME > newest["known_at"]
                and a["effective"] <= today
            ):
                shares *= float(a["value"])
        if shares > 0:
            market_value = shares * float(known[-1]["close"])
            values["earnings_yield"] = income / market_value
            values["sales_yield"] = revenue / market_value
            values["cash_flow_yield"] = cash_flow / market_value
        return values, returns

    def group_scores(self, securities, today, cutoff):
        """Security to its four group scores, for each that can be ranked."""
        found = {s: self.factors(s, today, cutoff) for s in securities}
        ranked = [s for s in securities if found[s] is not None]
        returns = {s: found[s][1] for s in ranked}
        by_date = {}
        for s in ranked:
            for date, r in returns[s].items():
                by_date.setdefault(date, []).append(r)
        market = {date: statistics.fmean(rs) for date, rs in by_date.items()}
        for s in ranked:
            own = list(returns[s].values())
            whole = [market[date] for date in returns[s]]
            if len(set(whole)) > 1:
                slope = statistics.linear_regression(whole, own).slope
                found[s][0]["low_beta"] = -slope

        scores = {s: [] for s in ranked}
        for group, names in FACTORS.items():
            totals = dict.fromkeys(ranked, 0.0)
            for name in names:
                for s in ranked:
                    peers = [p for p in ranked if self.sectors[p] == self.sectors[s]]
                    if group in ("momentum", "risk") or len(peers) < 10:
                        peers = ranked
                    values = [found[p][0].get(name) for p in peers]
                    totals[s] += percentiles(values)[peers.index(s)]
            for s in ranked:
                scores[s].append(totals[s] / len(names))
        return scores

    def return_since(self, security, decided, today, cutoff):
        known = [b for b in self.bars[security].values() if b["known_at"] <= cutoff]
        later = [b for b in known if b["date"] > decided]
        start, paid = (
            (later[0]["date"], float(later[0]["open"]))
            if later
            else (decided, float(known[-1]["close"]))
        )
        shares, cash = self.grow(self.known_actions(security, cutoff), start, today)
        return (shares * float(known[-1]["close"]) + cash) / paid - 1

    def end_period(self, today, cutoff):
        """Fills in the correlations of the last period: groups, then choices of weights."""
        period = self.periods[-1]
        followed = [self.return_since(s, period["decided"], today, cutoff) for s in period["groups"]]
        groups = list(period["groups"].values())
        period["correlations"] = [
            rank_correlation([g[i] for g in groups], followed) for i in range(4)
        ] + [
            rank_correlation([self.score(g, choice) for g in groups], followed)
            for choice in self.choices.values()
        ]

    def walk_forward(self, groups, today, cutoff, wait):
        """Returns the weights to use today."""
        if self.periods:
            self.end_period(today, cutoff)
        chosen = "default"
        if len(self.periods) >= wait:
            means = {
                name: round_score(statistics.fmean(p["correlations"][4 + i] for p in self.periods))
                for i, name in enumerate(self.choices)
            }
            chosen = max(means, key=means.get)  # The first of equals.
        self.periods.append({"decided": today, "groups": groups, "choice": chosen})
        return self.choices[chosen]

    def period_rows(self):
        return [
            (p["decided"], len(p["groups"]), p["choice"], *p.get("correlations", [""] * 10))
            for p in self.periods
        ]


class Reference:
    def __init__(self, directory, market):
        self.config = json.loads((directory / "backtest.json").read_text())
        self.calendar = [row["date"] for row in read_table(market / "calendar.csv")]
        self.sectors = {
            int(row["security_id"]): row["sector"] for row in read_table(market / "securities.csv")
        }
        self.securities = list(self.sectors)
        self.bars = {
            security: {row["date"]: row for row in rows}
            for security, rows in group_by_security(read_table(market / "bars.csv")).items()
        }
        self.actions = group_by_security(read_table(market / "actions.csv"))
        self.statements = group_by_security(read_table(market / "statements.csv"))

        self.ranking = Ranking(self)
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
            waited = number - self.config["warmup_days"]
            if waited >= 0 and waited % self.config["rebalance_days"] == 0:
                self.queue = self.decide(today, total)
                for order in self.queue:
                    self.orders.append(
                        (today, order["security"], order["shares"], order["daily_shares"])
                    )

    def value_per_share(self, security, today, before=None):
        """The latest close up to today, less any split or dividend since.

        With `before`, the value just before that action, which takes effect in the morning.
        """
        traded = [d for d in self.bars[security] if d < today or (d == today and before is None)]
        value = float(self.bars[security][max(traded)]["close"])
        for action in self.actions.get(security, []):
            if action is before:
                break
            if max(traded) < action["effective"] <= today:
                if action["type"] == "split":
                    value /= float(action["value"])
                elif action["type"] == "cash_dividend":
                    value = max(value - float(action["value"]), 0)
        return value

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
            paid = left_over * self.value_per_share(security, today, action) / value
        elif kind == "cash_dividend":
            paid = held * value
        elif kind == "cash_merger":
            after, paid = 0, held * value
        elif kind == "bankruptcy":
            recovered = 1 - self.config["delisting_loss"]
            after, paid = 0, held * self.value_per_share(security, today, action) * recovered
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
            count * self.value_per_share(security, today)
            for security, count in self.shares.items()
            if count
        )
        self.equity.append((today, self.cash, holdings, self.cash + holdings))
        return self.cash + holdings

    def decide(self, today, total):
        cutoff = today + DECISION_TIME
        eligible, daily_shares, closes = [], {}, {}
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
            if (
                len(window) == self.config["volume_window"]
                and closes[security] >= self.config["min_price"]
                and dollars >= self.config["min_dollar_volume"]
                and not announced & {"cash_merger", "bankruptcy"}
            ):
                eligible.append(security)
        scores = self.scores(eligible, today, cutoff)
        best = sorted(scores, key=lambda security: (-scores[security], security))
        places = len(best) if self.config["hold_all"] else self.config["positions"]
        chosen = best[:places]

        budget = total * (1 - self.config["cash_buffer"]) / max(places, 1)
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

    def scores(self, eligible, today, cutoff):
        """Security to score, for those that have one."""
        strategy = self.config["strategy"]
        if strategy == "net_margin":
            margins = {s: self.net_margin(s, cutoff) for s in eligible}
            return {s: margin for s, margin in margins.items() if margin is not None}
        groups = self.ranking.group_scores(eligible, today, cutoff)
        if strategy == "equal":
            return dict.fromkeys(groups, 0.0)
        weights = self.config["weights"]
        if strategy == "walk_forward":
            wait = self.config["min_training_periods"]
            weights = self.ranking.walk_forward(groups, today, cutoff, wait)
        return {s: self.ranking.score(g, weights) for s, g in groups.items()}

    def net_margin(self, security, cutoff):
        known = [s for s in self.statements.get(security, []) if s["known_at"] <= cutoff]
        if not known:
            return None
        newest = max(known, key=lambda s: (s["period_end"], int(s["revision"])))
        revenue = float(newest["revenue"])
        return float(newest["net_income"]) / revenue if revenue > 0 else None


def same(expected, actual):
    if isinstance(expected, float):
        if not actual:
            return False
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
    if len(sys.argv) not in (2, 3):
        sys.exit("usage: backtest.py DIR [MARKET_DIR]")
    directory = Path(sys.argv[1])
    market = Path(sys.argv[2]) if len(sys.argv) == 3 else directory / "market"
    reference = Reference(directory, market)
    reference.run()
    if not reference.fills:
        sys.exit("no trades were made, so there is nothing to compare")
    results = [
        compare("orders", reference.orders, directory / "orders.csv"),
        compare("fills", reference.fills, directory / "fills.csv"),
        compare("action effects", reference.effects, directory / "action_effects.csv"),
        compare("equity", reference.equity, directory / "equity.csv"),
    ]
    if reference.ranking.periods:
        rows = reference.ranking.period_rows()
        results.append(compare("periods", rows, directory / "periods.csv"))
    sys.exit(0 if all(results) else 1)


if __name__ == "__main__":
    main()
