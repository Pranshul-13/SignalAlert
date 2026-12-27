"""Compares a model's ratings with a person's, and with counting good and bad words.

Usage: python3 -m news_reader.agree

It prints only counts, because the articles are licensed.
"""

import argparse
import collections
import re
from pathlib import Path

from filing_reader.score import interval
from news_reader import alpaca, rating

# Written once from common financial language, before anyone looked at the articles.
GOOD_WORDS = set(
    """
    beat beats exceeded exceeds raised raises upgrade upgraded growth grew record strong
    stronger gain gains win wins won approval approved launch launches expands expansion
    partnership profit surge surged jump jumped increase increased outperform buyback dividend
    secures awarded
    """.split()
)
BAD_WORDS = set(
    """
    miss missed misses cut cuts lowered lowers downgrade downgraded decline declined fell weak
    weaker loss losses lawsuit sued sues probe investigation recall recalled fine fined delay
    delayed layoffs drop dropped warning warns warned halt halted breach strike underperform
    """.split()
)


def name(row):
    return row["id"], row["company"]


def by_words(text):
    """The effect by which kind of word is more frequent."""
    words = re.findall(r"[a-z]+", text.lower())
    balance = sum(w in GOOD_WORDS for w in words) - sum(w in BAD_WORDS for w in words)
    return "good" if balance > 0 else "bad" if balance < 0 else "neutral"


def kappa(pairs):
    """Cohen's kappa: agreement beyond chance. 0 is chance and 1 is perfect."""
    total = len(pairs)
    agreed = sum(a == b for a, b in pairs) / total
    first, second = (collections.Counter(side) for side in zip(*pairs))
    chance = sum(first[e] * second[e] for e in rating.EFFECTS) / total**2
    return 1.0 if chance == 1 else (agreed - chance) / (1 - chance)


def compare(name, pairs):
    """Prints how often the second of each pair agrees with the first, the person."""
    right = sum(a == b for a, b in pairs)
    low, high = interval(right, len(pairs))
    opposite = sum({a, b} == {"good", "bad"} for a, b in pairs)
    print(
        f"{name:<22}{100 * right / len(pairs):6.1f}%   {100 * low:3.0f}% to {100 * high:3.0f}%"
        f"{kappa(pairs):9.2f}{opposite:12}"
    )


def main():
    parser = argparse.ArgumentParser(description="Compare ratings with a person's.")
    parser.add_argument("--data", type=Path, default=Path("data/news"))
    options = parser.parse_args()
    labels = alpaca.load(options.data / "labels.jsonl")
    ratings = {(r["id"], r["company"]): r for r in alpaca.load(options.data / "ratings.jsonl")}
    texts = {a["id"]: rating.text(a) for a in alpaca.load(options.data / "articles.jsonl")}
    both = [
        (row, ratings[row["id"], row["company"]])
        for row in labels
        if (row["id"], row["company"]) in ratings
    ]
    if not both:
        raise SystemExit("Nothing to compare. Run news_reader.label and news_reader.rate first.")
    print(f"{len(both)} articles rated by both, of {len(labels)} rated by a person\n")
    print("Good, bad or neutral   agrees   95% interval    kappa    opposite")
    person = [row["effect"] for row, _ in both]
    compare("Model", [(row["effect"], found["effect"]) for row, found in both])
    compare("Counting words", [(row["effect"], by_words(texts[row["id"]])) for row, _ in both])
    usual = collections.Counter(person).most_common(1)[0][0]
    compare(f"Always {usual}", [(effect, usual) for effect in person])

    second = {(r["id"], r["company"]): r for r in alpaca.load(options.data / "labels_again.jsonl")}
    repeated = [(r["effect"], second[key]["effect"]) for r in labels if (key := name(r)) in second]
    if repeated:
        compare(f"Person again ({len(repeated)})", repeated)

    print("\nPerson down, model across")
    print(f"{'':<10}" + "".join(f"{effect:>9}" for effect in rating.EFFECTS))
    table = collections.Counter((row["effect"], found["effect"]) for row, found in both)
    for effect in rating.EFFECTS:
        print(f"{effect:<10}" + "".join(f"{table[effect, e]:>9}" for e in rating.EFFECTS))
    same = [
        (row["importance"], found["importance"])
        for row, found in both
        if row["effect"] == found["effect"] != "neutral"
    ]
    if same:
        exact = sum(a == b for a, b in same)
        print(f"\nSame importance, where both say good or both say bad: {exact} of {len(same)}")


if __name__ == "__main__":
    main()
