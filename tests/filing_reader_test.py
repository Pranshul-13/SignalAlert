#!/usr/bin/env python3
"""Tests of the filing reader's measurements, on made-up filings and without a network."""

import io
import json
import sys
import tempfile
import unittest
import urllib.error
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from filing_reader import baseline, build, edgar, numbers, score  # noqa: E402
from filing_reader.truth import COMPANIES, Filings, accepted_values  # noqa: E402

RELEASE = """<html><head><title>hidden 9,999</title></head><body>
<p>Example Corp. reported revenue of $12.35 billion, up 7% from 2024, and a net loss.</p>
<div>(In millions, except per share amounts)</div>
<table>
<tr><td>&nbsp;</td><td colspan="2">Three Months Ended<br>June 30,</td></tr>
<tr><td>Total revenues</td><td></td><td>$</td><td>12,345</td><td></td><td>$</td><td>11,538</td></tr>
<tr><td>Net loss</td><td></td><td>$ (</td><td>1,234</td><td>)</td><td>$ (</td><td>987</td><td>)</td></tr>
<tr><td>Diluted</td><td>$ (</td><td>1.52</td><td>)</td><td>$ (</td><td>1.21</td><td>)</td></tr>
<tr><td>Total assets</td><td>$</td><td><p>45,678</p></td><td>$</td><td>44,000</td></tr>
</table></body></html>"""
LAYOUT_LINES = ["Results", "Sales", "rose.", "Sales | $5", "The", "end"]


def item(value, filed, end, start=None):
    fact = {"val": value, "filed": filed, "end": end}
    return {**fact, "start": start} if start else fact


def company_facts():
    def dollars(*facts):
        return {"units": {"USD": list(facts)}}

    q2, q3 = "2025-07-30", "2025-10-30"
    return {
        "entityName": "Example Corp.",
        "facts": {
            "us-gaap": {
                "Revenues": dollars(
                    item(12_345e6, q2, "2025-06-30", "2025-04-01"),
                    item(24_000e6, q2, "2025-06-30", "2025-01-01"),
                    item(37_000e6, q3, "2025-09-30", "2025-01-01"),
                    item(50_000e6, "2026-02-20", "2025-12-31", "2025-01-01"),
                ),
                "RevenuesNetOfInterestExpense": dollars(
                    item(11_000e6, q2, "2025-06-30", "2025-04-01")
                ),
                "NetIncomeLoss": dollars(item(-1_234e6, q2, "2025-06-30", "2025-04-01")),
                "EarningsPerShareDiluted": dollars(
                    item(-1.52, q2, "2025-06-30", "2025-04-01"),
                    item(4.0, "2026-02-20", "2025-12-31", "2025-01-01"),
                ),
                "NetCashProvidedByUsedInOperatingActivities": dollars(
                    item(700e6, q2, "2025-06-30", "2025-04-01"),
                    item(2_000e6, q2, "2025-06-30", "2025-01-01"),
                ),
                "Assets": dollars(item(45_678e6, q2, "2025-06-30")),
            }
        },
    }


def filing_table(*rows):
    names = ("accessionNumber", "form", "filingDate", "reportDate", "items")
    return {name: [row[i] for row in rows] for i, name in enumerate(names)}


def index_page(*documents):
    rows = "".join(
        f'<tr class="x">\n<td scope="row">1</td><td>Some text</td>'
        f'<td scope="row"><a href="/Archives/edgar/data/7/1/{name}">{name}</a></td>'
        f'<td scope="row">{kind}</td><td>12345</td></tr>\n'
        for name, kind in documents
    )
    return f"<table><tr><th>Seq</th><th>Type</th></tr>{rows}</table>"


class FakeEdgar:
    """Answers like edgar.Client, for one company with number 7."""

    def __init__(self):
        recent = filing_table(
            ("0-26-1", "10-K", "2026-02-20", "2025-12-31", ""),
            ("0-26-0", "8-K", "2026-02-01", "2026-02-01", "2.02,9.01"),
        )
        older = filing_table(
            ("0-25-7", "8-K", "2025-08-05", "2025-08-05", "2.02"),  # After the report.
            ("0-25-6", "10-Q", "2025-10-30", "2025-09-30", ""),
            ("0-25-5", "8-K", "2025-10-28", "2025-10-28", "5.02"),
            ("0-25-4", "10-Q", "2025-07-30", "2025-06-30", ""),
            ("0-25-3", "8-K", "2025-07-29", "2025-07-29", "2.02,9.01"),
            ("0-25-2", "8-K", "2025-07-10", "2025-07-10", "2.02"),
            ("0-25-1", "8-K", "2025-05-01", "2025-04-30", "2.02,9.01"),
        )
        pages = [
            {"name": "older.json", "filingTo": "2025-12-01"},
            {"name": "too-old.json", "filingTo": "2020-01-01"},
        ]
        archive = f"{edgar.ARCHIVE}/7"
        self.files = {
            f"{edgar.DATA}/submissions/CIK0000000007.json": json.dumps(
                {"filings": {"recent": recent, "files": pages}}
            ),
            f"{edgar.DATA}/submissions/older.json": json.dumps(older),
            f"{edgar.DATA}/api/xbrl/companyfacts/CIK0000000007.json": json.dumps(company_facts()),
            f"{archive}/0253/0-25-3-index.htm": index_page(
                ("cover.htm", "8-K"), ("slides.htm", "EX-99.2"), ("release.htm", "EX-99.1")
            ),
            f"{archive}/0253/release.htm": RELEASE,
            f"{archive}/0260/0-26-0-index.htm": index_page(("cover.htm", "8-K")),
        }

    def get(self, url):
        return self.files[url].encode()

    def get_json(self, url):
        return json.loads(self.files[url])


class Text(unittest.TestCase):
    def test_table_rows_become_lines(self):
        lines = edgar.to_text(RELEASE).splitlines()
        self.assertIn("Total revenues | $12,345 | $11,538", lines)
        self.assertIn("Net loss | $ (1,234) | $ (987)", lines)
        self.assertIn("Total assets | $45,678 | $44,000", lines)
        self.assertIn("June 30,", lines)
        self.assertNotIn("9,999", "".join(lines))

    def test_nested_tables_and_plain_text(self):
        page = "<div>Results</div><div>Sales<br>rose.</div>"
        table = "<table><tr><td><p>Sales</p></td><td>$</td><td><p>5</p></td></tr></table>"
        layout = f"<table><tr><td>{page}{table}<p>The</p><p>end</p></td></tr></table>"
        self.assertEqual(edgar.to_text(layout).splitlines(), LAYOUT_LINES)
        self.assertEqual(edgar.to_text(page + table + "<p>The</p><p>end</p>").splitlines(), LAYOUT_LINES)
        wrapped = f"<DOCUMENT>\n<TYPE>EX-99.1\n<TEXT>\n{layout}\n</TEXT>\n</DOCUMENT>"
        self.assertEqual(edgar.to_text(wrapped).splitlines(), LAYOUT_LINES)
        self.assertEqual(edgar.to_text("Sales  5\n\nR&amp;D 6"), "Sales  5\nR&D 6")
        self.assertEqual(edgar.to_text("<p>Assets ........ 1,234 ...</p>"), "Assets 1,234 ...")


class Pairing(unittest.TestCase):
    def test_uses_the_last_release_before_each_report(self):
        filings = edgar.list_filings(FakeEdgar(), 7, "2025-01-01")
        self.assertEqual(len(filings), 9)
        pairs = [
            (a["accessionNumber"], b["accessionNumber"]) for a, b in edgar.pair_releases(filings)
        ]
        # The third quarter has no release, and the one of May 1 belongs to a report before these.
        self.assertEqual(pairs, [("0-25-3", "0-25-4"), ("0-26-0", "0-26-1")])


class Truth(unittest.TestCase):
    def setUp(self):
        self.facts = Filings(company_facts())

    def test_reads_the_right_period(self):
        def values(field):
            return accepted_values(self.facts, field, "2025-07-30", "2025-06-30")

        self.assertEqual(values("revenue"), [12_345e6, 11_000e6])
        self.assertEqual(values("net_income"), [-1_234e6])
        self.assertEqual(values("diluted_eps"), [-1.52])
        self.assertEqual(values("operating_cash_flow"), [2_000e6])
        self.assertEqual(values("total_assets"), [45_678e6])
        self.assertEqual(values("cash"), [])

    def test_fourth_quarter(self):
        def values(field):
            return accepted_values(self.facts, field, "2026-02-20", "2025-12-31")

        self.assertEqual(values("revenue"), [13_000e6])
        self.assertEqual(values("diluted_eps"), [], "a year's earnings are not a quarter's")


class Numbers(unittest.TestCase):
    def test_finds_values_at_any_scale(self):
        self.assertTrue(numbers.is_stated("Sales | 1,234", 1_234e6))
        self.assertTrue(numbers.is_stated("Sales | 1,234.5", 1_234.5e6))
        self.assertTrue(numbers.is_stated("Sales | 1,234,499", 1_234_499_321))
        self.assertTrue(numbers.is_stated("Loss | (1,234)", -1_234e6))
        self.assertTrue(numbers.is_stated("Diluted | 1.5 | 1.52", 1.52, per_share=True))
        self.assertFalse(numbers.is_stated("Sales | 1,235", 1_234e6))
        self.assertFalse(numbers.is_stated("Sales | 11,234 | 1,234,000,0", 1_234e6))
        self.assertFalse(numbers.is_stated("Model X1,234", 1_234e6), "part of a name")
        self.assertFalse(numbers.is_stated("about $1.23 billion", 1_234e6), "too coarse")
        self.assertFalse(numbers.is_stated("up 12%", 12e6), "found by chance too often")
        self.assertFalse(numbers.is_stated("Diluted | 1.5", 1.5, per_share=True))

    def test_finds_figures_that_differ_by_rounding(self):
        self.assertEqual(numbers.nearest("Revenue | 17,553 | 17,381", 17_554e6, 2), 17_553e6)
        self.assertEqual(numbers.nearest("Net loss | (2,915)", -2_914e6, 2), -2_915e6)
        self.assertIsNone(numbers.nearest("Revenue | 17,551", 17_554e6, 2))
        self.assertIsNone(numbers.nearest("Page 115", 114e6, 2), "found by chance too often")

    def test_replaces_every_form_and_nothing_else(self):
        text = "revenue of $12.35 billion, 12,345 or 12,345,000 but not 112,345 or 12,344 (1.52)"
        changes = [(12_345e6, 13_000e6, False), (-1.52, -1.61, True)]
        self.assertEqual(
            numbers.replace(text, changes),
            "revenue of $13.00 billion, 13,000 or 13,000,000 but not 112,345 or 12,344 (1.61)",
        )


class Build(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.out = Path(self.directory.name)
        self.cases, self.counts = build.build(FakeEdgar(), {"EX": 7}, "2025-01-01", self.out)

    def read(self, variant, case_id="EX-2025-06-30"):
        return (self.out / variant / f"{case_id}.txt").read_text(encoding="utf-8")

    def test_makes_a_case(self):
        self.assertEqual([c["id"] for c in self.cases], ["EX-2025-06-30"])
        self.assertEqual(self.counts["no press release attached"], 1)
        fields = self.cases[0]["fields"]
        self.assertNotIn("cash", fields)
        self.assertFalse(fields["operating_cash_flow"]["stated"])
        stated = {name for name, field in fields.items() if field["stated"]}
        self.assertEqual(stated, {"revenue", "net_income", "diluted_eps", "total_assets"})

    def test_altered_release_states_only_the_new_values(self):
        text = self.read("altered")
        for name, field in self.cases[0]["fields"].items():
            if not field["stated"]:
                continue
            per_share = name == "diluted_eps"
            old, new = field["accepted"][0], field["altered"][0]
            self.assertFalse(numbers.is_stated(text, old, per_share), name)
            self.assertTrue(numbers.is_stated(text, new, per_share), name)
            self.assertTrue(0.025 < abs(new / old - 1) < 0.095, name)
        self.assertNotIn("12.35 billion", text)
        self.assertIn("$11,538", text, "last year's figures stay")

    def test_is_repeatable(self):
        first = (self.out / "cases.jsonl").read_bytes(), self.read("altered")
        build.build(FakeEdgar(), {"EX": 7}, "2025-01-01", self.out)
        self.assertEqual(first, ((self.out / "cases.jsonl").read_bytes(), self.read("altered")))

    def test_holds_out_whole_companies(self):
        splits = [build.split_of(ticker, COMPANIES) for ticker in COMPANIES]
        self.assertEqual((splits.count("dev"), splits.count("test")), (10, 20))

    def test_baseline_reads_both_variants(self):
        for variant, key in (("original", "accepted"), ("altered", "altered")):
            answers = baseline.read(self.read(variant))
            for name, field in self.cases[0]["fields"].items():
                if field["stated"]:
                    self.assertAlmostEqual(answers[name]["value"], field[key][0], 2, name)


class FourthQuarter(unittest.TestCase):
    def test_uses_the_figure_in_the_release(self):
        report = {"filingDate": "2026-02-20", "reportDate": "2025-12-31", "form": "10-K"}
        report["accessionNumber"] = "b"
        release = {"filingDate": "2026-02-01", "accessionNumber": "a"}
        # The annual figure less nine months is 13,000.
        text = "Total revenues | 13,001 | 12,000"
        case, _ = build.make_case("EX", "dev", release, report, text, Filings(company_facts()))
        self.assertEqual(case["fields"]["revenue"]["accepted"], [13_001e6])
        report["form"] = "10-Q"
        case, _ = build.make_case("EX", "dev", release, report, text, Filings(company_facts()))
        self.assertFalse(case["fields"]["revenue"]["stated"], "only year-end figures are derived")


class Download(unittest.TestCase):
    def fetch(self, *outcomes):
        waits, results = [], list(outcomes)

        def urlopen(request, timeout):
            self.assertIn("me@example.com", request.get_header("User-agent"))
            result = results.pop(0)
            if isinstance(result, int):
                raise urllib.error.HTTPError(request.full_url, result, "", {}, None)
            return io.BytesIO(result)

        with tempfile.TemporaryDirectory() as cache, mock.patch.multiple(
            edgar, PAUSES=(660, 1320), SECONDS_BETWEEN_REQUESTS=0
        ), mock.patch("urllib.request.urlopen", urlopen), mock.patch(
            "time.sleep", waits.append
        ), mock.patch("builtins.print"):
            client = edgar.Client("me@example.com", Path(cache))
            url = "https://www.sec.gov/a"
            data = client.get(url)
            self.assertEqual(client.get(url), data, "the second time comes from the cache")
        return data, [w for w in waits if w]

    def test_waits_when_asked_to_slow_down(self):
        self.assertEqual(self.fetch(b"x"), (b"x", []))
        self.assertEqual(self.fetch(429, b"x"), (b"x", [660]))
        for outcomes in ((429, 429, 429), (404,)):
            with self.assertRaises(urllib.error.HTTPError):
                self.fetch(*outcomes)


class Score(unittest.TestCase):
    TEXT = "Total revenues | $12,345\nDiluted | 1.52"
    TRUTH = {"accepted": [12_345e6], "altered": [13_000e6], "stated": True, "unit": 1e6}

    def judge(self, value, variant="original", truth=None):
        answer = None if value is None else {"value": value}
        return score.judge(answer, truth or self.TRUTH, variant)

    def test_outcomes(self):
        self.assertEqual(self.judge(12_345e6), "correct")
        self.assertEqual(self.judge(12_345.4e6), "correct")
        self.assertEqual(self.judge(12_346e6), "wrong", "a similar figure is another figure")
        self.assertEqual(self.judge(-12_345e6), "wrong", "a loss is not a profit")
        self.assertEqual(self.judge(12_345), "wrong", "the unit counts")
        self.assertEqual(self.judge(None), "missing")
        self.assertEqual(self.judge(float("nan")), "missing")
        self.assertEqual(self.judge("12345"), "missing")
        self.assertEqual(self.judge(True), "missing")

    def test_a_model_that_remembers_is_caught(self):
        self.assertEqual(self.judge(13_000e6, "altered"), "correct")
        self.assertEqual(self.judge(12_345e6, "altered"), "remembered")
        self.assertEqual(self.judge(9e9, "altered"), "wrong")

    def test_figures_that_are_not_in_the_release(self):
        absent = {"accepted": [5e9], "stated": False}
        self.assertEqual(self.judge(5e9, truth=absent), "unverifiable")
        self.assertEqual(self.judge(None, truth=absent), "declined")

    def test_earnings_per_share_must_match_to_the_cent(self):
        truth = {"accepted": [1.52], "stated": True, "unit": 0.01}
        self.assertEqual(self.judge(1.52, truth=truth), "correct")
        self.assertEqual(self.judge(1.53, truth=truth), "wrong")

    def test_quotes_must_be_real_and_state_the_value(self):
        def supported(value, quote):
            return score.is_supported({"value": value, "quote": quote}, "revenue", self.TEXT)

        self.assertTrue(supported(12_345e6, "Total  revenues | $12,345"))
        self.assertFalse(supported(12_345e6, "Total revenues were $12,345"), "made up")
        self.assertFalse(supported(12_345e6, "Diluted | 1.52"), "beside the point")
        self.assertFalse(supported(12_345e6, None))

    def test_unanswered_releases_count_against_the_reader(self):
        cases = [{"id": "a", "fields": {"revenue": self.TRUTH}}]
        counts = score.score(cases, {}, lambda variant, case_id: self.TEXT)
        self.assertEqual(counts["original", "revenue"]["missing"], 1)
        self.assertIn("0.0%", score.report(counts))

    def test_interval(self):
        low, high = score.interval(90, 100)
        self.assertAlmostEqual(low, 0.8256, 3)
        self.assertAlmostEqual(high, 0.9448, 3)
        self.assertEqual(score.interval(0, 0), (0.0, 1.0))


if __name__ == "__main__":
    unittest.main()
