#!/usr/bin/env python3
"""Reads figures with fixed rules and no language model, as something for a model to beat.

Usage: python3 -m filing_reader.baseline [--data DIR] --out ANSWERS

For each figure, it takes the first number of the first table row with a matching name.
"""

import argparse
import json
import re
from pathlib import Path

from filing_reader import numbers

ROWS = {
    "revenue": r"(total )?(net )?(revenues?|sales)( and other income)?|total (net )?(revenues?|sales).*",
    "net_income": r"net (income|earnings|loss|\(loss\)|income \(loss\)|earnings \(loss\)).*",
    "diluted_eps": r"(.*earnings.*per.*share.*)?dilut(ed|ion).*",
    "operating_cash_flow": r"(net )?cash.*operating activities.*",
    "cash": r"cash and (cash )?equivalents.*",
    "total_assets": r"total assets",
    "shareholders_equity": r"total .*(shareholders|stockholders|shareowners)['’]? ?(equity|investment).*",
}
UNIT = re.compile(r"\bin (thousands|millions|billions)\b", re.I)
UNITS = {"thousands": 1e3, "millions": 1e6, "billions": 1e9}


def read_number(cell):
    match = re.fullmatch(rf"([$(\s-]*)({numbers.NUMBER})\s*\)?", cell)
    if not match:
        return None
    value = numbers.plain(match.group(2))
    return -value if "(" in match.group(1) or "-" in match.group(1) else value


def read(text):
    answers = {}
    unit = 1.0
    for line in text.splitlines():
        if match := UNIT.search(line):
            unit = UNITS[match.group(1).lower()]
        name, *cells = (cell.strip() for cell in line.split("|"))
        values = [v for v in map(read_number, cells) if v is not None]
        if not values:
            continue
        for field, pattern in ROWS.items():
            if field not in answers and re.fullmatch(pattern, name, re.I):
                scale = 1 if field == "diluted_eps" else unit
                answers[field] = {"value": values[0] * scale, "quote": line}
    return answers


def main():
    parser = argparse.ArgumentParser(description="Read the releases with fixed rules.")
    parser.add_argument("--data", type=Path, default=Path("data/filings"))
    parser.add_argument("--out", type=Path, required=True)
    options = parser.parse_args()
    lines = []
    for line in (options.data / "cases.jsonl").read_text(encoding="utf-8").splitlines():
        case_id = json.loads(line)["id"]
        for variant in ("original", "altered"):
            text = (options.data / variant / f"{case_id}.txt").read_text(encoding="utf-8")
            lines.append(json.dumps({"id": case_id, "variant": variant, "answers": read(text)}))
    options.out.parent.mkdir(parents=True, exist_ok=True)
    options.out.write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
