#!/usr/bin/env python3
"""Checks how often `signalforge evaluate` finds a signal, over many synthetic markets.

Usage: check_evaluation.py SIGNALFORGE [--markets N] [--jobs N] [OPTION VALUE ...]

Any other options go to `signalforge evaluate`. With `--signal 0` nothing is predictable, so
t-statistics should average 0 with a standard deviation of 1, and about 5% should be beyond 2.
Strategies trail the benchmark slightly unless `--half-spread 0 --impact 0` removes their costs.
"""

import argparse
import json
import statistics
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


def evaluate(program, seed, options):
    with tempfile.TemporaryDirectory() as directory:
        subprocess.run(
            [program, "evaluate", "--out", directory, "--seed", str(seed), *options],
            check=True,
            stdout=subprocess.DEVNULL,
        )
        result = json.loads((Path(directory) / "evaluation.json").read_text())
    found = {f"{k} correlation": v["t_statistic"] for k, v in result["rank_correlations"].items()}
    for name in ("ranking", "walk_forward"):
        found[f"{name} excess"] = result["strategies"][name]["t_statistic"]
    return found


def main():
    parser = argparse.ArgumentParser(usage=__doc__)
    parser.add_argument("program")
    parser.add_argument("--markets", type=int, default=200)
    parser.add_argument("--jobs", type=int, default=2)
    args, options = parser.parse_known_args()
    if args.markets < 2:
        parser.error("--markets must be at least 2")
    with ThreadPoolExecutor(args.jobs) as pool:
        seeds = range(1, args.markets + 1)
        results = list(pool.map(lambda seed: evaluate(args.program, seed, options), seeds))
    print(f"{args.markets} markets\n{'t-statistic of':26}{'mean':>7}{'sd':>7}{'below -2':>10}{'above 2':>10}")
    for name in results[0]:
        values = [r[name] for r in results]
        below = sum(v < -2 for v in values) / len(values)
        above = sum(v > 2 for v in values) / len(values)
        print(
            f"{name:26}{statistics.fmean(values):7.2f}{statistics.stdev(values):7.2f}"
            f"{below:10.1%}{above:10.1%}"
        )


if __name__ == "__main__":
    main()
