"""Lets a person rate a sample of the articles, to measure a model against.

Usage: python3 -m news_reader.label

It never shows what a model said, because that would influence the person. Every answer is saved at
once in data/news/labels.jsonl, so it can be continued later.
"""

import argparse
import hashlib
import sys
from pathlib import Path

from news_reader import alpaca, rating

SAMPLE_SIZE = 120
ANSWERS = {"n": ("neutral", 1)} | {
    letter + str(importance): (effect, importance)
    for letter, effect in (("g", "good"), ("b", "bad"))
    for importance in (1, 2, 3)
}
HELP = "g1 g2 g3 = good, b1 b2 b3 = bad, n = neutral, u = undo, ? = definitions, q = stop"


def sample(articles, size=SAMPLE_SIZE):
    """The same articles every time, chosen by a hash of their id, so nobody picks them."""
    questions = [(article, company) for article in articles for company in article["companies"]]

    def key(question):
        return hashlib.sha256(f"label {question[0]['id']} {question[1]}".encode()).hexdigest()

    return sorted(questions, key=key)[:size]


def label(questions, path, ask=input, show=print):
    """Asks for every question that has no answer yet. Returns whether all are answered."""
    rows = alpaca.load(path)
    show(rating.DEFINITIONS)
    while True:
        answered = {(row["id"], row["company"]) for row in rows}
        left = [q for q in questions if (q[0]["id"], q[1]) not in answered]
        if not left:
            return True
        article, company = left[0]
        show(f"\n{'=' * 80}\n{len(questions) - len(left) + 1} of {len(questions)}")
        show(f"{rating.NAMES[company]} ({company})\n\n{rating.text(article)}\n\n{HELP}")
        while True:
            answer = ask("> ").strip().lower()
            if answer == "q":
                return False
            if answer == "?":
                show(rating.DEFINITIONS)
            elif answer == "u" and rows:
                rows.pop()
                break
            elif answer in ANSWERS:
                effect, importance = ANSWERS[answer]
                found = {"effect": effect, "importance": importance}
                rows.append({"id": article["id"], "company": company} | found)
                break
            else:
                show(HELP)
        alpaca.save(path, rows)


def main():
    parser = argparse.ArgumentParser(description="Rate a sample of the news yourself.")
    parser.add_argument("--data", type=Path, default=Path("data/news"))
    options = parser.parse_args()
    # The Windows console may not have every character of an article.
    sys.stdout.reconfigure(errors="replace")
    questions = sample(alpaca.load(options.data / "articles.jsonl"))
    if not questions:
        raise SystemExit("There are no articles. Run news_reader.alpaca first.")
    try:
        finished = label(questions, options.data / "labels.jsonl")
    except (EOFError, KeyboardInterrupt):
        finished = False
    print("\nAll done, thank you." if finished else "\nSaved. The same command continues.")


if __name__ == "__main__":
    main()
