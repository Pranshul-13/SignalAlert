"""Lets a language model rate every downloaded article.

Usage: python3 -m news_reader.rate --model ID --input-price X --output-price Y [--dry-run]

Prices are in dollars per million tokens. --max-cost stops a run before it costs more. Replies are
saved, so stopping and starting again never pays twice for the same question.
"""

import argparse
import collections
import concurrent.futures
import json
import threading
from pathlib import Path

from filing_reader.read import Asker, Budget, OverBudget, input_tokens, positive
from news_reader import alpaca, rating

MAX_OUTPUT_TOKENS = 400
USUAL_OUTPUT_TOKENS = 70


def questions(articles):
    """Every article with each company it is about."""
    return [(article, company) for article in articles for company in article["companies"]]


def rate_all(asker, asked, jobs, progress=lambda done: None):
    """Returns the ratings and counts. An error, Ctrl+C or the cost limit stops it."""
    counts = collections.Counter()
    stop = threading.Event()

    def rate(question):
        article, company = question
        if stop.is_set():
            return None, "not asked", None
        try:
            reply, _ = asker.ask(rating.user_message(article, company))
        except OverBudget:
            stop.set()
            return None, "not asked", None
        except BaseException:
            stop.set()
            raise
        try:
            found = rating.parse(reply["text"])
        except ValueError:
            return None, "not usable", reply
        words = " ".join(rating.text(article).split()).lower()
        quote = " ".join(found.pop("quote").split()).lower()
        row = {"id": article["id"], "company": company, "known_at": article["known_at"]} | found
        return row | {"quote_found": bool(quote) and quote in words}, "rated", reply

    rows = []
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        try:
            for done, (row, outcome, reply) in enumerate(pool.map(rate, asked), 1):
                counts[outcome] += 1
                if row:
                    rows.append(row)
                if reply:
                    counts["input tokens"] += reply["input_tokens"]
                    counts["output tokens"] += reply["output_tokens"]
                progress(done)
        except BaseException:
            stop.set()  # Otherwise the pool would first ask all remaining questions.
            raise
    return rows, counts


def main():
    parser = argparse.ArgumentParser(description="Let a language model rate the news.")
    parser.add_argument("--model", required=True, help="Bedrock model or inference profile ID")
    parser.add_argument("--input-price", type=positive, required=True, help="$ per million tokens")
    parser.add_argument("--output-price", type=positive, required=True, help="$ per million tokens")
    parser.add_argument("--max-cost", type=positive, default=10.0, help="in dollars (default 10)")
    parser.add_argument("--data", type=Path, default=Path("data/news"))
    parser.add_argument("--limit", type=int, help="number of articles (default: all)")
    parser.add_argument("--region", default="us-east-1")
    parser.add_argument("--jobs", type=int, default=4, help="requests at a time (default 4)")
    parser.add_argument("--no-schema", action="store_true", help="for models without JSON schemas")
    parser.add_argument("--dry-run", action="store_true", help="only show the expected cost")
    options = parser.parse_args()
    if options.limit is not None and options.limit < 1 or options.jobs < 1:
        parser.error("--limit and --jobs must be positive")

    articles = alpaca.load(options.data / "articles.jsonl")
    asked = questions(articles[: options.limit])
    if not asked:
        raise SystemExit("There are no articles. Run news_reader.alpaca first.")
    budget = Budget(options.input_price, options.output_price, options.max_cost)
    tokens = sum(input_tokens(rating.user_message(*q), rating) for q in asked)
    expected = budget.cost(tokens, USUAL_OUTPUT_TOKENS * len(asked))
    print(
        f"{len(asked):,} articles to rate, about {tokens / 1e6:.1f} million input tokens,"
        f" or about ${expected:.2f}. The limit is ${options.max_cost:.2f}.",
        flush=True,
    )
    if options.dry_run:
        return

    from filing_reader.bedrock import Bedrock  # noqa: PLC0415

    provider = Bedrock(options.model, options.region, use_schema=not options.no_schema)
    asker = Asker(provider, budget, options.data / "replies", rating, MAX_OUTPUT_TOKENS)

    def progress(done):
        if done % 100 == 0 or done == len(asked):
            print(f"{done:,} of {len(asked):,} done, ${budget.spent:.4f} spent", flush=True)

    try:
        rows, counts = rate_all(asker, asked, options.jobs, progress)
    except (Exception, KeyboardInterrupt) as error:
        raise SystemExit(
            f"Stopped: {type(error).__name__}: {error}\n"
            f"Spent ${budget.spent:.4f}. Finished replies are saved, so the same command continues."
        ) from None
    alpaca.save(options.data / "ratings.jsonl", rows)
    for name, count in sorted(counts.items()):
        print(f"{name:20}{count:12,}")
    for effect in rating.EFFECTS:
        print(f"{effect:20}{sum(row['effect'] == effect for row in rows):12,}")
    print(f"{'quote in article':20}{sum(row['quote_found'] for row in rows):12,}")
    whole = budget.cost(counts["input tokens"], counts["output tokens"])
    print(f"Cost of this run ${budget.spent:.4f}, and of all these replies ${whole:.4f}")
    if counts["not asked"]:
        raise SystemExit("The ratings are incomplete. Raise --max-cost to continue.")


if __name__ == "__main__":
    main()
