"""The figures a company later reported, from the machine-readable part of its filing."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
from check_sec_filings import COMPANIES, LENDER_REVENUE, NET_INCOME, REVENUE, Filings  # noqa: E402

__all__ = ["COMPANIES", "FIELDS", "PER_SHARE", "Filings", "accepted_values"]

FIELDS = {
    "revenue": "Total revenue of the quarter",
    "net_income": "Net income of the quarter that belongs to the company's shareholders",
    "diluted_eps": "Diluted earnings per share of the quarter, by accounting rules (GAAP)",
    "operating_cash_flow": "Cash flow from operating activities since the fiscal year began",
    "cash": "Cash and cash equivalents at the end of the quarter",
    "total_assets": "Total assets at the end of the quarter",
    "shareholders_equity": "Equity that belongs to the company's shareholders, at that date",
}
PER_SHARE = {"diluted_eps"}

DILUTED_EPS = ["EarningsPerShareDiluted", "EarningsPerShareBasicAndDiluted"]
OPERATING_CASH_FLOW = ["NetCashProvidedByUsedInOperatingActivities"]
BALANCES = {
    "cash": ["CashAndCashEquivalentsAtCarryingValue"],
    "total_assets": ["Assets"],
    "shareholders_equity": ["StockholdersEquity"],
}


def accepted_values(facts, field, filed, end):
    """Every value that counts as right, in dollars. Empty if the filing doesn't have the figure.

    Only revenue can have more than one: companies report it before and after items such as interest
    expense, and a release may lead with either.
    """
    if field == "revenue":
        values = [facts.quarter([name], filed, end) for name in REVENUE + LENDER_REVENUE]
    elif field == "net_income":
        values = [facts.quarter(NET_INCOME, filed, end)]
    elif field == "diluted_eps":
        # Annual reports don't have the fourth quarter's, and it can't be worked out by subtraction.
        found = [facts.over(name, filed, end, (75, 105)) for name in DILUTED_EPS]
        values = [fact["val"] for fact in found if fact][:1]
    elif field == "operating_cash_flow":
        facts_to_date = [
            f
            for name in OPERATING_CASH_FLOW
            for f in facts.items.get(name, [])
            if f["filed"] == filed and f["end"] == end and "start" in f
        ]
        # The longest period that ends then is the year to date.
        values = [min(facts_to_date, key=lambda f: f["start"])["val"]] if facts_to_date else []
    else:
        values = [facts.at_date(BALANCES[field], filed, end)]
    return list(dict.fromkeys(float(v) for v in values if v is not None))
