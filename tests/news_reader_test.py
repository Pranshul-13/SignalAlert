#!/usr/bin/env python3
"""Tests the news reader on made-up articles. Needs no network and no key."""

import contextlib
import datetime
import io
import json
import random
import subprocess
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
from news_reader import (  # noqa: E402
    agree,
    alpaca,
    daily,
    label,
    prices,
    rate,
    rating,
    reaction,
    report,
    track,
)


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


def rated(effect="good", importance=2, quote="wins a big order", article=1):
    return {"article": article, "quote": quote, "effect": effect, "importance": importance}


def reply_with(*ratings):
    return json.dumps({"ratings": list(ratings)})


def rate_everything(message):
    """A reply that rates every article of a message."""
    return reply_with(*(rated(article=n + 1) for n in range(message.count("<article>"))))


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
        text = self.text(message) if callable(self.text) else self.text
        return {"text": text, "stopped": "end", "input_tokens": 100, "output_tokens": 10}


class Rating(unittest.TestCase):
    def test_reads_a_reply(self):
        text = "Sure:\n```json\n" + reply_with(rated("Bad", 3, article=2), rated()) + "\n```"
        first, second = rating.parse(text, 2)
        self.assertEqual((first["effect"], first["importance"]), ("good", 2))
        self.assertEqual((second["effect"], second["importance"]), ("bad", 3))

    def test_neutral_news_is_never_important(self):
        self.assertEqual(rating.parse(reply_with(rated("neutral", 3)), 1)[0]["importance"], 1)

    def test_an_unusable_rating_does_not_spoil_the_others(self):
        importances = (0, 4, True, "2", None)
        for bad in (1, {}, rated("great"), *(rated("good", i) for i in importances)):
            first, second = rating.parse(reply_with(bad, rated(article=2)), 2)
            self.assertIsNone(first, bad)
            self.assertIsNotNone(second, bad)

    def test_numbers_must_fit(self):
        self.assertEqual(rating.parse(reply_with(rated(), rated("bad")), 1), [None])
        for numbers in ((0, 2), ("1",), (True,), (None,)):
            text = reply_with(*(rated(article=number) for number in numbers))
            self.assertEqual(rating.parse(text, 1), [None], numbers)

    def test_rejects_a_reply_without_ratings(self):
        for text in ("", "good", "}{", "{}", '{"ratings": 1}'):
            with self.assertRaises(ValueError, msg=text):
                rating.parse(text, 1)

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
        model = FakeModel(
            reply_with(
                rated(quote="Wins a BIG\norder"),
                rated("bad", article=2),
                rated(quote="x", article=3),
            )
        )
        asked = rate.questions([stored(1, ("AAPL", "MSFT")), stored(2, headline="Other")])
        rows, counts = rate.rate_all(self.asker(model), asked, 2)
        self.assertEqual(
            [(r["id"], r["company"], r["effect"], r["quote_found"]) for r in rows],
            [("1", "AAPL", "good", True), ("1", "MSFT", "bad", True), ("2", "AAPL", "good", False)],
        )
        self.assertEqual((counts["rated"], len(model.asked)), (3, 1))
        self.assertNotIn("quote", rows[0])  # Ratings hold no words of a licensed article.
        self.assertEqual((model.asked[0][0], model.asked[0][3]), (rating.SYSTEM, 400))
        self.assertIn("Article 2. Company: Microsoft (MSFT)", model.asked[0][1])

    def test_every_rating_goes_to_its_own_article(self):
        def by_text(message):
            parts = message.split("Article ")[1:]
            effects = ["bad" if "loses" in part else "good" for part in parts]
            return reply_with(*(rated(e, article=n) for n, e in enumerate(effects, 1)))

        articles = [stored(n, headline="loses" if n % 3 else "wins") for n in range(65)]
        rows, _ = rate.rate_all(self.asker(FakeModel(by_text)), rate.questions(articles), 4)
        self.assertEqual({r["id"]: r["effect"] for r in rows},
                         {str(n): "bad" if n % 3 else "good" for n in range(65)})  # fmt: skip

    def test_asks_once_more_for_what_is_missing(self):
        asked = rate.questions([stored(n, content=str(n)) for n in range(30)])
        model = FakeModel(reply_with(rated()))
        rows, counts = rate.rate_all(self.asker(model), asked, 1)
        # 2 requests give 2 ratings, and 2 more for the other 28 give another 2.
        self.assertEqual((len(rows), counts["not usable"], len(model.asked)), (4, 26, 4))
        self.assertEqual(len({r["id"] for r in rows}), 4)

    def test_never_pays_twice(self):
        model = FakeModel(rate_everything)
        articles = [stored(n, content=str(n)) for n in range(40)]
        for number in (40, 45):
            articles += [stored(n, content=str(n)) for n in range(len(articles), number)]
            rows, _ = rate.rate_all(self.asker(model), rate.questions(articles), 1)
            self.assertEqual(len(rows), number)
        self.assertEqual(len(model.asked), 3)

    def test_stops_at_the_limit(self):
        model = FakeModel(rate_everything)
        asked = rate.questions([stored(n, content=str(n)) for n in range(500)])
        asker = self.asker(model, 0.004)
        rows, counts = rate.rate_all(asker, asked, 1)
        self.assertGreater(counts["not asked"], 0)
        self.assertEqual(counts["not asked"] + len(rows), 500)
        self.assertLessEqual(asker.budget.spent, 0.004)

    def test_an_error_stops_the_rest(self):
        model = FakeModel(rate_everything, error_at=2)
        asked = rate.questions([stored(n, content=str(n)) for n in range(2000)])
        with self.assertRaisesRegex(RuntimeError, "expired key"):
            rate.rate_all(self.asker(model), asked, 1)
        self.assertLess(len(model.asked), 5)

    def test_requests_are_spaced_out(self):
        now, starts = [100.0], []

        def sleep(seconds):
            now[0] += seconds
            starts.append(now[0])

        paced = rate.Paced(FakeModel("x"), 20, lambda: now[0], sleep)
        for _ in range(3):
            paced.ask("s", "m", {}, 1)
        now[0] += 60
        paced.ask("s", "m", {}, 1)
        self.assertEqual(starts, [100, 103, 106, 166])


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

    def test_repeats_some_in_another_order(self):
        questions = label.sample([stored(n) for n in range(500)])
        repeated = label.again(questions)
        self.assertEqual(len(repeated), label.AGAIN_SIZE)
        self.assertTrue(all(question in questions for question in repeated))
        self.assertNotEqual(repeated, questions[: label.AGAIN_SIZE])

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


class Prices(unittest.TestCase):
    def test_joins_pages(self):
        def bar(day, open_price, close):
            return {"t": f"2026-05-0{day}T04:00:00Z", "o": open_price, "c": close, "v": 1}

        fake = FakeAlpaca(
            {"bars": {"AAPL": [bar(1, 10, 11)]}, "next_page_token": "x"},
            {"bars": {"AAPL": [bar(4, 11, 12)], "SPY": [bar(1, 1, 2)]}},
        )
        found = prices.download(client(fake), DAY, DAY)
        self.assertEqual(found["AAPL"], {"2026-05-01": [10, 11], "2026-05-04": [11, 12]})
        self.assertEqual(found["SPY"], {"2026-05-01": [1, 2]})
        self.assertEqual((fake.asked[0]["adjustment"], fake.asked[1]["page_token"]), ("all", "x"))


class Reaction(unittest.TestCase):
    # Friday, Monday and Tuesday.
    DAYS = [datetime.date(2026, 5, 1), datetime.date(2026, 5, 4), datetime.date(2026, 5, 5)]

    def news(self, *times):
        rows = [
            {"id": "1", "company": "AAPL", "known_at": t, "effect": "bad", "importance": 3}
            for t in times
        ]
        found = reaction.news_by_day(rows, {"1": "a lawsuit"}, self.DAYS)
        return {part: dict(sums) for part, sums in found.items()}

    def test_news_counts_for_the_next_close(self):
        # New York is 4 hours behind UTC in May, so the market is open from 13:30 to 20:00.
        for known_at, index, early in (
            ("2026-05-01T13:29:59Z", 0, True),
            ("2026-05-01T13:30:00Z", 0, False),
            ("2026-05-01T19:59:59Z", 0, False),
            ("2026-05-01T20:00:00Z", 1, True),
            ("2026-05-03T12:00:00Z", 1, True),
        ):
            found = self.news(known_at)
            self.assertEqual(found["all"], {(index, "AAPL"): [-3, -1]}, known_at)
            self.assertEqual(bool(found["early"]), early, known_at)
        self.assertEqual(self.news("2026-05-05T20:00:00Z")["all"], {})

    def test_news_of_a_day_adds_up(self):
        found = self.news("2026-05-01T14:00:00Z", "2026-05-01T15:00:00Z")
        self.assertEqual(found["all"], {(0, "AAPL"): [-6, -2]})

    def test_moves(self):
        days = [DAY + datetime.timedelta(days=n) for n in range(8)]
        bars = {
            "AAPL": {d.isoformat(): [100 + n, 110 + n] for n, d in enumerate(days)},
            "SPY": {d.isoformat(): [100, 100] for d in days},
        }
        same = reaction.moves(bars, days, "same")
        self.assertNotIn((0, "AAPL"), same)
        self.assertAlmostEqual(same[1, "AAPL"], 111 / 110 - 1)
        self.assertAlmostEqual(reaction.moves(bars, days, "open")[0, "AAPL"], 0.1)
        after = reaction.moves(bars, days, "after")
        self.assertAlmostEqual(after[1, "AAPL"], 116 / 102 - 1)  # Day 2's open to day 6's close.
        self.assertEqual(sorted(after), [(0, "AAPL"), (1, "AAPL"), (2, "AAPL")])
        bars["SPY"] = {d.isoformat(): [100, 110] for d in days}
        self.assertAlmostEqual(reaction.moves(bars, days, "open")[0, "AAPL"], 0)

    def test_ranks(self):
        self.assertEqual(reaction.ranks([5, 1, 5, 9]), [1.5, 0, 1.5, 3])

    def test_finds_the_better_reader_and_no_other(self):
        generator = random.Random(3)
        news, move = {}, {}
        for day in range(160):
            for company in range(12):
                truth = generator.gauss(0, 1)
                move[day, company] = truth
                news[day, company] = [truth + generator.gauss(0, 2), generator.gauss(0, 1)]
        count, (model, words, difference) = reaction.compare(news, move)
        self.assertEqual(count, 160 * 12)
        # 1 / sqrt(5) for values, and slightly less for ranks.
        self.assertAlmostEqual(model[0], 0.43, delta=0.05)
        self.assertAlmostEqual(difference[0], model[0] - words[0])
        self.assertGreater(difference[1][0], 0)
        self.assertTrue(words[1][0] < 0 < words[1][1])


class Report(unittest.TestCase):
    UNTIL = datetime.datetime(2026, 5, 20, 12, tzinfo=datetime.timezone.utc)

    def news(self, *rows):
        ratings = [
            {"id": str(n), "company": "AAPL", "effect": e, "importance": i, "known_at": t}
            for n, (e, i, t) in enumerate(rows)
        ]
        articles = [{"id": str(n), "headline": f"Item {n}"} for n in range(len(rows))]
        return report.recent_news(ratings, articles, self.UNTIL)["AAPL"]

    def test_score(self):
        self.assertEqual(report.news_score(0, 0), 50)
        self.assertEqual(report.news_score(3, 0), 75)
        self.assertEqual(report.news_score(0, 3), 25)
        self.assertEqual(report.news_score(7, 7), 50)

    def test_only_recent_news_that_was_known(self):
        found = self.news(
            ("good", 1, "2026-05-06T12:00:00Z"),
            ("good", 1, "2026-05-06T12:00:01Z"),
            ("bad", 3, "2026-05-20T12:00:00Z"),
            ("bad", 3, "2026-05-20T12:00:01Z"),
            ("neutral", 1, "2026-05-10T12:00:00Z"),
        )
        self.assertEqual(dict(found["count"]), {"good": 1, "bad": 1, "neutral": 1})
        self.assertAlmostEqual(found["score"], 50 + 50 * (1 - 3) / 7)
        self.assertEqual([row["headline"] for row in found["shown"]], ["Item 2", "Item 1"])

    def test_shows_the_most_important_and_then_the_newest(self):
        days = ((1, 18), (2, 10), (2, 12), (3, 8), (1, 19))
        found = self.news(*(("good", i, f"2026-05-{day:02}T00:00:00Z") for i, day in days))
        self.assertEqual([r["headline"] for r in found["shown"]], ["Item 3", "Item 2", "Item 1"])

    def stories(self, *rows):
        """What is left of (effect, importance, day, headline) rows."""
        ratings = [
            {"id": str(n), "company": "AAPL", "effect": e, "importance": i,
             "known_at": f"2026-05-{day:02}T00:00:00Z"}
            for n, (e, i, day, _) in enumerate(rows)
        ]  # fmt: skip
        articles = [{"id": str(n), "headline": row[3]} for n, row in enumerate(rows)]
        found = report.recent_news(ratings, articles, self.UNTIL)["AAPL"]
        return sum(found["count"].values()), [row["headline"] for row in found["shown"]]

    def test_a_story_counts_once(self):
        first = "Apple wins large order from airline"
        second = "Apple Wins A Large Order From Major Airline"
        count, shown = self.stories(("good", 1, 10, first), ("good", 2, 9, second))
        self.assertEqual((count, shown), (1, [second]))  # The more important one stays.
        count, shown = self.stories(("neutral", 1, 10, first), ("neutral", 1, 10, first))
        self.assertEqual((count, shown), (1, []))

    def test_different_news_stays(self):
        order = "Apple wins large order from airline"
        for other in (
            ("bad", 1, 10, "Apple loses large order from airline"),  # Rated the other way.
            ("good", 1, 14, order + " again"),  # Days later.
            ("good", 1, 10, "Apple opens new store in Madrid"),
        ):
            self.assertEqual(self.stories(("good", 1, 10, order), other)[0], 2, other)
        targets = [("UBS", 250), ("Citi", 260)]
        rows = (("good", 1, 10, f"{bank} raises Apple price target to ${n}") for bank, n in targets)
        self.assertEqual(self.stories(*rows)[0], 2)

    def test_the_same_headline_counts_once_however_it_was_rated(self):
        text = "Apple changes its plans"
        count, shown = self.stories(("good", 1, 10, text), ("bad", 2, 10, text))
        self.assertEqual((count, shown), (1, [text]))

    def test_the_page(self):
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            (folder / "market").mkdir()
            (folder / "market" / "tickers.csv").write_text(
                "security_id,ticker,from,to\n1,OLD,2020-01-01,2021-01-01\n1,AAPL,2021-01-01,\n"
                "2,MSFT,2020-01-01,\n"
            )
            (folder / "market" / "calendar.csv").write_text("date\n2026-05-18\n2026-05-19\n")
            (folder / "ranking.csv").write_text(
                "security_id,score,fundamentals,momentum,valuation,risk\n"
                "1,40.4,1,2,3,4\n2,80.6,5,6,7,8\n"
            )
            ranked, last_day = report.read_ranking(folder)
        self.assertEqual([row["ticker"] for row in ranked], ["MSFT", "AAPL"])
        self.assertEqual(last_day, "2026-05-19")
        rows = [{"id": "1", "company": "AAPL", "effect": "good", "importance": 2,
                 "known_at": "2026-05-19T00:00:00Z"}]  # fmt: skip
        news = report.recent_news(rows, [{"id": "1", "headline": "<script>x COMPANY"}], self.UNTIL)
        text = report.page(ranked, last_day, news, self.UNTIL)
        self.assertLess(text.index("Microsoft"), text.index("Apple"))
        self.assertIn("&lt;script&gt;x", text)
        self.assertNotIn("<script", text)
        self.assertIn("Good, notable", text)
        self.assertIn("No clear news", text)
        self.assertIn("2026-05-19", text)
        self.assertIn("Not ranked", text)
        self.assertNotRegex(text, "ROWS|LEFT_OUT|NEWS_|PRICE_DAY|COMPANIES")
        news["AAPL"]["shown"][0]["headline"] = "COMPANIES and LEFT_OUT"
        text = report.page(ranked, last_day, news, self.UNTIL)
        self.assertIn("COMPANIES and LEFT_OUT", text)


class FakeSource:
    def __init__(self, *articles):
        self.found = list(articles)
        self.asked = []

    def articles(self, start, end):
        self.asked.append((start, end))
        return self.found


class FakeRater:
    """Calls every article good."""

    def __init__(self):
        self.messages = []

    def settings(self):
        return {"model": "made-up"}

    def ask(self, system, message, schema, max_tokens):
        self.messages.append(message)
        count = message.count("Article ")
        ratings = [
            {"article": n, "quote": "h", "effect": "good", "importance": 2}
            for n in range(1, count + 1)
        ]
        text = json.dumps({"ratings": ratings})
        return {"text": text, "stopped": "end_turn", "input_tokens": 1, "output_tokens": 1}


class FakePrograms:
    """Stands in for the download of the tables and for the engine."""

    def __init__(self, fail_download=False):
        self.fail_download = fail_download

    def __call__(self, command, check, stdout=None):
        if command[1].endswith("fetch_sharadar.py"):
            (Path(command[2]) / "stocks.csv").write_text("new", "utf-8")
            if self.fail_download:
                raise subprocess.CalledProcessError(1, command)
            return
        rank = Path(command[-1])
        (rank / "market").mkdir(parents=True, exist_ok=True)
        (rank / "market" / "tickers.csv").write_text(
            "security_id,ticker,to\n1,AAPL,\n", "utf-8"
        )
        (rank / "market" / "calendar.csv").write_text("date\n2026-05-01\n", "utf-8")
        (rank / "ranking.csv").write_text(
            "security_id,score," + ",".join(report.GROUPS) + "\n1,60,1,2,3,4\n", "utf-8"
        )


NOW = datetime.datetime(2026, 5, 2, 12, tzinfo=datetime.timezone.utc)


class Daily(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.options = daily.arguments(["--engine", "signalforge"])
        self.model = FakeRater()

    def update(self, source, programs=None, options=None):
        with contextlib.redirect_stdout(io.StringIO()):
            daily.update(
                options or self.options,
                self.root,
                source,
                lambda _: self.model,
                programs or FakePrograms(),
                NOW,
            )
        return (self.root / "out" / "report.html").read_text("utf-8")

    def test_asks_only_about_recent_articles_without_a_rating(self):
        study = self.root / "data" / "news" / "ratings.jsonl"
        row = {"id": "1", "company": "AAPL", "known_at": "2026-05-01T10:00:00Z"}
        alpaca.save(study, [row | {"effect": "bad", "importance": 1, "quote_found": True}])
        source = FakeSource(
            article(1), article(2), article(3, created="2026-03-01T10:00:00Z")
        )
        self.update(source)
        self.assertEqual(len(self.model.messages), 1)
        self.assertEqual(self.model.messages[0].count("Article "), 1)
        self.update(source)
        self.assertEqual(len(self.model.messages), 1)  # Nothing is paid for twice.
        self.assertEqual(len(alpaca.load(study)), 1)  # The study's ratings stay as they were.

    def test_asks_for_the_days_of_the_page_and_then_only_the_last_ones(self):
        source = FakeSource(article(1))
        self.update(source)
        self.update(source)
        self.assertEqual(source.asked[0], (datetime.date(2026, 4, 17), NOW.date()))
        self.assertEqual(source.asked[1], (datetime.date(2026, 4, 28), NOW.date()))

    def test_keeps_the_first_record_of_a_day(self):
        self.update(FakeSource(article(1)))
        kept = self.root / "out" / "history" / "2026-05-01" / "report.html"
        first = kept.read_text("utf-8")
        page = self.update(FakeSource(article(1), article(2, headline="another")))
        self.assertNotEqual(page, first)
        self.assertEqual(kept.read_text("utf-8"), first)

    def test_without_rating_says_so_and_records_nothing(self):
        options = daily.arguments(["--engine", "signalforge", "--no-rating"])
        page = self.update(FakeSource(article(1)), options=options)
        self.assertIn("1 recent articles are not rated yet", page)
        self.assertEqual(self.model.messages, [])
        self.assertFalse((self.root / "out" / "history").exists())

    def test_a_failed_download_keeps_the_old_tables(self):
        old = self.root / "data" / "sharadar" / "stocks.csv"
        old.parent.mkdir(parents=True)
        old.write_text("old", "utf-8")
        with self.assertRaises(subprocess.CalledProcessError):
            self.update(FakeSource(article(1)), FakePrograms(fail_download=True))
        self.assertEqual(old.read_text("utf-8"), "old")


class Track(unittest.TestCase):
    # Friday, then a week without a holiday. New York is 4 hours behind UTC in May.
    DAYS = ["2026-05-01", "2026-05-04", "2026-05-05", "2026-05-06", "2026-05-07", "2026-05-08"]

    @staticmethod
    def record(prices_until, recorded_at, scores=None):
        return track.Record(prices_until, alpaca.moment(recorded_at), scores or {"1": 50.0})

    def market(self, bars, actions=None):
        return track.Market(self.DAYS, bars, actions or {})

    def test_counts_from_the_first_open_after_it_was_saved(self):
        for recorded_at, start in (
            ("2026-05-01T21:00:00Z", 1),
            ("2026-05-04T13:29:59Z", 1),
            ("2026-05-04T13:30:00Z", 2),  # Saved at the open, so that price can't count.
            ("2026-05-05T20:00:00Z", 3),
            ("2026-05-08T21:00:00Z", 6),
        ):
            record = self.record("2026-05-01", recorded_at)
            self.assertEqual(track.starts([record], self.DAYS), [(record, start)], recorded_at)

    def test_only_the_last_record_before_an_open_counts(self):
        first = self.record("2026-04-30", "2026-05-02T12:00:00Z")
        second = self.record("2026-05-01", "2026-05-03T12:00:00Z")
        days = ["2026-04-30", *self.DAYS]
        self.assertEqual(track.starts([first, second], days), [(second, 2)])

    def test_rejects_records_that_do_not_fit_the_calendar(self):
        with self.assertRaisesRegex(ValueError, "don't cover"):
            track.starts([self.record("2026-04-30", "2026-05-01T00:00:00Z")], self.DAYS)
        with self.assertRaisesRegex(ValueError, "before that day"):
            track.starts([self.record("2026-05-05", "2026-05-04T12:00:00Z")], self.DAYS)

    def returned(self, bars, *actions, first="2026-05-04", last="2026-05-06"):
        market = self.market({"1": bars}, {"1": list(actions)})
        return track.return_after(market, "1", first, last)

    def test_the_return_runs_from_open_to_close(self):
        bars = {day: (100.0 + n, 200.0 + n) for n, day in enumerate(self.DAYS)}
        self.assertAlmostEqual(self.returned(bars), 203 / 101 - 1)
        self.assertAlmostEqual(self.returned(bars, last="2026-05-04"), 201 / 101 - 1)

    def test_the_return_includes_corporate_actions(self):
        bars = {"2026-05-04": (100.0, 100.0), "2026-05-06": (50.0, 55.0)}
        split = ("2026-05-05", "split", 2.0)
        self.assertAlmostEqual(self.returned(bars, split), 0.10)
        # The dividend comes after the split, so it is paid on two shares.
        self.assertAlmostEqual(
            self.returned(bars, split, ("2026-05-06", "cash_dividend", 1.0)), 0.12
        )
        # The price of the first open is already without that day's split or dividend.
        self.assertAlmostEqual(self.returned(bars, ("2026-05-04", "split", 2.0)), -0.45)
        self.assertAlmostEqual(self.returned(bars, ("2026-05-07", "split", 2.0)), -0.45)

    def test_a_delisting_counts(self):
        bars = {"2026-05-01": (100.0, 100.0), "2026-05-04": (100.0, 100.0)}
        self.assertEqual(self.returned(bars, ("2026-05-05", "bankruptcy", 0.0)), -1)
        merger = ("2026-05-05", "cash_merger", 130.0)
        self.assertAlmostEqual(self.returned(bars, merger), 0.3)
        del bars["2026-05-04"]  # It never traded again, so it starts at its last close.
        self.assertAlmostEqual(self.returned(bars, merger), 0.3)

    def test_a_company_without_prices_is_not_dropped_silently(self):
        for bars in ({}, {"1": {"2026-05-06": (1.0, 1.0)}}):
            with self.assertRaisesRegex(ValueError, "no prices"):
                track.return_after(self.market(bars), "1", "2026-05-04", "2026-05-05")

    def test_rank_correlation(self):
        self.assertAlmostEqual(track.rank_correlation([1, 2, 3], [1, 10, 100]), 1)
        self.assertAlmostEqual(track.rank_correlation([1, 2, 3], [3, 2, 1]), -1)
        self.assertEqual(track.rank_correlation([1, 2, 3], [5, 5, 5]), 0)

    def test_judges_a_ranking(self):
        # Security n returns n percent, and a higher number has a higher score.
        bars = {
            str(n): {day: (100.0, 100.0 + n) for day in self.DAYS} for n in range(1, 13)
        }
        scores = {str(n): float(n) for n in range(1, 13)}
        records = [
            self.record("2026-05-01", "2026-05-02T00:00:00Z", scores),
            self.record("2026-05-06", "2026-05-07T00:00:00Z", {s: -v for s, v in scores.items()}),
            self.record("2026-05-08", "2026-05-09T00:00:00Z", scores),  # Not traded yet.
        ]
        first, second = track.judge(records, self.market(bars), 3)
        self.assertEqual((first.start, first.days, second.start, second.days), (1, 3, 4, 2))
        self.assertAlmostEqual(first.correlation, 1)
        self.assertAlmostEqual(first.excess, 0.075 - 0.065)  # 3 to 12 against 1 to 12.
        self.assertAlmostEqual(second.correlation, -1)
        self.assertAlmostEqual(second.excess, 0.055 - 0.065)

    @staticmethod
    def results(*starts, days=5):
        return [track.Result(None, s, days, 0.1 + s % 2 / 10, 0.01) for s in starts]

    def test_separate_periods_do_not_overlap(self):
        chosen = track.separate(self.results(3, 4, 7, 8, 12, 14), 5)
        self.assertEqual([result.start for result in chosen], [3, 8, 14])
        self.assertEqual(track.separate(self.results(3, days=4), 5), [])

    def test_no_t_statistic_from_few_periods(self):
        few, enough = (range(0, 5 * count, 5) for count in (11, 12))
        self.assertNotIn("t-statistic", "".join(track.summary(self.results(*few), 5)))
        self.assertIn("t-statistic", "".join(track.summary(self.results(*enough), 5)))
        self.assertAlmostEqual(track.t_statistic([1, 2, 3]), 2 * 3**0.5)

    def test_reads_what_the_daily_command_kept(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            rank = root / "rank"
            FakePrograms()(["engine", "rank", str(rank)], check=True)
            (rank / "market" / "bars.csv").write_text(
                "security_id,date,open,close\n1,2026-05-01,10,11\n1,2026-05-04,10,12\n", "utf-8"
            )
            (rank / "market" / "actions.csv").write_text(
                "security_id,type,effective,value\n1,cash_dividend,2026-05-04,1\n", "utf-8"
            )
            daily.record(root / "history", rank, "", "2026-05-01", NOW, NOW)
            (root / "history" / "tmpunfinished").mkdir()
            records = track.read_records(root / "history")
            kept = self.record("2026-05-01", "2026-05-02T12:00:00Z", {"1": 60.0})
            self.assertEqual(records, [kept])
            text = track.describe(records, track.read_market(rank / "market"))
            self.assertIn("counts from the next open", text)
            (rank / "market" / "calendar.csv").write_text("date\n2026-05-01\n2026-05-04\n", "utf-8")
            text = track.describe(records, track.read_market(rank / "market"))
        self.assertIn("2026-05-04   1 of 21", text)
        self.assertIn("Too early to say anything: 0 of at least 12", text)
        self.assertNotIn("AAPL", text)


if __name__ == "__main__":
    unittest.main()
