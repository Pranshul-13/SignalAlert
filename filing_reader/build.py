#!/usr/bin/env python3
"""Builds the test set: earnings releases, and the figures each company reported later.

Usage: python3 -m filing_reader.build --contact EMAIL [--out DIR] [--since DATE]

It downloads public filings from the SEC and keeps them in DIR/cache. Two years of 30 companies take
several minutes and about 300 MB. The SEC asks automated tools for a contact address, which is sent
only to the SEC.
"""

import argparse
import collections
import hashlib
import json
from pathlib import Path

from filing_reader import edgar, numbers
from filing_reader.truth import COMPANIES, FIELDS, PER_SHARE, Filings, accepted_values

DEVELOPMENT_SHARE = 1 / 3
DERIVED = ("revenue", "net_income")  # Fourth quarters are a year less nine months.
ROUNDING_UNITS = 2


def fraction(*key):
    """A number from 0 to 1 that depends only on the key, so every build is the same."""
    digest = hashlib.sha256("/".join(map(str, key)).encode()).digest()
    return int.from_bytes(digest[:8], "big") / 2**64


def split_of(ticker, tickers):
    """Whole companies are held out, because a company's releases look alike from year to year."""
    ordered = sorted(tickers, key=lambda t: (fraction("split", t), t))
    return "dev" if ordered.index(ticker) < round(len(ordered) * DEVELOPMENT_SHARE) else "test"


def alter(case_id, text, fields):
    """Changes every stated figure by 3% to 9%. Returns the text and the new values by field."""
    new_values, changes = {}, []
    for field, truth in fields.items():
        if not truth["stated"]:
            continue
        per_share = field in PER_SHARE
        for old in truth["accepted"]:
            scales = numbers.exact_scales(text, old, per_share)
            if not scales:
                continue
            known = next((new for value, new, _ in changes if value == old), None)
            if known is None:
                size = 0.03 + 0.06 * fraction("size", case_id, field, old)
                factor = 1 + size if fraction("sign", case_id, field, old) < 0.5 else 1 - size
                scale, places = min(scales, key=lambda s: (s[0], -s[1]))
                known = round(old * factor / scale, places) * scale
                changes.append((old, known, per_share))
            new_values.setdefault(field, []).append(known)
    return numbers.replace(text, changes), new_values


def make_case(ticker, split, release, report, text, facts):
    fields = {}
    for field in FIELDS:
        accepted = accepted_values(facts, field, report["filingDate"], report["reportDate"])
        if not accepted:
            continue
        per_share = field in PER_SHARE
        if report["form"] == "10-K" and field in DERIVED:
            # Both parts were rounded, so the release can differ by a unit or two.
            accepted = [
                v if numbers.is_stated(text, v) else numbers.nearest(text, v, ROUNDING_UNITS) or v
                for v in accepted
            ]
        fields[field] = {"accepted": accepted, "stated": False}
        units = [
            scale * 10**-places
            for v in accepted
            for scale, places in numbers.exact_scales(text, v, per_share)
        ]
        if units:
            fields[field].update(stated=True, unit=max(units))
    case_id = f"{ticker}-{report['reportDate']}"
    altered_text, altered = alter(case_id, text, fields)
    for field, values in altered.items():
        fields[field]["altered"] = values
    case = {
        "id": case_id,
        "ticker": ticker,
        "split": split,
        "period_end": report["reportDate"],
        "released": release["filingDate"],
        "release": release["accessionNumber"],
        "report": report["accessionNumber"],
        "reported": report["filingDate"],
        "fields": fields,
    }
    return case, altered_text


def build(client, companies, since, out):
    """Writes OUT/cases.jsonl, OUT/original/ID.txt and OUT/altered/ID.txt. Returns counts."""
    counts = collections.Counter()
    cases = []
    for directory in ("original", "altered"):
        (out / directory).mkdir(parents=True, exist_ok=True)
    for ticker, cik in sorted(companies.items()):
        facts = Filings(
            client.get_json(f"{edgar.DATA}/api/xbrl/companyfacts/CIK{cik:010d}.json")
        )
        for release, report in edgar.pair_releases(edgar.list_filings(client, cik, since)):
            text = edgar.read_release(client, cik, release["accessionNumber"])
            if text is None:
                counts["no press release attached"] += 1
                continue
            split = split_of(ticker, companies)
            case, altered_text = make_case(ticker, split, release, report, text, facts)
            if not any(f["stated"] for f in case["fields"].values()):
                counts["no figure found in the text"] += 1
                continue
            (out / "original" / f"{case['id']}.txt").write_text(text, encoding="utf-8")
            (out / "altered" / f"{case['id']}.txt").write_text(altered_text, encoding="utf-8")
            cases.append(case)
            counts[f"{case['split']} releases"] += 1
            counts["characters"] += len(text)
    lines = (json.dumps(case, sort_keys=True) + "\n" for case in cases)
    (out / "cases.jsonl").write_text("".join(lines), encoding="utf-8")
    return cases, counts


def main():
    parser = argparse.ArgumentParser(description="Build the test set of earnings releases.")
    parser.add_argument("--contact", required=True, help="your email address, for the SEC")
    parser.add_argument("--out", type=Path, default=Path("data/filings"))
    parser.add_argument("--since", default="2024-10-01", help="first filing date")
    options = parser.parse_args()
    if "@" not in options.contact:
        parser.error("--contact must be an email address")

    client = edgar.Client(options.contact, options.out / "cache")
    cases, counts = build(client, COMPANIES, options.since, options.out)
    for name, count in sorted(counts.items()):
        print(f"{name:30}{count:12,}")
    print(f"\n{'field':22}{'reported later':>16}{'also in release':>17}")
    for field in FIELDS:
        known = [c["fields"][field] for c in cases if field in c["fields"]]
        print(f"{field:22}{len(known):16}{sum(f['stated'] for f in known):17}")


if __name__ == "__main__":
    main()
