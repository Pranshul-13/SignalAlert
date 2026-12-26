#!/usr/bin/env python3
"""Checks `signalforge import` on a generated market.

Usage: sharadar_round_trip.py write MARKET_DIR TABLES_DIR
       sharadar_round_trip.py compare MARKET_DIR IMPORTED_DIR

`write` rewrites the output of `signalforge generate` the way Sharadar would publish it, with prices,
volumes, dividends and share counts restated for later splits. `compare` checks that importing those
tables gives the original market back. Some securities are first halted for a few days, twice each,
the second time just before their last day.
"""

import csv
import sys
from pathlib import Path


def read(path):
    with open(path, newline="") as file:
        return list(csv.DictReader(file))


def write(path, rows):
    with open(path, "w", newline="") as file:
        writer = csv.DictWriter(file, rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)


def halt(bars):
    """Removes some days of trading from every third security."""
    by_security = {}
    for bar in bars:
        by_security.setdefault(bar["security_id"], []).append(bar)
    kept = []
    for security, rows in by_security.items():
        if int(security) % 3 == 0 and len(rows) > 40:
            middle = len(rows) // 2
            rows = rows[:middle] + rows[middle + 8 : -4] + rows[-1:]
        kept += rows
    return kept


def endings(security, paid):
    """How Sharadar could describe a delisting: the action and value of each row."""
    if paid is None:
        reason = "bankruptcyliquidation" if int(security) % 2 else "regulatorydelisting"
        return [("delisted", 100), (reason, 100)]
    # The original pays exactly the last close, so any way of paying must give the same.
    terms = [("acquisitioncash", paid)] if int(security) % 2 else [("acquisitionstock", 0.5)]
    return [("delisted", 100), ("acquisitionby", 100), *terms]


class Market:
    def __init__(self, directory, halted=False):
        self.securities = read(directory / "securities.csv")
        self.tickers = read(directory / "tickers.csv")
        self.bars = read(directory / "bars.csv")
        if halted:
            self.bars = halt(self.bars)
        self.last_day = {b["security_id"]: b["date"] for b in self.bars}
        self.actions = read(directory / "actions.csv")
        self.statements = read(directory / "statements.csv")
        # Sharadar numbers the tickers of delisted companies, because they may be reused.
        self.current = {
            t["security_id"]: t["ticker"] + (t["security_id"] if s["delisted"] else "")
            for s in self.securities
            for t in self.tickers
            if t["security_id"] == s["security_id"] and t["to"] == s["delisted"]
        }

    def later_splits(self, security, date):
        ratio = 1.0
        for a in self.actions:
            if a["security_id"] == security and a["type"] == "split" and a["effective"] > date:
                ratio *= float(a["value"])
        return ratio


def write_tables(market, directory):
    directory.mkdir(parents=True, exist_ok=True)
    write(
        directory / "tickers.csv",
        [
            {
                "table": "stocks",
                "permaticker": s["security_id"],
                "ticker": market.current[s["security_id"]],
                "name": 'A "Made-up" Company, Inc.',
                "isdelisted": "Y" if s["delisted"] else "N",
                "sector": s["sector"],
                "firstpricedate": s["listed"],
            }
            for s in market.securities
        ],
    )
    stocks = []
    for b in market.bars:
        ratio = market.later_splits(b["security_id"], b["date"])
        prices = {k: f"{float(b[k]) / ratio:.2f}" for k in ("open", "high", "low", "close")}
        stocks.append(
            {
                "ticker": market.current[b["security_id"]],
                "date": b["date"],
                **prices,
                "volume": int(b["volume"]) * ratio,
                "closeunadj": b["close"],
            }
        )
    write(directory / "stocks.csv", stocks)

    actions = []
    for a in market.actions:
        security, date = a["security_id"], a["effective"]
        if a["type"] in ("cash_merger", "bankruptcy"):
            paid = float(a["value"]) if a["type"] == "cash_merger" else None
            for kind, value in endings(security, paid):
                actions.append((market.last_day[security], kind, security, value, ""))
            continue
        split = a["type"] == "split"
        value = float(a["value"]) / (1 if split else market.later_splits(security, date))
        actions.append((date, "split" if split else "dividend", security, value, ""))
    delisted = {s["security_id"]: s["delisted"] for s in market.securities}
    for old in market.tickers:
        if old["to"] and old["to"] != delisted[old["security_id"]]:
            actions.append(
                (old["to"], "tickerchangefrom", old["security_id"], "", old["ticker"])
            )
    write(
        directory / "actions.csv",
        [
            dict(
                zip(
                    ("date", "action", "ticker", "value", "contraticker"),
                    (date, kind, market.current[security], value, other),
                )
            )
            for date, kind, security, value, other in actions
        ],
    )
    fundamentals = []
    for f in market.statements:
        filed = f["known_at"][:10]
        ratio = market.later_splits(f["security_id"], filed)
        fundamentals.append(
            {
                "ticker": market.current[f["security_id"]],
                "dimension": "ARQ",
                "date": filed,
                "reportperiod": f["period_end"],
                "revenueusd": f["revenue"],
                "netinc": f["net_income"],
                "fcf": f["free_cash_flow"],
                "debtusd": f["total_debt"],
                "equityusd": f["shareholders_equity"],
                "sharesbas": int(f["shares_outstanding"]) * ratio,
            }
        )
    write(directory / "fundamentals.csv", fundamentals)


def compare(original, imported):
    def check(name, rows, others, exact, near=(), tolerance=lambda row: 1e-9):
        if not rows or len(rows) != len(others):
            sys.exit(f"{name}: {len(rows)} rows became {len(others)}")
        for a, b in zip(rows, others):
            if any(a[k] != b[k] for k in exact) or any(
                abs(float(a[k]) - float(b[k])) > tolerance(a) for k in near
            ):
                sys.exit(f"{name} differ:\n  original {a}\n  imported {b}")
        print(f"{name}: {len(rows)} rows match")

    check("securities", original.securities, imported.securities, ("security_id", "listed", "delisted"))
    last = {t["security_id"]: t for t in original.tickers}
    for security, name in original.current.items():
        last[security]["ticker"] = name
    check("tickers", original.tickers, imported.tickers, ("security_id", "ticker", "from", "to"))
    check(
        "bars",
        original.bars,
        imported.bars,
        ("security_id", "date", "close", "volume", "known_at"),
        ("open", "high", "low"),
        # Adjusted prices are rounded to a cent.
        lambda b: 0.0051 * original.later_splits(b["security_id"], b["date"]) + 0.0051,
    )
    check(
        "actions",
        original.actions,
        imported.actions,
        ("security_id", "type", "effective"),
        ("value",),
    )
    if {a["type"] for a in original.actions} != {
        "split",
        "cash_dividend",
        "cash_merger",
        "bankruptcy",
    }:
        sys.exit("the market lacks some kind of action, so this shows little")
    figures = [k for k in original.statements[0] if k != "known_at"]
    check("statements", original.statements, imported.statements, figures)
    for a, b in zip(original.statements, imported.statements):
        if not a["known_at"] < b["known_at"]:
            sys.exit(f"a statement is known too early: {b}")


def main():
    if len(sys.argv) != 4 or sys.argv[1] not in ("write", "compare"):
        sys.exit(__doc__)
    market, other = Market(Path(sys.argv[2]), halted=True), Path(sys.argv[3])
    if sys.argv[1] == "write":
        write_tables(market, other)
    else:
        compare(market, Market(other))


if __name__ == "__main__":
    main()
