#!/usr/bin/env python3
"""Write a build's measured test durations, the file gsdf_test_timeouts() turns into TIMEOUTs. Stdlib only.

  --build-dir <dir>   its Testing/Temporary/CTestCostData.txt holds `<test> <runs> <average seconds>` per test
  --cost-file <path>  read this cost file instead (a copy kept before another run changed it)
  --out <json>        the file to write
  --only-missing      add tests the file does not have yet and leave every measured one unchanged: a new test gets
                      measured, an old limit is never moved by a re-run
  --command <text>    the ctest line the durations came from, recorded in the file
  --factor <F>        the rule's factor (new file only), --round <s> its rounding step (new file only)
  --rule-source <t>   the measurements and derivation behind F (new file only)
  --against <cost>    print the slowest per-test contention ratio of this cost file over <cost> (the same tests run
                      with -j 1), among tests whose -j 1 time is at least --min-seconds, and write nothing
  --min-seconds <s>   default 2: below it the rule's 10 s floor already allows more than 5x

File: {"measured": {"date", "machine", "source", "command"}, "rule": {"factor", "round_up_to", "text", "source"},
"seconds": {"<test>": <average>}, "added": {"<test>": "<date>, <runs> runs"}}. TIMEOUT = seconds x factor, rounded up
to the next multiple of round_up_to.
"""
import argparse
import datetime
import json
import os
import platform
import subprocess
import sys


def read_cost(path):
    """{test: (runs, average seconds)} from a CTestCostData.txt (lines up to the `---` separator)."""
    out = {}
    with open(path) as f:
        for line in f:
            line = line.strip()
            if line == "---":
                break
            parts = line.rsplit(" ", 2)
            if len(parts) == 3:
                out[parts[0]] = (int(parts[1]), float(parts[2]))
    return out


def machine():
    def sysctl(k):
        try:
            return subprocess.run(["sysctl", "-n", k], capture_output=True, text=True).stdout.strip()
        except OSError:
            return ""
    model, ncpu = sysctl("hw.model"), sysctl("hw.ncpu")
    if model and ncpu:
        return f"{model}, {ncpu} cores"
    return f"{platform.machine()}, {os.cpu_count()} cores"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build-dir")
    ap.add_argument("--cost-file")
    ap.add_argument("--out")
    ap.add_argument("--only-missing", action="store_true")
    ap.add_argument("--command", default="")
    ap.add_argument("--factor", type=int, default=5)
    ap.add_argument("--round", type=int, default=10)
    ap.add_argument("--rule-source", default="")
    ap.add_argument("--against")
    ap.add_argument("--min-seconds", type=float, default=2.0)
    a = ap.parse_args()
    cost_file = a.cost_file or (os.path.join(a.build_dir, "Testing", "Temporary", "CTestCostData.txt")
                                if a.build_dir else None)
    if not cost_file or not os.path.exists(cost_file):
        print(f"measure_test_durations: no cost file ({cost_file}); run ctest in the build first", file=sys.stderr)
        return 2
    cost = read_cost(cost_file)
    if a.build_dir and not a.against:
        # The cost file keeps tests that were removed or renamed; only what the build registers now is a test.
        r = subprocess.run(["ctest", "--test-dir", a.build_dir, "--show-only=json-v1"], capture_output=True, text=True)
        if r.returncode == 0:
            registered = {t["name"] for t in json.loads(r.stdout).get("tests", [])}
            cost = {t: v for t, v in cost.items() if t in registered}
    if a.against:
        base = read_cost(a.against)
        ratios = sorted(((cost[t][1] / base[t][1], t, base[t][1], cost[t][1]) for t in cost
                         if t in base and base[t][1] >= a.min_seconds), reverse=True)
        for r, t, b, c in ratios[:5]:
            print(f"{t}: {c:.2f} s in parallel / {b:.2f} s alone = {r:.2f}")
        allr = max((cost[t][1] / base[t][1], t) for t in cost if t in base and base[t][1] > 0)
        print(f"slowest ratio over tests alone >= {a.min_seconds} s: {ratios[0][0]:.2f} ({ratios[0][1]}); "
              f"over every test: {allr[0]:.2f} ({allr[1]})")
        return 0
    if not a.out:
        ap.error("--out")
    today = datetime.date.today().isoformat()
    doc = {}
    if a.only_missing and os.path.exists(a.out):
        with open(a.out) as f:
            doc = json.load(f)
    if not doc:
        doc = {"measured": {"date": today, "machine": machine(),
                            "source": f"{os.path.basename(cost_file)}, "
                                      f"{max(r for r, _ in cost.values())} runs per test at most",
                            "command": a.command},
               "rule": {"factor": a.factor, "round_up_to": a.round,
                        "text": "TIMEOUT = measured seconds x factor, rounded up to the next multiple of "
                                "round_up_to (so at least round_up_to)",
                        "source": a.rule_source},
               "seconds": {}}
    added = doc.setdefault("added", {}) if a.only_missing else {}
    for t in sorted(cost):
        if t not in doc["seconds"]:
            doc["seconds"][t] = round(cost[t][1], 3)
            if a.only_missing:
                added[t] = f"{today}, {cost[t][0]} runs"
                print(f"added {t}: {cost[t][1]:.2f} s")
    if not doc.get("added"):
        doc.pop("added", None)
    doc["seconds"] = dict(sorted(doc["seconds"].items()))
    with open(a.out, "w") as f:
        json.dump(doc, f, indent=2)
        f.write("\n")
    print(f"{a.out}: {len(doc['seconds'])} tests")
    return 0


if __name__ == "__main__":
    sys.exit(main())
