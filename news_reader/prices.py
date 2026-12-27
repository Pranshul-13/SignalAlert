"""Downloads daily prices from Alpaca, to compare the news with what the market did.

Usage: python3 -m news_reader.prices

It needs the same keys as news_reader.alpaca. Prices are licensed, so they stay in data/news, which
git ignores. They are adjusted for splits and dividends, because only their changes are used. The
backtester must not use them: it needs prices as traded.
"""

import argparse
import datetime
import json
import sys
from pathlib import Path

from news_reader import alpaca

URL = "https://data.alpaca.markets/v2/stocks/bars"
MARKET = "SPY"  # A fund that holds the 500 largest US companies.


def download(source, start, end):
    """Opening and closing prices as {symbol: {date: [open, close]}}."""
    parameters = {
        "symbols": ",".join([*alpaca.COMPANIES, MARKET]),
        "timeframe": "1Day",
        "start": start.isoformat(),
        "end": end.isoformat(),
        "adjustment": "all",
        "limit": 10000,
    }
    prices = {}
    while True:
        reply = source.page(parameters, URL)
        for symbol, bars in (reply.get("bars") or {}).items():
            for bar in bars:
                # A bar's time is midnight in New York, which is the same date in UTC.
                prices.setdefault(symbol, {})[bar["t"][:10]] = [bar["o"], bar["c"]]
        if not reply.get("next_page_token"):
            return prices
        parameters["page_token"] = reply["next_page_token"]


def main():
    parser = argparse.ArgumentParser(description="Downloads daily prices from Alpaca.")
    parser.add_argument(
        "--since", type=datetime.date.fromisoformat, default=datetime.date(2026, 4, 1)
    )
    parser.add_argument("--data", type=Path, default=Path("data/news"))
    options = parser.parse_args()
    source = alpaca.from_environment()
    last = datetime.datetime.now(datetime.timezone.utc).date() - datetime.timedelta(days=1)
    try:
        prices = download(source, options.since, last)
    except RuntimeError as error:
        sys.exit(str(error))
    days = prices.get(MARKET, {})
    if not days:
        sys.exit("Alpaca returned no prices.")
    options.data.mkdir(parents=True, exist_ok=True)
    (options.data / "prices.json").write_text(json.dumps(prices), "utf-8")
    print(f"{len(prices)} symbols, {len(days)} trading days, {min(days)} to {max(days)}")
    short = [s for s in alpaca.COMPANIES if len(prices.get(s, {})) != len(days)]
    print(f"With missing days: {', '.join(short) or 'none'}")


if __name__ == "__main__":
    main()
