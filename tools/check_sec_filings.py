#!/usr/bin/env python3
"""Compares imported financial statements with the figures companies filed with the SEC.

Usage: check_sec_filings.py MARKET_DIR CACHE_DIR

MARKET_DIR is the output of `signalforge import`. The SEC's figures come from the machine-readable
part of each filing, through https://data.sec.gov, and are kept in CACHE_DIR.

A value is only compared with the filing published on the same day, for the same period. Companies
don't report a fourth quarter on its own, so that one is the annual figure less the nine months
filed before it. The same goes for cash flows, which are reported for the year to date.

Sharadar doesn't define two figures the same way for every company, so either definition counts:
  - Free cash flow is operating cash flow less purchases of property and equipment. For some
    companies, sales of such assets are added back, and equipment bought to lease out is deducted.
  - Revenue of a lender is net of interest expense, and for some also of credit losses.
A value must still match one of them exactly, and the last table shows how many needed the second.

Total debt is not compared, because companies split it over many differently named items. Neither
are figures for which a filing has no standard item.

It prints differences in percent and never the imported values, which are licensed.
"""

import argparse
import collections
import concurrent.futures
import csv
import datetime
import json
import time
import urllib.request
from pathlib import Path

# The SEC's company numbers for the free sample.
COMPANIES = {
    "AAPL": 320193, "AMGN": 318154, "AMZN": 1018724, "AXP": 4962, "BA": 12927, "CAT": 18230,
    "CRM": 1108524, "CSCO": 858877, "CVX": 93410, "DIS": 1744489, "GOOGL": 1652044, "GS": 886982,
    "HD": 354950, "HON": 773840, "IBM": 51143, "JNJ": 200406, "JPM": 19617, "KO": 21344,
    "MCD": 63908, "MMM": 66740, "MRK": 310158, "MSFT": 789019, "NKE": 320187, "NVDA": 1045810,
    "PG": 80424, "SHW": 89800, "TRV": 86312, "UNH": 731766, "V": 1403161, "WMT": 104169,
}  # fmt: skip

# The first item a filing contains is used.
REVENUE = [
    "Revenues",
    "RevenueFromContractWithCustomerExcludingAssessedTax",
    "RevenueFromContractWithCustomerIncludingAssessedTax",
]
LENDER_REVENUE = ["RevenuesNetOfInterestExpense"]
CREDIT_LOSSES = ["ProvisionForLoanLossesExpensed"]
NET_INCOME = ["NetIncomeLoss", "ProfitLoss"]
OPERATING_CASH = ["NetCashProvidedByUsedInOperatingActivities"]
INVESTMENT = [
    "PaymentsToAcquirePropertyPlantAndEquipment",
    "PaymentsToAcquireProductiveAssets",
]
ASSET_SALES = [
    "ProceedsFromSaleOfPropertyPlantAndEquipment",
    "ProceedsFromSaleOfProductiveAssets",
]
LEASED_EQUIPMENT = ["PaymentsToAcquireEquipmentOnLease"]
EQUITY = ["StockholdersEquity"]
SHARES = ["EntityCommonStockSharesOutstanding"]
FIELDS = ["revenue", "net_income", "free_cash_flow", "shareholders_equity", "shares_outstanding"]
EXACT = 1e-6  # Relative difference.
CLOSE = 0.005


def download(url, path):
    if not path.exists():
        request = urllib.request.Request(url, headers={"User-Agent": "SignalForge filing check"})
        with urllib.request.urlopen(request, timeout=120) as response:
            data = response.read()
        path.write_bytes(data)
        time.sleep(0.5)  # Four at once stay below the SEC's limit of ten requests a second.
    return json.loads(path.read_text(encoding="utf-8"))


def day(text):
    return datetime.date.fromisoformat(text)


class Filings:
    """What one company filed."""

    def __init__(self, facts):
        self.name = facts["entityName"]
        self.items = {}
        for group in ("us-gaap", "dei"):
            for name, item in facts["facts"].get(group, {}).items():
                self.items[name] = [f for unit in item["units"].values() for f in unit]

    def at_date(self, names, filed, end):
        """A balance at the end of the period."""
        for name in names:
            for fact in self.items.get(name, []):
                if fact["filed"] == filed and fact["end"] == end:
                    return fact["val"]
        return None

    def on_cover(self, names, filed):
        """The share count, which has its own date shortly before the filing."""
        values = [f for name in names for f in self.items.get(name, []) if f["filed"] == filed]
        return max(values, key=lambda f: f["end"])["val"] if values else None

    def over(self, name, filed, end, days):
        for fact in self.items.get(name, []):
            if fact["filed"] == filed and fact["end"] == end and "start" in fact:
                length = (day(end) - day(fact["start"])).days
                if days[0] <= length <= days[1]:
                    return fact
        return None

    def quarter(self, names, filed, end):
        for name in names:
            if fact := self.over(name, filed, end, (75, 105)):
                return fact["val"]
            total = self.over(name, filed, end, (165, 380))
            if not total:
                continue
            # The same fiscal year up to the quarter before, as last filed before this.
            earlier = [
                f
                for f in self.items[name]
                if f.get("start") == total["start"]
                and f["filed"] < filed
                and 75 <= (day(end) - day(f["end"])).days <= 105
            ]
            if earlier:
                return total["val"] - max(earlier, key=lambda f: f["filed"])["val"]
        return None

    def values(self, field, filed, end):
        """The figure under each definition, the usual one first."""
        if field == "revenue":
            total = self.quarter(REVENUE, filed, end)
            lent = self.quarter(LENDER_REVENUE, filed, end)
            losses = self.quarter(CREDIT_LOSSES, filed, end)
            return known(total, lent, None if None in (lent, losses) else lent - losses)
        if field == "net_income":
            return known(self.quarter(NET_INCOME, filed, end))
        if field == "shareholders_equity":
            return known(self.at_date(EQUITY, filed, end))
        if field == "shares_outstanding":
            return known(self.on_cover(SHARES, filed))
        cash = self.quarter(OPERATING_CASH, filed, end)
        spent = self.quarter(INVESTMENT, filed, end)
        if cash is None or spent is None:
            return []
        sold = self.quarter(ASSET_SALES, filed, end) or 0
        leased = self.quarter(LEASED_EQUIPMENT, filed, end) or 0
        return [cash - spent, cash - spent + sold - leased]


def known(*values):
    return [v for v in values if v is not None]


def read_table(path):
    with open(path, newline="", encoding="utf-8") as file:
        return list(csv.DictReader(file))


def main():
    parser = argparse.ArgumentParser(description="Compare statements with SEC filings.")
    parser.add_argument("market", type=Path)
    parser.add_argument("cache", type=Path)
    options = parser.parse_args()
    options.cache.mkdir(parents=True, exist_ok=True)

    names = {
        row["security_id"]: row["ticker"]
        for row in read_table(options.market / "tickers.csv")
        if not row["to"]
    }

    def filings_of(ticker):
        file = f"CIK{COMPANIES[ticker]:010d}.json"
        url = f"https://data.sec.gov/api/xbrl/companyfacts/{file}"
        return Filings(download(url, options.cache / file))

    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        filings = dict(zip(names, pool.map(filings_of, names.values())))

    counts = {field: collections.Counter() for field in FIELDS}
    alternatives = collections.Counter()
    differences = collections.defaultdict(list)
    for row in read_table(options.market / "statements.csv"):
        # Imported statements count as known from the day after they were filed.
        filed = str(day(row["known_at"][:10]) - datetime.timedelta(days=1))
        for field in FIELDS:
            candidates = filings[row["security_id"]].values(field, filed, row["period_end"])
            if not candidates:
                counts[field]["no item"] += 1
                continue
            gaps = [abs(float(row[field]) - v) / max(abs(v), 1) for v in candidates]
            gap = min(gaps)
            if gaps[0] > EXACT >= gap:
                alternatives[names[row["security_id"]], field] += 1
            result = "exact" if gap <= EXACT else "close" if gap <= CLOSE else "different"
            counts[field][result] += 1
            if result == "different":
                differences[names[row["security_id"]], field].append((row["period_end"], gap))

    print(f"{'':22}{'exact':>8}{'<=0.5%':>8}{'other':>8}{'no item':>9}")
    for field in FIELDS:
        c = counts[field]
        print(f"{field:22}{c['exact']:8}{c['close']:8}{c['different']:8}{c['no item']:9}")
    for (ticker, field), gaps in sorted(differences.items()):
        period, largest = max(gaps, key=lambda g: g[1])
        print(f"{ticker} {field}: {len(gaps)} differ, most for {period} ({largest:.1%})")
    for (ticker, field), count in sorted(alternatives.items()):
        print(f"{ticker} {field}: {count} match the second definition")


if __name__ == "__main__":
    main()
