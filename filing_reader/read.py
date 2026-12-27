#!/usr/bin/env python3
"""Lets a language model read the releases, and saves its answers for filing_reader.score.

Usage: python3 -m filing_reader.read --model ID --input-price X --output-price Y --out ANSWERS

Prices are in dollars per million tokens, from the provider's price list. --dry-run shows what a run
would cost and asks no model. --max-cost stops a run before it costs more, 5 dollars unless given.

Every reply is saved in DIR/replies, so stopping and starting again never pays twice for the same
question. Changing the prompt or the model asks again.
"""

import argparse
import collections
import concurrent.futures
import hashlib
import json
import re
import threading
from pathlib import Path

from filing_reader import prompt

CHARACTERS_PER_TOKEN = 2.5  # Tables of numbers need more tokens than prose. This errs on the high side.
MAX_OUTPUT_TOKENS = 4000
USUAL_OUTPUT_TOKENS = 700
VARIANTS = ("original", "altered")


class OverBudget(Exception):
    pass


class Budget:
    """Keeps the cost of all requests, including those under way, below a limit."""

    def __init__(self, input_price, output_price, limit):
        self.input_price = input_price
        self.output_price = output_price
        self.limit = limit
        self.spent = 0.0
        self.reserved = 0.0
        self.lock = threading.Lock()

    def cost(self, input_tokens, output_tokens):
        return (input_tokens * self.input_price + output_tokens * self.output_price) / 1e6

    def reserve(self, amount):
        with self.lock:
            if self.spent + self.reserved + amount > self.limit:
                raise OverBudget
            self.reserved += amount

    def settle(self, amount, cost):
        with self.lock:
            self.reserved -= amount
            self.spent += cost


def input_tokens(message, task=prompt):
    """A cautious estimate."""
    return round((len(task.SYSTEM) + len(message)) / CHARACTERS_PER_TOKEN)


class Asker:
    """Asks a model, unless the reply to the same question is saved already.

    The task is a module with the SYSTEM prompt and the SCHEMA of the reply.
    """

    def __init__(self, provider, budget, directory, task=prompt, max_tokens=MAX_OUTPUT_TOKENS):
        self.task = task
        self.max_tokens = max_tokens
        self.provider = provider
        self.budget = budget
        model = re.sub(r"[^\w.-]", "_", provider.settings()["model"])
        self.directory = directory / model

    def path(self, message):
        question = [
            self.provider.settings(),
            self.task.SYSTEM,
            self.task.SCHEMA,
            message,
            self.max_tokens,
        ]
        digest = hashlib.sha256(json.dumps(question, sort_keys=True).encode()).hexdigest()
        return self.directory / f"{digest[:32]}.json"

    def ask(self, message):
        """Returns the reply and whether it is new."""
        path = self.path(message)
        if path.exists():
            return json.loads(path.read_text(encoding="utf-8")), False
        most = self.budget.cost(input_tokens(message, self.task), self.max_tokens)
        self.budget.reserve(most)
        cost = 0.0
        try:
            reply = self.provider.ask(
                self.task.SYSTEM, message, self.task.SCHEMA, self.max_tokens
            )
            cost = self.budget.cost(reply["input_tokens"], reply["output_tokens"])
        finally:
            self.budget.settle(most, cost)
        path.parent.mkdir(parents=True, exist_ok=True)
        partial = path.with_suffix(".part")
        partial.write_text(json.dumps(reply), encoding="utf-8")
        partial.replace(path)
        return reply, True


def load(data, split, limit):
    """Releases of a split as (id, variant, text). A limit spreads evenly over the companies."""
    lines = (data / "cases.jsonl").read_text(encoding="utf-8").splitlines()
    by_company = collections.defaultdict(list)
    for case in map(json.loads, lines):
        if case["split"] == split:
            by_company[case["ticker"]].append(case["id"])
    ranked = [(i, case_id) for ids in by_company.values() for i, case_id in enumerate(ids)]
    chosen = sorted(case_id for _, case_id in sorted(ranked)[:limit])
    return [
        (case_id, variant, (data / variant / f"{case_id}.txt").read_text(encoding="utf-8"))
        for case_id in chosen
        for variant in VARIANTS
    ]


def read_all(asker, releases, jobs, progress=lambda done: None):
    """Returns the answer rows and counts. Stops asking once the budget is used up.

    An error of the provider or Ctrl+C also stops it, once the requests under way have finished.
    Calls progress with the number of releases done.
    """
    counts = collections.Counter()
    failed = threading.Event()

    def read(release):
        case_id, variant, text = release
        if failed.is_set():
            return None, "not asked, because of an error", None, False
        try:
            reply, new = asker.ask(prompt.user_message(text))
        except OverBudget:
            return None, "not asked, because of the limit", None, False
        except BaseException:
            failed.set()
            raise
        row = {"id": case_id, "variant": variant, "answers": {}}
        if reply["stopped"] == "max_tokens":
            return row, "cut off", reply, new
        try:
            row["answers"] = prompt.parse(reply["text"])
        except ValueError:
            return row, "not usable", reply, new
        return row, "read", reply, new

    rows = []
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        try:
            for done, (row, outcome, reply, new) in enumerate(pool.map(read, releases), 1):
                counts[outcome] += 1
                if row:
                    rows.append(row)
                    counts["input tokens"] += reply["input_tokens"]
                    counts["output tokens"] += reply["output_tokens"]
                    counts["new replies"] += new
                progress(done)
        except BaseException:
            failed.set()  # Otherwise the pool would first ask all remaining questions.
            raise
    return rows, counts


def positive(text):
    value = float(text)
    if not 0 < value < float("inf"):
        raise argparse.ArgumentTypeError("must be positive")
    return value


def main():
    parser = argparse.ArgumentParser(description="Let a language model read the releases.")
    parser.add_argument("--model", required=True, help="Bedrock model or inference profile ID")
    parser.add_argument("--input-price", type=positive, required=True, help="$ per million tokens")
    parser.add_argument("--output-price", type=positive, required=True, help="$ per million tokens")
    parser.add_argument("--max-cost", type=positive, default=5.0, help="in dollars (default 5)")
    parser.add_argument("--out", type=Path, help="file for the answers")
    parser.add_argument("--data", type=Path, default=Path("data/filings"))
    parser.add_argument("--split", choices=("dev", "test"), default="dev")
    parser.add_argument("--limit", type=int, help="number of releases (default: all)")
    parser.add_argument("--region", default="us-east-1")
    parser.add_argument("--jobs", type=int, default=2, help="requests at a time (default 2)")
    parser.add_argument("--temperature", type=float, help="some models don't accept one")
    parser.add_argument("--no-schema", action="store_true", help="for models without JSON schemas")
    parser.add_argument("--dry-run", action="store_true", help="only show the expected cost")
    options = parser.parse_args()
    if options.limit is not None and options.limit < 1 or options.jobs < 1:
        parser.error("--limit and --jobs must be positive")
    if not options.dry_run and not options.out:
        parser.error("--out is needed, unless this is a --dry-run")

    releases = load(options.data, options.split, options.limit)
    budget = Budget(options.input_price, options.output_price, options.max_cost)
    tokens = sum(input_tokens(prompt.user_message(text)) for _, _, text in releases)
    expected = budget.cost(tokens, USUAL_OUTPUT_TOKENS * len(releases))
    print(
        f"{len(releases)} requests for {len(releases) // 2} releases, each original and altered.\n"
        f"About {tokens / 1e6:.1f} million input tokens, or about ${expected:.2f}."
        f" The limit is ${options.max_cost:.2f}.",
        flush=True,
    )
    if options.dry_run:
        return

    from filing_reader.bedrock import Bedrock  # noqa: PLC0415

    provider = Bedrock(options.model, options.region, options.temperature, not options.no_schema)
    asker = Asker(provider, budget, options.data / "replies")

    def progress(done):
        if done % 10 == 0 or done == len(releases):
            print(f"{done} of {len(releases)} done, ${budget.spent:.4f} spent", flush=True)

    try:
        rows, counts = read_all(asker, releases, options.jobs, progress)
    except (Exception, KeyboardInterrupt) as error:
        # The error names the reason, such as a model without access or an expired key.
        raise SystemExit(
            f"Stopped: {type(error).__name__}: {error}\n"
            f"Spent ${budget.spent:.4f}. Finished replies are saved, so the same command continues."
        ) from None
    options.out.parent.mkdir(parents=True, exist_ok=True)
    options.out.write_text("".join(json.dumps(row) + "\n" for row in rows), encoding="utf-8")
    for name, count in sorted(counts.items()):
        print(f"{name:34}{count:12,}")
    whole = budget.cost(counts["input tokens"], counts["output tokens"])
    print(f"Cost of this run ${budget.spent:.4f}, and of all these replies ${whole:.4f}")
    if counts["not asked, because of the limit"]:
        raise SystemExit("The answers are incomplete. Raise --max-cost to continue.")


if __name__ == "__main__":
    main()
