#!/usr/bin/env python3
"""A plugin's renders are bit for bit what they were: sha256 of every render, plus the latency it reports, against a
reference file made once from the plugin before a change. Stdlib only.

  --thresholds <json>        tests/thresholds.json: the grid is its rates_hz x block_sizes, never retyped here
  --plugin <name>=<exe>      a render driver (tests/render/render_plugin.cpp built with a plugin's source); repeatable
  --case <name>/<case>=<args>  one named render of plugin <name>: the driver's own arguments; repeatable
  --seconds <s>              the render length handed to every case
  --arch arm64|x86_64        run the driver under /usr/bin/arch -<arch> (the slice the hash file is for)
  --check <hashes.json>      every case x rate x block x {live, offline}: fails naming the first mismatch
  --write-missing <hashes.json>  writes the reference, ONLY when the file does not exist (never regenerated)
  --self-test                a fake driver: a flipped byte and a changed latency must each fail the check, and
                             --write-missing must refuse a file that exists
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import shlex
import subprocess
import sys
import tempfile

QUALITIES = ["live", "offline"]


def grid(thresholds_path):
    with open(thresholds_path) as f:
        th = json.load(f)
    rates = [int(r) for r in th["rates_hz"]["value"]]
    blocks = [int(b) for b in th["block_sizes"]["value"]]
    return rates, blocks


def render(exe, arch, thresholds, seconds, args, rate, block, quality, out):
    cmd = ([] if not arch else ["/usr/bin/arch", f"-{arch}"]) + [
        exe, "--thresholds", thresholds, "--rate", str(rate), "--block", str(block), "--quality", quality,
        "--seconds", str(seconds), "--out", out] + args
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        return None, f"driver failed ({r.returncode}): {r.stderr.strip() or r.stdout.strip()}"
    latency = None
    for line in r.stdout.splitlines():
        if line.startswith("latency "):
            latency = int(line.split()[1])
    if latency is None:
        return None, "driver printed no latency"
    with open(out, "rb") as f:
        data = f.read()
    os.unlink(out)
    if not data:
        return None, "driver wrote an empty render"
    return {"sha256": hashlib.sha256(data).hexdigest(), "latency": latency}, None


def run_all(opts):
    """Every entry, keyed plugin/case/rate/block/quality, in grid order."""
    rates, blocks = grid(opts.thresholds)
    exes = dict(p.split("=", 1) for p in opts.plugin)
    jobs = []
    for c in opts.case:
        name, args = c.split("=", 1)
        plugin = name.split("/", 1)[0]
        if plugin not in exes:
            raise SystemExit(f"case {name}: no --plugin {plugin}=<exe>")
        for rate in rates:
            for block in blocks:
                for q in QUALITIES:
                    jobs.append((f"{name}/{rate}/{block}/{q}", exes[plugin], shlex.split(args), rate, block, q))
    if not jobs:
        raise SystemExit("no cases: a check that renders nothing must not pass")
    with tempfile.TemporaryDirectory() as work:
        with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 1) as pool:
            futs = [pool.submit(render, exe, opts.arch, opts.thresholds, opts.seconds, args, rate, block, q,
                                os.path.join(work, f"render_{i}.f32"))
                    for i, (_, exe, args, rate, block, q) in enumerate(jobs)]
            results = [f.result() for f in futs]
    out = {}
    for (key, *_), (entry, err) in zip(jobs, results):
        if err:
            raise SystemExit(f"FAIL {key}: {err}")
        out[key] = entry
    return out


def describe(key):
    name, rate, block, q = key.rsplit("/", 3)
    return f"case {name}, {rate} Hz, block {block}, {q}"


def first_mismatch(reference, got):
    """None when every rendered entry is in the reference and equal; else a line naming the first that is not."""
    if reference.get("seconds") is not None and got.get("seconds") != reference.get("seconds"):
        return f"rendered {got.get('seconds')} s, the reference holds {reference.get('seconds')} s"
    ref = reference.get("renders", {})
    for key, e in got["renders"].items():
        if key not in ref:
            return f"{describe(key)}: not in the reference"
        r = ref[key]
        if e["latency"] != r["latency"]:
            return f"{describe(key)}: latency {e['latency']}, the reference says {r['latency']}"
        if e["sha256"] != r["sha256"]:
            return f"{describe(key)}: sha256 {e['sha256'][:16]}..., the reference has {r['sha256'][:16]}..."
    return None


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--thresholds")
    ap.add_argument("--plugin", action="append", default=[])
    ap.add_argument("--case", action="append", default=[])
    ap.add_argument("--seconds", type=float, default=1.0)
    ap.add_argument("--arch", choices=["arm64", "x86_64"])
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--check")
    g.add_argument("--write-missing")
    g.add_argument("--self-test", action="store_true")
    opts = ap.parse_args(argv)
    if opts.self_test:
        return self_test()
    if not opts.thresholds:
        raise SystemExit("--thresholds is required")
    if opts.write_missing:
        if os.path.exists(opts.write_missing):
            print(f"REFUSED {opts.write_missing} exists: the reference is made once, before a change, never "
                  "regenerated")
            return 1
        got = {"seconds": opts.seconds, "renders": run_all(opts)}
        with open(opts.write_missing, "w") as f:
            json.dump(got, f, indent=1, sort_keys=True)
            f.write("\n")
        print(f"wrote {len(got['renders'])} renders to {opts.write_missing}")
        return 0
    if not os.path.exists(opts.check):
        print(f"FAIL no reference {opts.check}")
        return 1
    with open(opts.check) as f:
        reference = json.load(f)
    got = {"seconds": opts.seconds, "renders": run_all(opts)}
    bad = first_mismatch(reference, got)
    if bad:
        print(f"FAIL {bad}")
        return 1
    print(f"ok {len(got['renders'])} renders match {opts.check}")
    return 0


FAKE_DRIVER = r'''#!/usr/bin/env python3
import os, sys
a = sys.argv[1:]
out = a[a.index("--out") + 1]
data = bytearray(("|".join(a[:a.index("--out")])).encode() * 4)
if os.environ.get("FAKE_FLIP") and "--rate" in a and a[a.index("--rate") + 1] == os.environ["FAKE_FLIP"]:
    data[3] ^= 0x01
open(out, "wb").write(bytes(data))
print("latency", os.environ.get("FAKE_LATENCY", "28"))
'''


def self_test():
    fails = 0
    with tempfile.TemporaryDirectory() as d:
        exe = os.path.join(d, "fake_driver")
        with open(exe, "w") as f:
            f.write(FAKE_DRIVER)
        os.chmod(exe, 0o755)
        th = os.path.join(d, "thresholds.json")
        with open(th, "w") as f:
            json.dump({"rates_hz": {"value": [44100, 48000]}, "block_sizes": {"value": [1, 37]}}, f)
        ref = os.path.join(d, "hashes.json")
        base = ["--thresholds", th, "--plugin", f"fake={exe}", "--case", "fake/moved=--param 0=-12"]

        def run(args, env=None):
            e = dict(os.environ)
            e.pop("FAKE_FLIP", None)
            e.pop("FAKE_LATENCY", None)
            e.update(env or {})
            return subprocess.run([sys.executable, os.path.abspath(__file__)] + args, capture_output=True, text=True,
                                  env=e)

        def expect(ok, what, r):
            nonlocal fails
            print(f"  {'ok' if ok else 'FAIL'}  {what}: {(r.stdout + r.stderr).strip()}")
            if not ok:
                fails += 1

        r = run(base + ["--write-missing", ref])
        expect(r.returncode == 0 and os.path.exists(ref), "the reference is written when missing", r)
        r = run(base + ["--check", ref])
        expect(r.returncode == 0, "the same renders pass", r)
        r = run(base + ["--check", ref], {"FAKE_FLIP": "48000"})
        expect(r.returncode != 0 and "case fake/moved, 48000 Hz, block 1, live: sha256" in r.stdout,
               "one flipped byte fails, naming case, rate, block and quality", r)
        r = run(base + ["--check", ref], {"FAKE_LATENCY": "29"})
        expect(r.returncode != 0 and "latency 29, the reference says 28" in r.stdout,
               "a changed latency fails, naming it", r)
        before = open(ref).read()
        r = run(base + ["--write-missing", ref], {"FAKE_FLIP": "44100"})
        expect(r.returncode != 0 and "REFUSED" in r.stdout and open(ref).read() == before,
               "--write-missing refuses a file that exists and leaves it as it was", r)
        r = run(["--thresholds", th, "--plugin", f"fake={exe}", "--case", "fake/other=--key burst", "--check", ref])
        expect(r.returncode != 0 and "not in the reference" in r.stdout, "a case the reference lacks fails", r)
    print("self-test " + ("passed" if fails == 0 else f"FAILED ({fails})"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
