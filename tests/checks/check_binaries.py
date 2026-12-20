#!/usr/bin/env python3
"""Checks every built plugin bundle and app is universal (arm64 + x86_64) with a macOS 12.0 minimum."""
import argparse
import os
import plistlib
import re
import subprocess
import sys
import tempfile

WANT_ARCHS = {"arm64", "x86_64"}
WANT_MINOS = "12.0"  # macOS 12.0 and later: the minimum every GSDF binary is built for (CMAKE_OSX_DEPLOYMENT_TARGET)
# CLAP, VST3 and AU of both test plugins, and the two standalone executables: a check that found
# fewer than these built must not pass.
MIN_ARTEFACTS = 8
EXTS = (".clap", ".vst3", ".component", ".app")


def find_bundles(build_dir):
    out = []
    for root, dirs, _ in os.walk(build_dir):
        dirs[:] = [d for d in dirs if d != "CMakeFiles"]
        for d in list(dirs):
            if d.endswith(EXTS):
                out.append(os.path.join(root, d))
                dirs.remove(d)  # do not look inside a bundle for more
    return sorted(out)


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True)


def check_binary(path):
    problems = []
    r = run(["lipo", "-archs", path])
    if r.returncode != 0:
        return [f"{path}: lipo failed: {r.stderr.strip()}"]
    archs = set(r.stdout.split())
    for a in sorted(WANT_ARCHS - archs):
        problems.append(f"{path}: missing {a} slice (has: {' '.join(sorted(archs))})")
    for a in sorted(archs - WANT_ARCHS):
        problems.append(f"{path}: unexpected {a} slice")
    r = run(["vtool", "-show-build", path])
    if r.returncode != 0:
        return problems + [f"{path}: vtool failed: {r.stderr.strip()}"]
    # one "minos" line per slice
    minos = re.findall(r"^\s*minos\s+(\S+)", r.stdout, re.M)
    if len(minos) < len(archs) or not minos:
        problems.append(f"{path}: vtool reported {len(minos)} minos lines for {len(archs)} slices")
    for m in minos:
        if m != WANT_MINOS:
            problems.append(f"{path}: minos {m}, want {WANT_MINOS}")
    return problems


def bundle_executable(bundle):
    plist = os.path.join(bundle, "Contents", "Info.plist")
    with open(plist, "rb") as f:
        name = plistlib.load(f)["CFBundleExecutable"]
    return os.path.join(bundle, "Contents", "MacOS", name)


def check_dir(build_dir, binaries=()):
    problems = []
    bundles = find_bundles(build_dir)
    # On macOS the SDK builds the standalone as a bare executable, not an .app, so the build
    # names it with --binary; it counts toward the minimum like a bundle.
    if len(bundles) + len(binaries) < MIN_ARTEFACTS:
        problems.append(
            f"found {len(bundles)} bundles and {len(binaries)} named binaries under {build_dir}, "
            f"need at least {MIN_ARTEFACTS}")
    for b in binaries:
        problems += check_binary(b) if os.path.isfile(b) else [f"{b}: named binary does not exist"]
    for b in bundles:
        try:
            exe = bundle_executable(b)
        except Exception as e:  # missing plist or key
            problems.append(f"{b}: cannot read CFBundleExecutable: {e}")
            continue
        problems += check_binary(exe)
    return bundles, problems


def self_test():
    with tempfile.TemporaryDirectory() as d:
        macos = os.path.join(d, "X.clap", "Contents", "MacOS")
        os.makedirs(macos)
        src = os.path.join(d, "x.c")
        with open(src, "w") as f:
            f.write("int main(void){return 0;}\n")
        exe = os.path.join(macos, "X")
        r = run(["cc", "-arch", "arm64", "-mmacosx-version-min=13.0", src, "-o", exe])
        if r.returncode != 0:
            print("self-test: could not build the fake bundle: " + r.stderr, file=sys.stderr)
            return 1
        with open(os.path.join(d, "X.clap", "Contents", "Info.plist"), "wb") as f:
            plistlib.dump({"CFBundleExecutable": "X"}, f)
        _, problems = check_dir(d)
        text = "\n".join(problems)
        ok = "missing x86_64" in text and "minos 13.0" in text
        print(text)
        if not ok:
            print("self-test FAILED: the checker did not reject the deliberate break as expected", file=sys.stderr)
            return 1
        print("self-test ok: the checker rejected a arm64-only, minos 13.0 binary")
        return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir")
    ap.add_argument("--binary", action="append", default=[],
                    help="a bare executable to check as well (the standalone app); repeatable")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    if not a.build_dir:
        ap.error("--build-dir or --self-test is required")
    bundles, problems = check_dir(a.build_dir, a.binary)
    for p in problems:
        print(p)
    if problems:
        return 1
    for b in a.binary:
        print(f"ok {b}: arm64 x86_64 minos {WANT_MINOS}")
    for b in bundles:
        print(f"ok {b}: arm64 x86_64 minos {WANT_MINOS}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
