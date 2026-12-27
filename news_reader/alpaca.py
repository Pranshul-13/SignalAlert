"""Downloads news about the test set's companies from Alpaca, to read it later with a model.

Usage: python3 -m news_reader.alpaca [--since 2026-04-01]

It reads the keys from the environment variables APCA_API_KEY_ID and APCA_API_SECRET_KEY, and never
prints or stores them. The articles are licensed, so they stay in data/news, which git ignores, and
only counts are printed. Running it again adds what is new.

Alpaca removed its older news in 2026, so the default start is just before the first article left.
"""

import argparse
import collections
import datetime
import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

URL = "https://data.alpaca.markets/v1beta1/news"
# The 30 companies of the filing reader. Articles about Alphabet may name either of its shares.
COMPANIES = (
    "AAPL AMGN AMZN AXP BA CAT CRM CSCO CVX DIS GOOGL GS HD HON IBM JNJ JPM KO MCD MMM MRK MSFT "
    "NKE NVDA PG SHW TRV UNH V WMT"
).split()
OTHER_SHARES = {"GOOG": "GOOGL"}
SECONDS_BETWEEN_REQUESTS = 0.35  # The free plan allows 200 requests a minute.


class Alpaca:
    """Asks Alpaca for pages of news."""

    def __init__(self, key, secret, opener=urllib.request.urlopen, sleep=time.sleep):
        self.headers = {"APCA-API-KEY-ID": key, "APCA-API-SECRET-KEY": secret}
        self.opener = opener
        self.sleep = sleep

    def page(self, parameters, url=URL):
        """One page of results. Raises RuntimeError if Alpaca refuses or stays unavailable."""
        address = f"{url}?{urllib.parse.urlencode(parameters)}"
        request = urllib.request.Request(address, headers=self.headers)
        for attempt in range(6):
            self.sleep(SECONDS_BETWEEN_REQUESTS)
            try:
                with self.opener(request, timeout=60) as response:
                    return json.load(response)
            except urllib.error.HTTPError as error:
                if error.code != 429 and error.code < 500:
                    meaning = {401: "the keys are wrong", 403: "this account may not read this"}
                    reason = meaning.get(error.code, error.reason)
                    raise RuntimeError(f"Alpaca answered {error.code}: {reason}.") from None
                problem = f"The last answer was {error.code}."
            except (urllib.error.URLError, TimeoutError) as error:
                problem = str(error)
            self.sleep(2**attempt)
        raise RuntimeError(f"Alpaca can't be reached or is too busy. {problem}")

    def articles(self, start, end):
        """All articles of the companies between two days, both included."""
        parameters = {
            "symbols": ",".join([*COMPANIES, *OTHER_SHARES]),
            "start": f"{start.isoformat()}T00:00:00Z",
            "end": f"{end.isoformat()}T23:59:59Z",
            "limit": 50,
            "sort": "asc",
            "include_content": "true",
        }
        while True:
            reply = self.page(parameters)
            yield from reply.get("news") or []
            if not reply.get("next_page_token"):
                return
            parameters["page_token"] = reply["next_page_token"]


def moment(text):
    """A time in UTC. Raises ValueError if it has no time zone."""
    time_read = datetime.datetime.fromisoformat(text.replace("Z", "+00:00"))
    if time_read.tzinfo is None:
        raise ValueError(f"no time zone: {text}")
    return time_read.astimezone(datetime.timezone.utc)


def row(article):
    """The parts of an article that are kept, or None if it isn't about one of the companies."""
    symbols = {OTHER_SHARES.get(s, s) for s in article.get("symbols") or []}
    companies = sorted(symbols & set(COMPANIES))
    if not companies:
        return None
    # The text is as it was after the last change, so it counts as known only from then on.
    known_at = max(moment(article["created_at"]), moment(article["updated_at"]))
    return {
        "id": str(article["id"]),
        "known_at": known_at.strftime("%Y-%m-%dT%H:%M:%SZ"),
        "created_at": moment(article["created_at"]).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "companies": companies,
        "other_symbols": len(symbols) - len(companies),
        "source": article.get("source") or "",
        "headline": article.get("headline") or "",
        "summary": article.get("summary") or "",
        "content": article.get("content") or "",
    }


def merge(old, new):
    """Articles by time. One that is there already keeps the version that was known first."""
    rows = {r["id"]: r for r in new} | {r["id"]: r for r in old}
    return sorted(rows.values(), key=lambda r: (r["known_at"], r["id"]))


def load(path):
    if not path.exists():
        return []
    return [json.loads(line) for line in path.read_text("utf-8").splitlines()]


def save(path, rows):
    path.parent.mkdir(parents=True, exist_ok=True)
    unfinished = path.with_suffix(".tmp")
    unfinished.write_text("".join(json.dumps(r) + "\n" for r in rows), "utf-8")
    unfinished.replace(path)


def report(rows):
    print(f"\n{len(rows):,} articles in all")
    for title, key in (("Month", lambda r: r["known_at"][:7]), ("Source", lambda r: r["source"])):
        print(f"\n{title}")
        for name, count in sorted(collections.Counter(map(key, rows)).items()):
            print(f"  {name:<20}{count:>8,}")
    named = collections.Counter(c for r in rows for c in r["companies"])
    print("\nCompany")
    print("  " + ", ".join(f"{c} {named[c]:,}" for c in COMPANIES))
    changed = sum(moment(r["known_at"]) > moment(r["created_at"]) for r in rows)
    texts = sum(len(r["headline"]) + len(r["summary"]) + len(r["content"]) for r in rows)
    print(f"\nChanged after publishing: {changed:,}. Characters of text: {texts:,}")


def from_environment():
    """Alpaca with the keys of the environment. Exits with a message if there are none."""
    keys = [os.environ.get(name, "") for name in ("APCA_API_KEY_ID", "APCA_API_SECRET_KEY")]
    if not all(keys):
        sys.exit("Set APCA_API_KEY_ID and APCA_API_SECRET_KEY first.")
    return Alpaca(*keys)


def main():
    parser = argparse.ArgumentParser(description="Downloads news from Alpaca.")
    parser.add_argument(
        "--since", type=datetime.date.fromisoformat, default=datetime.date(2026, 4, 1)
    )
    parser.add_argument("--data", type=Path, default=Path("data/news"))
    options = parser.parse_args()
    alpaca = from_environment()
    path = options.data / "articles.jsonl"
    rows = load(path)
    # Yesterday is the last complete day.
    last = datetime.datetime.now(datetime.timezone.utc).date() - datetime.timedelta(days=1)
    start = options.since
    try:
        while start <= last:
            end = min(start + datetime.timedelta(days=13), last)
            found = [kept for kept in map(row, alpaca.articles(start, end)) if kept]
            rows = merge(rows, found)
            save(path, rows)
            print(f"{start} to {end}: {len(found):,} articles", flush=True)
            start = end + datetime.timedelta(days=1)
    except RuntimeError as error:
        sys.exit(str(error))
    report(rows)


if __name__ == "__main__":
    main()
