#!/usr/bin/env python3
"""Checks what news an Alpaca account can read about the companies of the test set.

Usage: check_news_access.py [--days N]

It reads the keys from the environment variables APCA_API_KEY_ID and APCA_API_SECRET_KEY. It prints
only counts, never a key or an article, because the articles are licensed.

An article can be changed after it was published. A backtest may use only what was public on the
day, so the last figures show how often that happens.
"""

import argparse
import collections
import datetime
import json
import os
import statistics
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

URL = "https://data.alpaca.markets/v1beta1/news"
COMPANIES = (
    "AAPL AMGN AMZN AXP BA CAT CRM CSCO CVX DIS GOOGL GS HD HON IBM JNJ JPM KO MCD MMM MRK MSFT "
    "NKE NVDA PG SHW TRV UNH V WMT"
).split()
SECONDS_BETWEEN_REQUESTS = 0.35  # The free plan allows 200 requests a minute.
MAX_PAGES = 600


def request(parameters, keys):
    """One page of results. Exits with a clear message if the account may not read it."""
    headers = {"APCA-API-KEY-ID": keys[0], "APCA-API-SECRET-KEY": keys[1]}
    page = urllib.request.Request(f"{URL}?{urllib.parse.urlencode(parameters)}", headers=headers)
    problem = ""
    for attempt in range(5):
        time.sleep(SECONDS_BETWEEN_REQUESTS)
        try:
            with urllib.request.urlopen(page, timeout=60) as response:
                return json.load(response)
        except urllib.error.HTTPError as error:
            if error.code == 429 or error.code >= 500:
                problem = f"The last answer was {error.code}."
                time.sleep(2**attempt * 5)
                continue
            meaning = {401: "the keys are wrong", 403: "this account may not read the news"}
            sys.exit(f"Alpaca answered {error.code}: {meaning.get(error.code, error.reason)}.")
        except (urllib.error.URLError, TimeoutError) as error:
            problem = str(error)
            time.sleep(2**attempt)
    sys.exit(f"Alpaca can't be reached or is too busy. {problem}")


def articles(start, end, keys):
    """All articles between two days that name one of the companies, each once."""
    found, token = {}, None
    for page in range(1, MAX_PAGES + 1):
        parameters = {
            "symbols": ",".join(COMPANIES),
            "start": start.isoformat(),
            "end": end.isoformat(),
            "limit": 50,
            "sort": "asc",
            "include_content": "true",
        }
        if token:
            parameters["page_token"] = token
        reply = request(parameters, keys)
        found |= {article["id"]: article for article in reply.get("news") or []}
        token = reply.get("next_page_token")
        if page % 20 == 0:
            print(f"  {len(found):,} articles so far", flush=True)
        if not token:
            return list(found.values())
    print(f"  Stopped after {MAX_PAGES} pages, so there are more.")
    return list(found.values())


def moment(text):
    return datetime.datetime.fromisoformat(text.replace("Z", "+00:00"))


def share(part, whole):
    return f"{100 * part / whole:.0f}%" if whole else "-"


def report(found):
    """Prints how much there is, and how much of it is usable."""
    total = len(found)
    named, alone = collections.Counter(), collections.Counter()
    for article in found:
        symbols = set(article.get("symbols") or [])
        for symbol in symbols & set(COMPANIES):
            named[symbol] += 1
            alone[symbol] += len(symbols) <= 2
    texts = [len(article.get("content") or "") for article in found]
    short = [len(a.get("headline") or "") + len(a.get("summary") or "") for a in found]
    delays = [
        (moment(a["updated_at"]) - moment(a["created_at"])).total_seconds() for a in found
    ]
    print(f"Articles: {total:,}")
    print(f"With a summary: {share(sum(bool(a.get('summary')) for a in found), total)}")
    print(f"With full text: {share(sum(map(bool, texts)), total)}")
    print(f"Characters, headline and summary: {sum(short):,}, full text: {sum(texts):,}")
    print(f"Median full text: {statistics.median([t for t in texts if t] or [0]):,.0f} characters")
    repeated = total - len({(a.get("headline") or "").strip().lower() for a in found})
    print(f"Repeated headlines: {share(repeated, total)}")
    print(f"Changed over 1 hour after publishing: {share(sum(d > 3600 for d in delays), total)}")
    print(f"Changed over 1 day after publishing: {share(sum(d > 86400 for d in delays), total)}")
    print("\nCompany   articles   naming at most 2 stocks")
    for symbol in COMPANIES:
        print(f"{symbol:<7}{named[symbol]:>11,}{alone[symbol]:>26,}")


def main():
    parser = argparse.ArgumentParser(description="Counts the news an Alpaca account can read.")
    parser.add_argument("--days", type=int, default=30, help="how far back (default 30)")
    options = parser.parse_args()
    keys = [os.environ.get(name, "") for name in ("APCA_API_KEY_ID", "APCA_API_SECRET_KEY")]
    if not all(keys):
        sys.exit("Set APCA_API_KEY_ID and APCA_API_SECRET_KEY first.")
    end = datetime.date.today() - datetime.timedelta(days=1)
    start = end - datetime.timedelta(days=options.days)
    print(f"News about {len(COMPANIES)} companies, {start} to {end}")
    report(articles(start, end, keys))
    print("\nHow far back it goes, in one week of March")
    for year in (2015, 2016, 2018, 2020, 2022, 2024, 2026):
        week = articles(datetime.date(year, 3, 1), datetime.date(year, 3, 7), keys)
        full = share(sum(bool(a.get("content")) for a in week), len(week))
        print(f"{year}: {len(week):,} articles, {full} with full text")


if __name__ == "__main__":
    main()
