"""Updates the report with the newest prices and news, in one command.

Usage: python3 -m news_reader.daily [--no-rating]

It downloads the Sharadar tables and the recent news, has a model rate the articles that have no
rating yet, ranks the companies, and writes out/report.html. It needs the keys of Alpaca and, to
rate, of Bedrock in the environment of the terminal, and never prints or stores them. Downloading
from Sharadar means accepting https://sharadar.com/terms.

The news stays in data/daily, apart from data/news, so that the results measured there can still be
repeated. The first ranking of each day of prices is also kept in out/history and never changed, as
a record of what the ranking said before anyone knew what happened next.
"""

import argparse
import datetime
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from filing_reader.read import Asker, Budget, input_tokens, positive
from news_reader import alpaca, rate, rating, report

ROOT = Path(__file__).resolve().parent.parent
MODEL = "us.amazon.nova-2-lite-v1:0"
# News is asked for again from a few days before the newest article, in case some arrived late.
OVERLAP_DAYS = 3


def find_engine(root, windows=os.name == "nt"):
    """The signalforge program, or None."""
    name = "signalforge.exe" if windows else "signalforge"
    places = [root / "engine" / name, root / "build" / "release" / name]
    return next((path for path in places if path.is_file()), None)


def fetch_prices(data, run=subprocess.run):
    """Downloads the tables, and replaces the old ones only once all of them have arrived."""
    data.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=data) as new:
        run([sys.executable, str(ROOT / "tools" / "fetch_sharadar.py"), new], check=True)
        (data / "sharadar").mkdir(exist_ok=True)
        for table in Path(new).glob("*.csv"):
            table.replace(data / "sharadar" / table.name)


def fetch_news(source, path, today):
    """Adds the news that the page may show to the file at `path`, and returns all of it."""
    rows = alpaca.load(path)
    first = today - datetime.timedelta(days=report.DAYS_OF_NEWS + 1)
    if rows:
        newest = max(alpaca.moment(row["created_at"]) for row in rows).date()
        first = max(first, newest - datetime.timedelta(days=OVERLAP_DAYS))
    found = [kept for kept in map(alpaca.row, source.articles(first, today)) if kept]
    rows = alpaca.merge(rows, found)
    alpaca.save(path, rows)
    return rows


def newest_time(articles):
    return max(alpaca.moment(article["known_at"]) for article in articles)


def unrated(articles, ratings):
    """The questions about the articles of the page's days that no rating answers."""
    until = newest_time(articles)
    since = until - datetime.timedelta(days=report.DAYS_OF_NEWS)
    done = {(row["id"], row["company"]) for row in ratings}
    return [
        (article, company)
        for article, company in rate.questions(articles)
        if since < alpaca.moment(article["known_at"]) <= until
        and (article["id"], company) not in done
    ]


def known_ratings(daily, study):
    """Ratings of both files. The daily one counts if both rated the same article."""
    rows = alpaca.load(study) + alpaca.load(daily)
    return list({(row["id"], row["company"]): row for row in rows}.values())


def rate_new(asker, asked, path):
    """Rates the questions and adds the ratings to the file at `path`.

    Returns how many got no usable rating. Raises SystemExit if the cost limit left some unasked.
    """
    rows, counts = rate.rate_all(asker, asked, jobs=6)
    kept = {(row["id"], row["company"]): row for row in alpaca.load(path) + rows}
    alpaca.save(path, sorted(kept.values(), key=lambda r: (r["known_at"], r["id"], r["company"])))
    if counts["not asked"]:
        raise SystemExit("The cost limit was reached. Run again with a higher --max-cost.")
    return counts["not usable"]


def record(history, rank, page, last_day, news_until, now):
    """Keeps the ranking of a day of prices. Returns False if that day has a record already."""
    target = history / last_day
    if target.exists():
        return False
    history.mkdir(parents=True, exist_ok=True)
    unfinished = Path(tempfile.mkdtemp(dir=history))
    shutil.copy(rank / "ranking.csv", unfinished / "ranking.csv")
    shutil.copy(rank / "market" / "tickers.csv", unfinished / "tickers.csv")
    (unfinished / "report.html").write_text(page, "utf-8")
    times = {
        "recorded_at": now.strftime("%Y-%m-%dT%H:%M:%SZ"),
        "prices_until": last_day,
        "news_until": news_until.strftime("%Y-%m-%dT%H:%M:%SZ"),
    }
    (unfinished / "record.json").write_text(json.dumps(times), "utf-8")
    unfinished.rename(target)
    return True


def arguments(argv=None):
    parser = argparse.ArgumentParser(description="Update the report with new prices and news.")
    parser.add_argument("--no-rating", action="store_true", help="don't ask the model; costs nothing")
    parser.add_argument("--max-cost", type=positive, default=1.0, help="in dollars (default 1)")
    parser.add_argument("--engine", type=Path, help="the signalforge program")
    parser.add_argument("--model", default=MODEL)
    parser.add_argument("--region", default="us-east-2")
    parser.add_argument("--input-price", type=positive, default=0.33, help="$ per million tokens")
    parser.add_argument("--output-price", type=positive, default=2.75, help="$ per million tokens")
    return parser.parse_args(argv)


def bedrock(options):
    from filing_reader.bedrock import Bedrock  # noqa: PLC0415

    return rate.Paced(Bedrock(options.model, options.region, use_schema=False), per_minute=18)


def update(options, root, source, provider=bedrock, run=subprocess.run, now=None):
    """Does the whole update under `root`. `source` gives the news."""
    now = now or datetime.datetime.now(datetime.timezone.utc)
    engine = options.engine or find_engine(root)
    if engine is None:
        raise SystemExit("The signalforge program is missing. Put it in engine/ or use --engine.")
    data, out = root / "data", root / "out"
    daily = data / "daily"

    print("1/4 Prices from Sharadar", flush=True)
    fetch_prices(data, run)

    print("2/4 News from Alpaca", flush=True)
    articles = fetch_news(source, daily / "articles.jsonl", now.date())
    if not articles:
        raise SystemExit("Alpaca returned no news.")
    ratings_path, study = daily / "ratings.jsonl", data / "news" / "ratings.jsonl"
    asked = unrated(articles, known_ratings(ratings_path, study))

    print(f"3/4 Articles without a rating: {len(asked):,}", flush=True)
    if asked and not options.no_rating:
        budget = Budget(options.input_price, options.output_price, options.max_cost)
        tokens = sum(
            input_tokens(rating.user_message(group), rating) for group in rate.batches(asked)
        )
        expected = budget.cost(tokens, rate.USUAL_OUTPUT_TOKENS_PER_ARTICLE * len(asked))
        print(f"    About ${expected:.2f}. The limit is ${options.max_cost:.2f}.", flush=True)
        asker = Asker(
            provider(options), budget, daily / "replies", rating, rate.MAX_OUTPUT_TOKENS
        )
        try:
            unusable = rate_new(asker, asked, ratings_path)
        except (Exception, KeyboardInterrupt) as error:
            raise SystemExit(
                f"Rating stopped: {type(error).__name__}: {error}\n"
                "A Bedrock key can expire. Finished replies are saved, so the same command goes "
                "on from here. With --no-rating the page is built without the new ratings."
            ) from None
        print(f"    Spent ${budget.spent:.4f}. Without a usable rating: {unusable:,}", flush=True)

    print("4/4 Ranking and page", flush=True)
    rank = out / "rank"
    run(
        [str(engine), "rank", "--from", str(data / "sharadar"), "--out", str(rank)],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    ratings = known_ratings(ratings_path, study)
    ranked, last_day = report.read_ranking(rank)
    if any(row["ticker"] not in rating.NAMES for row in ranked):
        raise SystemExit("The tables hold companies without news. Rank the real companies.")
    until = newest_time(articles)
    news = report.recent_news(ratings, articles, until)
    left = unrated(articles, ratings) if options.no_rating else []
    page = report.page(ranked, last_day, news, until, len(left))
    out.mkdir(parents=True, exist_ok=True)
    (out / "report.html").write_text(page, "utf-8")

    print(f"\n{len(ranked)} companies, prices to {last_day}, news to {until:%Y-%m-%d %H:%M} UTC")
    print(f"Open {(out / 'report.html').resolve()}")
    if left:
        print("This page is not recorded in out/history, because some news has no rating.")
    elif record(out / "history", rank, page, last_day, until, now):
        print(f"Recorded in out/history/{last_day}")
    else:
        print(f"out/history/{last_day} has a record already, which stays as it was.")


def main():
    options = arguments()
    # Everything that can be checked is checked before anything is downloaded.
    if not options.no_rating and importlib.util.find_spec("boto3") is None:
        sys.exit("Rating needs boto3: python -m pip install boto3 (or use --no-rating).")
    source = alpaca.from_environment()
    try:
        update(options, ROOT, source)
    except subprocess.CalledProcessError as error:
        sys.exit(f"Stopped: {Path(error.cmd[1]).name} failed. The message is above.")
    except RuntimeError as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
