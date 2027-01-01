#!/usr/bin/env python3
import argparse
import json
import sys
from pathlib import Path


def bounds(name, baseline):
    value = baseline["metrics"][name]
    if name in baseline.get("exact", []):
        return value, value
    tolerance = baseline.get("tolerance", 0.10)
    margin = value * tolerance + baseline.get("slack", {}).get(name, 0.0)
    return value - margin, value + margin


def mark_for(value, low, high):
    if value > high:
        return "✗"
    return "↓" if value < low else "✓"


def check_metric(name, current, baseline):
    if name not in current:
        return f"✗ {name}: missing from current run"
    low, high = bounds(name, baseline)
    mark = mark_for(current[name], low, high)
    note = " — better than the baseline; propose lowering it so the gain is kept" if mark == "↓" else ""
    return f"{mark} {name}: {current[name]:.2f} (baseline {baseline['metrics'][name]:.2f}, limit {high:.2f}){note}"


def check_unlisted(name, current):
    return f"✗ {name}: {current[name]:.2f} (not in the baseline; propose adding it to the user)"


def report(lines):
    for line in lines:
        print(line)
    failed = sum(line.startswith("✗") for line in lines)
    print(f"perf: {'PASS' if failed == 0 else f'FAIL ({failed})'}")
    return 1 if failed else 0


def compare(current, baseline):
    listed = [check_metric(name, current, baseline) for name in baseline["metrics"]]
    unlisted = [check_unlisted(name, current) for name in current if name not in baseline["metrics"]]
    return report(listed + unlisted)


def write_baseline(current, path):
    previous = json.loads(path.read_text()) if path.exists() else {}
    previous["metrics"] = current
    path.write_text(json.dumps(previous, indent=2) + "\n")
    print(f"baseline written to {path}")
    return 0


def missing_baseline(current, path):
    print(f"✗ no baseline at {path}. Measured:")
    print(json.dumps(current, indent=2))
    print("perf: FAIL (no baseline). Propose these numbers to the user; run with --update only after they approve.")
    return 1


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--baseline", default="perf-baseline.json")
    parser.add_argument("--update", action="store_true")
    args = parser.parse_args()
    current = json.load(sys.stdin)
    path = Path(args.baseline)
    if args.update:
        return write_baseline(current, path)
    if not path.exists():
        return missing_baseline(current, path)
    return compare(current, json.loads(path.read_text()))


if __name__ == "__main__":
    sys.exit(main())
