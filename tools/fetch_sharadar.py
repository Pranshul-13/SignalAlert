#!/usr/bin/env python3
"""Downloads the Sharadar tables that `signalforge import` reads.

Usage: fetch_sharadar.py DIR [--years N]

Downloading means accepting https://sharadar.com/terms: personal use only, and no sharing of the
data. Keep DIR out of git; /data/ is ignored.

It uses Sharadar's public test key, which covers the 30 companies below for the last five years. Set
SHARADAR_API_KEY to use your own key.
"""

import argparse
import datetime
import os
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

API = "https://api.sharadar.com/v1.0/data/"
TICKERS = (
    "AAPL AMGN AMZN AXP BA CAT CRM CSCO CVX DIS GOOGL GS HD HON IBM "
    "JNJ JPM KO MCD MMM MRK MSFT NKE NVDA PG SHW TRV UNH V WMT"
).split()
ROW_LIMIT = 10_000  # The API cuts longer answers off without saying so.


def fetch(table, **parameters):
    """Returns the header line and the data lines."""
    key = os.environ.get("SHARADAR_API_KEY", "test-api-key")
    query = urllib.parse.urlencode({**parameters, "format": "csv", "api_key": key})
    try:
        with urllib.request.urlopen(f"{API}{table}?{query}", timeout=60) as response:
            lines = response.read().decode().splitlines()
    except urllib.error.HTTPError as error:
        # The message leaves out the address, which contains the key.
        raise SystemExit(f"{table} {parameters}: HTTP {error.code}") from None
    if not lines or "ticker" not in lines[0].split(","):
        raise SystemExit(f"{table} {parameters}: the answer is not a table")
    if len(lines) > ROW_LIMIT:
        raise SystemExit(f"{table} {parameters}: the answer may be cut off")
    return lines[0], lines[1:]


def save(path, parts):
    headers = {header for header, _ in parts}
    if len(headers) != 1:
        raise SystemExit(f"{path.name}: the columns differ between requests")
    rows = [row for _, part in parts for row in part]
    path.write_text("\n".join([headers.pop(), *rows]) + "\n", encoding="utf-8", newline="\n")
    print(f"{path.name}: {len(rows)} rows")


def main():
    parser = argparse.ArgumentParser(description="Download the Sharadar tables.")
    parser.add_argument("directory", type=Path)
    parser.add_argument("--years", type=int, default=5)
    options = parser.parse_args()
    # Whole weeks, so that February 29 needs no special case.
    start = datetime.date.today() - datetime.timedelta(weeks=52 * options.years)
    since = {"from": start.isoformat()}

    options.directory.mkdir(parents=True, exist_ok=True)
    everything = ",".join(TICKERS)
    save(options.directory / "tickers.csv", [fetch("tickers", ticker=everything)])
    save(options.directory / "actions.csv", [fetch("actions", ticker=everything, **since)])
    save(
        options.directory / "stocks.csv",
        [fetch("stocks", ticker=ticker, **since) for ticker in TICKERS],
    )
    save(
        options.directory / "fundamentals.csv",
        [fetch("fundamentals", ticker=everything, dimension="ARQ", **since)],
    )


if __name__ == "__main__":
    main()
