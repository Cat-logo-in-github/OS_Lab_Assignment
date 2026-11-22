"""Measure real pthread locking strategies; timing results are host-dependent."""
import argparse
import csv
import json
from pathlib import Path
import statistics
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def benchmark(iterations=20000, repeats=3):
    rows = []
    for pattern in ["shared", "independent"]:
        for strategy in ["global", "per_resource"]:
            runs = [json.loads(subprocess.run(
                [str(ROOT/"lock-benchmark"), strategy, pattern, str(iterations)],
                capture_output=True, text=True, check=True, timeout=15).stdout)
                for _ in range(repeats)]
            rows.append({"workload": pattern, "strategy": strategy,
                         "workers": runs[0]["workers"], "operations": runs[0]["operations"],
                         "median_ns_per_operation": statistics.median(r["ns_per_operation"] for r in runs),
                         "min_elapsed_ns": min(r["elapsed_ns"] for r in runs),
                         "max_elapsed_ns": max(r["elapsed_ns"] for r in runs)})
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--iterations", type=int, default=20000)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if not 1 <= args.iterations <= 10000000 or not 1 <= args.repeats <= 20:
        parser.error("iterations must be 1..10000000 and repeats 1..20")
    rows = benchmark(args.iterations,args.repeats)
    stream = args.output.open("w",newline="",encoding="utf-8") if args.output else sys.stdout
    try:
        writer = csv.DictWriter(stream,fieldnames=rows[0].keys())
        writer.writeheader(); writer.writerows(rows)
    finally:
        if args.output: stream.close()


if __name__ == "__main__":
    main()
