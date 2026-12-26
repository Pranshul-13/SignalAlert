#!/usr/bin/env python3
"""Checks how often `signalforge sweep` calls its best backtest better than luck.

Usage: check_sweep.py SIGNALFORGE [--markets N] [--jobs N] [OPTION VALUE ...]

Any other options go to `signalforge sweep`. With `--signal 0` there is no skill to find, so the
check should be fooled in about 5% of markets.
"""

import argparse
import json
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


def sweep(program, seed, options):
    with tempfile.TemporaryDirectory() as directory:
        command = [program, "sweep", "--out", directory, "--seed", str(seed), "--threads", "1"]
        subprocess.run([*command, *options], check=True, stdout=subprocess.DEVNULL)
        return json.loads((Path(directory) / "reality_check.json").read_text())


def main():
    parser = argparse.ArgumentParser(usage=__doc__)
    parser.add_argument("program")
    parser.add_argument("--markets", type=int, default=200)
    parser.add_argument("--jobs", type=int, default=2)
    args, options = parser.parse_known_args()
    if args.markets < 1:
        parser.error("--markets must be positive")
    with ThreadPoolExecutor(args.jobs) as pool:
        seeds = range(1, args.markets + 1)
        checks = list(pool.map(lambda seed: sweep(args.program, seed, options), seeds))
    print(f"{args.markets} markets, {checks[0]['strategies']} backtests in each")
    for name, key in (("as if it were the only one", "single_p_value"), ("after all tries", "p_value")):
        found = sum(c[key] < 0.05 for c in checks) / len(checks)
        print(f"Best backtest has a p-value below 5%, {name}: {found:.1%}")


if __name__ == "__main__":
    main()
