#!/usr/bin/env python3
"""Tests the news reader on made-up articles. Needs no network and no key."""

import datetime
import io
import json
import sys
import tempfile
import unittest
import urllib.error
import urllib.parse
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from news_reader import alpaca  # noqa: E402


def article(number=1, symbols=("AAPL",), created="2026-05-01T10:00:00Z", updated=None, **more):
    times = {"created_at": created, "updated_at": updated or created}
    return {"id": number, "symbols": list(symbols), "headline": "h"} | times | more


class FakeAlpaca:
    """Answers with the given replies in turn. An int is an error of that number."""

    def __init__(self, *replies):
        self.replies = list(replies)
        self.asked = []

    def __call__(self, request, timeout):
        query = urllib.parse.urlsplit(request.full_url).query
        self.asked.append(dict(urllib.parse.parse_qsl(query)))
        reply = self.replies.pop(0)
        if isinstance(reply, int):
            raise urllib.error.HTTPError(request.full_url, reply, "error", {}, None)
        return io.BytesIO(json.dumps(reply).encode())


def client(fake):
    return alpaca.Alpaca("KEY", "SECRET", fake, lambda seconds: None)


DAY = datetime.date(2026, 5, 1)


class Download(unittest.TestCase):
    def test_follows_every_page(self):
        fake = FakeAlpaca(
            {"news": [article(1)], "next_page_token": "x"}, {"news": [article(2)]}
        )
        found = list(client(fake).articles(DAY, DAY))
        self.assertEqual([a["id"] for a in found], [1, 2])
        self.assertEqual([q.get("page_token") for q in fake.asked], [None, "x"])

    def test_asks_for_whole_days_and_both_alphabet_shares(self):
        fake = FakeAlpaca({"news": None})
        self.assertEqual(list(client(fake).articles(DAY, DAY)), [])
        self.assertEqual(fake.asked[0]["start"], "2026-05-01T00:00:00Z")
        self.assertEqual(fake.asked[0]["end"], "2026-05-01T23:59:59Z")
        self.assertLessEqual({"GOOG", "GOOGL"}, set(fake.asked[0]["symbols"].split(",")))

    def test_tries_again_when_busy(self):
        fake = FakeAlpaca(429, 503, {"news": [article()]})
        self.assertEqual(len(list(client(fake).articles(DAY, DAY))), 1)

    def test_gives_up_when_always_busy(self):
        with self.assertRaisesRegex(RuntimeError, "429"):
            client(FakeAlpaca(*[429] * 6)).page({})

    def test_a_refusal_is_explained_without_the_keys(self):
        for code, meaning in ((401, "keys are wrong"), (403, "may not read")):
            with self.assertRaisesRegex(RuntimeError, meaning) as caught:
                client(FakeAlpaca(code)).page({})
            self.assertNotRegex(str(caught.exception), "KEY|SECRET")


class Rows(unittest.TestCase):
    def test_counts_as_known_after_the_last_change(self):
        kept = alpaca.row(article(updated="2026-05-03T09:00:00Z"))
        self.assertEqual(kept["known_at"], "2026-05-03T09:00:00Z")
        self.assertEqual(kept["created_at"], "2026-05-01T10:00:00Z")

    def test_is_not_known_before_it_was_created(self):
        kept = alpaca.row(article(updated="2026-04-01T00:00:00Z"))
        self.assertEqual(kept["known_at"], "2026-05-01T10:00:00Z")

    def test_times_are_in_utc_and_need_a_zone(self):
        kept = alpaca.row(article(created="2026-05-01T20:30:00-04:00"))
        self.assertEqual(kept["known_at"], "2026-05-02T00:30:00Z")
        with self.assertRaises(ValueError):
            alpaca.row(article(created="2026-05-01T20:30:00"))

    def test_names_alphabet_once(self):
        kept = alpaca.row(article(symbols=("GOOG", "GOOGL", "TSLA")))
        self.assertEqual((kept["companies"], kept["other_symbols"]), (["GOOGL"], 1))

    def test_leaves_out_other_companies(self):
        self.assertIsNone(alpaca.row(article(symbols=("TSLA",))))
        self.assertIsNone(alpaca.row(article(symbols=())))

    def test_keeps_the_first_version(self):
        first = alpaca.row(article(1, headline="first"))
        later = alpaca.row(article(1, headline="later", updated="2026-06-01T00:00:00Z"))
        early = alpaca.row(article(2, created="2026-04-30T00:00:00Z"))
        merged = alpaca.merge([first], [later, early])
        self.assertEqual([r["headline"] for r in merged], ["h", "first"])

    def test_saving_and_loading(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "news" / "articles.jsonl"
            self.assertEqual(alpaca.load(path), [])
            rows = [alpaca.row(article(headline="“q”\u2028"))]
            alpaca.save(path, rows)
            self.assertEqual(alpaca.load(path), rows)


if __name__ == "__main__":
    unittest.main()
