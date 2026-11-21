"""Produce all nine Hospital scheduler/allocator comparisons from actual runs."""
import argparse
import csv
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input_file", type=Path)
    parser.add_argument("--binary", type=Path, default=ROOT/"hospital-a2")
    args = parser.parse_args()
    print("| Scheduler | Allocator | Avg wait | Avg response | Avg memory wait | "
          "Last completion | Doctor % | Memory % | Peak slots | Max fragmentation |")
    print("| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for scheduler in ["FCFS","PRIORITY","PRIORITY_PREEMPTIVE"]:
        for allocator in ["FIRST_FIT","BEST_FIT","WORST_FIT"]:
            result = subprocess.run([str(args.binary.resolve()),str(args.input_file),
                                     scheduler,allocator],capture_output=True,text=True,
                                    check=True,timeout=30)
            rows = list(csv.reader(result.stdout.splitlines()))
            summary = {r[1]:float(r[2]) for r in rows if r[0] == "SUMMARY"}
            pool = next(r for r in rows if r[0] == "POOL")
            last = max(int(r[6]) for r in rows if r[0] == "PROCESS")
            print(f"| {scheduler} | {allocator} | {summary['AVERAGE_WAITING']:.3f} | "
                  f"{summary['AVERAGE_RESPONSE']:.3f} | {summary['AVERAGE_MEMORY_WAIT']:.3f} | "
                  f"{last} | {summary['SERVICE_UTILIZATION_PCT']:.3f} | "
                  f"{float(pool[4]):.3f} | {pool[3]} | {pool[5]} |")


if __name__ == "__main__":
    main()
