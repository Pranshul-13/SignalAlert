"""Lets a language model rate every downloaded article.

Usage: python3 -m news_reader.rate --model ID --input-price X --output-price Y [--dry-run]

New AWS accounts may only send 20 requests a minute, so a request holds many articles, and requests
are spaced out. Prices are in dollars per million tokens. --max-cost stops a run before it costs
more. Replies are saved, so stopping and starting again never pays twice for the same question.
"""

import argparse
import collections
import concurrent.futures
import json
import threading
import time
from pathlib import Path

from filing_reader.read import Asker, Budget, OverBudget, input_tokens, positive
from news_reader import alpaca, rating

ARTICLES_PER_REQUEST = 20
MAX_OUTPUT_TOKENS = 4000
USUAL_OUTPUT_TOKENS_PER_ARTICLE = 50


class Paced:
    """A provider that starts at most so many requests a minute."""

    def __init__(self, provider, per_minute, clock=time.monotonic, sleep=time.sleep):
        self.provider = provider
        self.settings = provider.settings
        self.gap = 60 / per_minute
        self.clock = clock
        self.sleep = sleep
        self.next_start = 0.0
        self.lock = threading.Lock()

    def ask(self, *question):
        with self.lock:
            start = max(self.clock(), self.next_start)
            self.next_start = start + self.gap
        self.sleep(max(0.0, start - self.clock()))
        return self.provider.ask(*question)


def questions(articles):
    """Every article with each company it is about."""
    return [(article, company) for article in articles for company in article["companies"]]


def batches(asked):
    """Groups of questions, one for each request.

    The groups never change when articles are added at the end, so saved replies stay useful.
    """
    size = ARTICLES_PER_REQUEST
    return [asked[start : start + size] for start in range(0, len(asked), size)]


def finished_row(article, company, found):
    """What is kept of a rating. It holds no words of the article, because those are licensed."""
    words = " ".join(rating.text(article).split()).lower()
    quote = " ".join(found["quote"].split()).lower()
    return {
        "id": article["id"],
        "company": company,
        "known_at": article["known_at"],
        "effect": found["effect"],
        "importance": found["importance"],
        "quote_found": bool(quote) and quote in words,
    }


def rate_all(asker, asked, jobs, progress=lambda done: None):
    """Returns the ratings and counts. An error, Ctrl+C or the cost limit stops it.

    Articles without a usable rating are asked once more, in new groups.
    """
    counts = collections.Counter()
    stop = threading.Event()

    def rate(group):
        if stop.is_set():
            return group, None, None
        try:
            reply, _ = asker.ask(rating.user_message(group))
        except OverBudget:
            stop.set()
            return group, None, None
        except BaseException:
            stop.set()
            raise
        try:
            return group, rating.parse(reply["text"], len(group)), reply
        except ValueError:
            return group, [None] * len(group), reply

    rows = []
    left = asked
    for last_time in (False, True):
        again = []
        with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
            try:
                for group, found, reply in pool.map(rate, batches(left)):
                    if reply is None:
                        counts["not asked"] += len(group)
                        continue
                    counts["input tokens"] += reply["input_tokens"]
                    counts["output tokens"] += reply["output_tokens"]
                    for question, one in zip(group, found):
                        if one:
                            rows.append(finished_row(*question, one))
                        else:
                            again.append(question)
                    progress(len(rows))
            except BaseException:
                stop.set()  # Otherwise the pool would first ask all remaining questions.
                raise
        left = again
        if last_time:
            counts["not usable"] = len(again)
    counts["rated"] = len(rows)
    rows.sort(key=lambda row: (row["known_at"], row["id"], row["company"]))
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
    parser.add_argument("--jobs", type=int, default=6, help="requests at a time (default 6)")
    parser.add_argument("--per-minute", type=positive, default=18, help="requests (default 18)")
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
    groups = batches(asked)
    tokens = sum(input_tokens(rating.user_message(group), rating) for group in groups)
    expected = budget.cost(tokens, USUAL_OUTPUT_TOKENS_PER_ARTICLE * len(asked))
    print(
        f"{len(asked):,} articles to rate in {len(groups):,} requests, about ${expected:.2f} and"
        f" {len(groups) / options.per_minute:.0f} minutes. The limit is ${options.max_cost:.2f}.",
        flush=True,
    )
    if options.dry_run:
        return

    from filing_reader.bedrock import Bedrock  # noqa: PLC0415

    bedrock = Bedrock(options.model, options.region, use_schema=not options.no_schema)
    provider = Paced(bedrock, options.per_minute)
    asker = Asker(provider, budget, options.data / "replies", rating, MAX_OUTPUT_TOKENS)

    def progress(done):
        print(f"{done:,} of {len(asked):,} rated, ${budget.spent:.4f} spent", flush=True)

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
