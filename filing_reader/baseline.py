#!/usr/bin/env python3
"""Reads figures with fixed rules and no language model, as something for a model to beat.

Usage: python3 -m filing_reader.baseline [--data DIR] --out ANSWERS

For each figure, it takes a number from the first table row with the best matching name. The rules were
written by looking at releases of the development companies only.
"""

import argparse
import json
import re
from pathlib import Path

from filing_reader import numbers

OWNERS = r"(shareholders|stockholders|shareowners)"
# Row names for each figure, the best first.
ROWS = {
    "revenue": [
        r"total (net )?(revenues?|sales)( and other income)?",
        r"(net )?(revenues?|sales)( and other income)?",
        r"total (net )?(revenues?|sales).*",
    ],
    "net_income": [
        r"net .*(income|earnings|loss).* attributable to (?!.*(noncontrolling|per ))(?!common).*",
        r"net (income|earnings|loss|\(loss\)|income \(loss\)|earnings \(loss\)|\(loss\) income)",
        r"net (income|earnings|loss|\(loss\)) (?!per ).*",
    ],
    "diluted_eps": [
        r".*(earnings|income|loss).* per .*share.*dilut.*",
        r"(.*earnings.*per.*share.*)?(assuming )?dilut(ed|ion).*",
    ],
    "operating_cash_flow": [r"(net )?cash.*operating activities.*"],
    "cash": [r"cash and (cash )?equivalents.*"],
    "total_assets": [r"total assets"],
    "shareholders_equity": [
        rf"total (?!liabilities).*{OWNERS}['’]? ?(equity|deficit|investment).*",
        rf"{OWNERS}['’]? ?(equity|deficit|investment)",
    ],
}
UNIT = re.compile(r"\b(?:in (thousands|millions|billions)|(thousands|millions|billions) of)\b", re.I)
UNITS = {"thousands": 1e3, "millions": 1e6, "billions": 1e9}


def read_number(cell):
    match = re.fullmatch(rf"([$(\s-]*)({numbers.NUMBER})\s*\)?", cell)
    if not match:
        return None
    value = numbers.plain(match.group(2))
    return -value if "(" in match.group(1) or "-" in match.group(1) else value


def read(text):
    best = {}  # Field to the rank of its row name and the answer.
    unit = 1.0
    for line in text.splitlines():
        if match := UNIT.search(line):
            unit = UNITS[(match.group(1) or match.group(2)).lower()]
        name, *cells = (cell.strip() for cell in line.split("|"))
        values = [v for v in map(read_number, cells) if v is not None]
        if not values:
            continue
        for field, patterns in ROWS.items():
            # Rows with numbers of shares have similar names, but no cents.
            if field == "diluted_eps" and not re.search(r"\.\d\d(?!\d)", cells[0]):
                continue
            for rank, pattern in enumerate(patterns):
                if field in best and best[field][0] <= rank:
                    break
                if re.fullmatch(pattern, name, re.I):
                    # Four columns are usually the quarter and the year to date, with last year's.
                    column = 2 if field == "operating_cash_flow" and len(values) == 4 else 0
                    scale = 1 if field == "diluted_eps" else unit
                    best[field] = rank, {"value": values[column] * scale, "quote": line}
                    break
    return {field: answer for field, (_, answer) in best.items()}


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
