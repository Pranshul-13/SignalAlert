#!/usr/bin/env python3
"""Tests the news reader on made-up articles. Needs no network and no key."""

import datetime
import io
import json
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from filing_reader import read  # noqa: E402
from news_reader import agree, alpaca, label, rate, rating  # noqa: E402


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


def stored(number=1, companies=("AAPL",), **more):
    texts = {"headline": "Apple wins a big order", "summary": "", "content": "It is  worth a lot."}
    known = {"known_at": "2026-05-01T10:00:00Z"}
    return {"id": str(number), "companies": list(companies)} | known | texts | more


def rated(effect="good", importance=2, quote="wins a big order"):
    return json.dumps({"quote": quote, "effect": effect, "importance": importance})


class FakeModel:
    def __init__(self, text, error_at=None):
        self.text = text
        self.error_at = error_at
        self.asked = []

    def settings(self):
        return {"model": "fake:1"}

    def ask(self, system, message, schema, max_tokens):
        self.asked.append((system, message, schema, max_tokens))
        if len(self.asked) == self.error_at:
            raise RuntimeError("expired key")
        return {"text": self.text, "stopped": "end", "input_tokens": 100, "output_tokens": 10}


class Rating(unittest.TestCase):
    def test_reads_a_reply(self):
        found = rating.parse("Sure:\n```json\n" + rated("Bad", 3) + "\n```")
        self.assertEqual((found["effect"], found["importance"]), ("bad", 3))

    def test_neutral_news_is_never_important(self):
        self.assertEqual(rating.parse(rated("neutral", 3))["importance"], 1)

    def test_rejects_anything_else(self):
        importances = (0, 4, True, "2", None)
        for text in (
            "", "good", "}{", "{}", "[1]", rated("great"), *(rated("good", i) for i in importances)
        ):  # fmt: skip
            with self.assertRaises(ValueError, msg=text):
                rating.parse(text)

    def test_person_and_model_get_the_same_definitions(self):
        self.assertIn(rating.DEFINITIONS, rating.SYSTEM)
        shown = []
        session = label.Session([(stored(), "AAPL")], Path("/nonexistent/x"))
        label.in_terminal(session, lambda _: "q", shown.append)
        self.assertIn(rating.DEFINITIONS, shown)
        self.assertTrue(any(rating.text(stored()) in part for part in shown))

    def test_every_company_has_a_name(self):
        self.assertEqual(set(rating.NAMES), set(alpaca.COMPANIES))


class Rate(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.directory = Path(folder.name)

    def asker(self, model, limit=100):
        return read.Asker(model, read.Budget(1, 1, limit), self.directory, rating, 400)

    def test_rates_each_company_and_checks_the_quote(self):
        model = FakeModel(rated(quote="Wins a BIG\norder"))
        asked = rate.questions([stored(1, ("AAPL", "MSFT")), stored(2, headline="Other")])
        rows, counts = rate.rate_all(self.asker(model), asked, 2)
        self.assertEqual([(r["id"], r["company"]) for r in rows],
                         [("1", "AAPL"), ("1", "MSFT"), ("2", "AAPL")])  # fmt: skip
        self.assertEqual([r["quote_found"] for r in rows], [True, True, False])
        self.assertEqual(counts["rated"], 3)
        self.assertNotIn("quote", rows[0])  # Ratings hold no words of a licensed article.
        self.assertEqual({a[0] for a in model.asked}, {rating.SYSTEM})
        self.assertEqual({a[3] for a in model.asked}, {400})

    def test_never_pays_twice(self):
        model = FakeModel(rated())
        for _ in range(2):
            rows, _ = rate.rate_all(self.asker(model), rate.questions([stored()]), 1)
        self.assertEqual((len(model.asked), len(rows)), (1, 1))

    def test_stops_at_the_limit(self):
        model = FakeModel(rated())
        asked = rate.questions([stored(n, content=str(n)) for n in range(50)])
        asker = self.asker(model, 0.002)
        _, counts = rate.rate_all(asker, asked, 1)
        self.assertGreater(counts["not asked"], 0)
        self.assertLessEqual(asker.budget.spent, 0.002)

    def test_an_error_stops_the_rest(self):
        model = FakeModel(rated(), error_at=2)
        asked = rate.questions([stored(n, content=str(n)) for n in range(200)])
        with self.assertRaisesRegex(RuntimeError, "expired key"):
            rate.rate_all(self.asker(model), asked, 1)
        self.assertLess(len(model.asked), 5)

    def test_an_unusable_reply_is_counted_and_left_out(self):
        rows, counts = rate.rate_all(self.asker(FakeModel("no")), rate.questions([stored()]), 1)
        self.assertEqual((rows, counts["not usable"]), ([], 1))


class Label(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name) / "labels.jsonl"
        self.questions = [(stored(n), "AAPL") for n in range(3)]

    def run_with(self, *answers):
        answers = list(answers)
        session = label.Session(self.questions, self.path)
        return label.in_terminal(session, lambda _: answers.pop(0), lambda _: None)

    def effects(self):
        return [(r["id"], r["effect"], r["importance"]) for r in alpaca.load(self.path)]

    def test_continues_where_it_stopped(self):
        self.assertFalse(self.run_with("G2", "q"))
        self.assertTrue(self.run_with("n", "b3"))
        self.assertEqual(self.effects(), [("0", "good", 2), ("1", "neutral", 1), ("2", "bad", 3)])

    def test_undo_and_mistyped_answers(self):
        self.assertTrue(self.run_with("u", "g", "g4", "?", "g1", "u", "b1", "n", "n"))
        self.assertEqual(self.effects()[0], ("0", "bad", 1))

    def test_the_page(self):
        running, address = label.server(label.Session(self.questions, self.path))
        threading.Thread(target=running.serve_forever, daemon=True).start()
        self.addCleanup(running.server_close)
        self.addCleanup(running.shutdown)
        self.assertTrue(address.startswith("http://127.0.0.1:"))
        direct = urllib.request.build_opener(urllib.request.ProxyHandler({}))

        def ask(path, given=None):
            data = None if given is None else json.dumps(given).encode()
            with direct.open(urllib.parse.urljoin(address, path), data) as response:
                return response.read().decode()

        self.assertIn("major: it could change", ask(""))
        state = json.loads(ask("state"))
        self.assertEqual((state["done"], state["total"], state["company"]), (0, 3, "Apple"))
        state = json.loads(ask("answer", {"answer": "g3", "id": "0"}))
        self.assertEqual((state["done"], state["id"]), (1, "1"))
        # A second click that arrives late must not answer the next article.
        self.assertEqual(json.loads(ask("answer", {"answer": "g3", "id": "0"}))["done"], 1)
        self.assertEqual(json.loads(ask("answer", {"answer": "u", "id": "1"}))["done"], 0)
        for path, given, code in (
            ("/state", None, 404),
            ("/", None, 404),
            ("/answer", {"answer": "g3", "id": "0"}, 404),
            ("answer", ["g3"], 400),
        ):
            with self.assertRaises(urllib.error.HTTPError) as caught:
                ask(path, given)
            self.assertEqual(caught.exception.code, code)
            caught.exception.close()
        for number in range(3):
            state = json.loads(ask("answer", {"answer": "n", "id": str(number)}))
        self.assertEqual(state, {"done": 3, "total": 3})
        self.assertEqual(len(self.effects()), 3)

    def test_the_sample_does_not_depend_on_the_order(self):
        articles = [stored(n) for n in range(500)]
        first = label.sample(articles)
        self.assertEqual(len(first), label.SAMPLE_SIZE)
        self.assertEqual(first, label.sample(articles[::-1]))
        # New articles must not replace all of the sample.
        more = label.sample(articles + [stored(n) for n in range(500, 550)])
        self.assertGreater(sum(q in first for q in more), 90)


class Agree(unittest.TestCase):
    def test_kappa(self):
        same = [("good", "good"), ("bad", "bad")]
        self.assertEqual(agree.kappa(same), 1)
        self.assertEqual(agree.kappa([("good", "good")]), 1)
        self.assertEqual(agree.kappa([("good", "good"), ("bad", "good")]), 0)
        self.assertEqual(agree.kappa([("good", "bad"), ("bad", "good")]), -1)
        # 7 of 10 agree, and chance alone gives 0.5 * 0.6 + 0.5 * 0.4 = 0.5.
        pairs = [("good", "good")] * 4 + [("good", "bad")] + [("bad", "good")] * 2
        self.assertAlmostEqual(agree.kappa(pairs + [("bad", "bad")] * 3), 0.4)

    def test_counting_words(self):
        self.assertEqual(agree.by_words("Profit beats, but one loss."), "good")
        self.assertEqual(agree.by_words("LAWSUIT"), "bad")
        self.assertEqual(agree.by_words("beat loss"), "neutral")


if __name__ == "__main__":
    unittest.main()
