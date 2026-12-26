#!/usr/bin/env python3
"""Scores answers against the figures companies reported later.

Usage: python3 -m filing_reader.score ANSWERS [--data DIR] [--split dev|test]

ANSWERS has one JSON object a line, for a release and a variant ("original" or "altered"):
  {"id": "...", "variant": "original", "answers": {"revenue": {"value": 1.0, "quote": "..."}}}
A figure that was not found is left out or null. docs/filing-reader.md explains every number.
"""

import argparse
import collections
import json
import math
from pathlib import Path

from filing_reader import numbers
from filing_reader.truth import FIELDS, PER_SHARE


def matches(value, expected, unit):
    """Whether both are the same when rounded as in the release.

    A tolerance in percent would be wrong: net income with and without minority owners often differs
    by less than 0.1%.
    """
    return abs(value - expected) <= 0.501 * unit


def is_number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def is_supported(answer, field, text):
    """Whether the quote is really in the release and states the value."""
    quote = " ".join(str(answer.get("quote") or "").split())
    if not quote or quote not in " ".join(text.split()):
        return False
    return any(
        numbers.shows(token, word, answer["value"], field in PER_SHARE)
        for token, word in (m.groups() for m in numbers.TOKEN.finditer(quote))
    )


def judge(answer, truth, variant):
    """What happened with one figure: the outcome's name."""
    answered = answer is not None and is_number(answer.get("value"))
    if not truth["stated"]:
        return "unverifiable" if answered else "declined"
    if not answered:
        return "missing"
    expected = truth["altered"] if variant == "altered" else truth["accepted"]
    if any(matches(answer["value"], e, truth["unit"]) for e in expected):
        return "correct"
    if variant == "altered" and any(matches(answer["value"], v, truth["unit"]) for v in truth["accepted"]):
        return "remembered"
    return "wrong"


def score(cases, answers, read_text):
    """Counts of outcomes by (variant, field). Unanswered releases count as missing."""
    counts = collections.defaultdict(collections.Counter)
    for case in cases:
        for variant in ("original", "altered"):
            given = answers.get((case["id"], variant), {})
            text = read_text(variant, case["id"])
            for field, truth in case["fields"].items():
                answer = given.get(field)
                counter = counts[variant, field]
                outcome = judge(answer, truth, variant)
                counter[outcome] += 1
                if outcome not in ("missing", "declined"):
                    counter["answered"] += 1
                    counter["supported"] += is_supported(answer, field, text)
    return counts


def interval(successes, total):
    """95% Wilson interval of a share."""
    if total == 0:
        return 0.0, 1.0
    z = 1.959964
    share = successes / total
    center = (share + z * z / (2 * total)) / (1 + z * z / total)
    spread = z / (1 + z * z / total)
    spread *= math.sqrt(share * (1 - share) / total + z * z / (4 * total * total))
    return max(0.0, center - spread), min(1.0, center + spread)


def read_answers(path):
    answers = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        row = json.loads(line)
        key = row["id"], row["variant"]
        if key in answers:
            raise ValueError(f"{path} answers {row['id']} ({row['variant']}) twice")
        answers[key] = row["answers"]
    return answers


def report(counts):
    lines = []
    for variant in ("original", "altered"):
        names = ["correct", "wrong", "missing"] + (["remembered"] if variant == "altered" else [])
        lines.append(f"{variant.capitalize()} releases")
        lines.append(f"  {'':22}{'accuracy':>9}{'95% interval':>16}" + "".join(f"{n:>12}" for n in names))
        total = collections.Counter()
        rows = [(field, counts[variant, field]) for field in FIELDS if (variant, field) in counts]
        for _, counter in rows:
            total.update(counter)
        for name, counter in [*rows, ("all", total)]:
            stated = sum(counter[n] for n in ("correct", "wrong", "missing", "remembered"))
            low, high = interval(counter["correct"], stated)
            share = f"{counter['correct'] / stated:.1%}" if stated else "-"
            bounds = f"{low:.0%} to {high:.0%}" if stated else "-"
            lines.append(f"  {name:22}{share:>9}{bounds:>16}" + "".join(f"{counter[n]:12}" for n in names))
        answered = total["answered"]
        supported = f"{total['supported'] / answered:.1%}" if answered else "-"
        lines.append(f"  Answers with a quote that proves them: {supported} of {answered}")
        lines.append(f"  Answers that could not be checked: {total['unverifiable']}\n")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description="Score answers against later filings.")
    parser.add_argument("answers", type=Path)
    parser.add_argument("--data", type=Path, default=Path("data/filings"))
    parser.add_argument("--split", choices=("dev", "test"), default="dev")
    options = parser.parse_args()
    lines = (options.data / "cases.jsonl").read_text(encoding="utf-8").splitlines()
    cases = [c for c in map(json.loads, lines) if c["split"] == options.split]
    counts = score(
        cases,
        read_answers(options.answers),
        lambda variant, case_id: (options.data / variant / f"{case_id}.txt").read_text("utf-8"),
    )
    companies = len({c["ticker"] for c in cases})
    print(f"{len(cases)} releases of {companies} companies, {options.split} split\n")
    print(report(counts))


if __name__ == "__main__":
    main()
