#!/usr/bin/env python3
"""Every ctest test of a build has a TIMEOUT. Stdlib only.

  --build-dir <dir>   the configured build; `ctest --show-only=json-v1` lists its tests
  --ctest <path>      the ctest to run (default: the one on PATH)
  --self-test         a two-test CMake project, one test with a TIMEOUT and one without: the check must fail
                      naming exactly the second, then pass once the property is set

Prints `FAIL <test>: no TIMEOUT` for each test whose properties carry no TIMEOUT or one <= 0, then
`test_timeouts: N tests, M without a TIMEOUT`. Exit 1 when M > 0 or N == 0 (a build with no tests proves nothing).
A test that hangs must stop at a limit its measured duration sets (the SDK's gsdf_test_timeouts), not at the hour
a machine happens to allow; this is the check that no test was left out of that.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile

# `ctest --show-only=json-v1` only lists; measured 0.012 s on the plugins build (about 100 tests) on 2026-12-10.
# 60 s is three orders of magnitude above that, for a cold disk cache.
LIST_SECONDS = 60


def list_tests(build_dir, ctest):
    r = subprocess.run([ctest, "--test-dir", build_dir, "--show-only=json-v1"], capture_output=True, text=True,
                       timeout=LIST_SECONDS)
    if r.returncode != 0:
        raise SystemExit(f"test_timeouts: ctest could not list {build_dir} ({r.returncode}): {r.stderr.strip()}")
    return json.loads(r.stdout).get("tests", [])


def without_timeout(tests):
    missing = []
    for t in tests:
        value = next((p.get("value") for p in t.get("properties", []) if p.get("name") == "TIMEOUT"), None)
        try:
            ok = value is not None and float(value) > 0
        except (TypeError, ValueError):
            ok = False
        if not ok:
            missing.append(t["name"])
    return missing


def run(build_dir, ctest):
    tests = list_tests(build_dir, ctest)
    missing = without_timeout(tests)
    for name in missing:
        print(f"FAIL {name}: no TIMEOUT")
    print(f"test_timeouts: {len(tests)} tests, {len(missing)} without a TIMEOUT")
    return 1 if missing or not tests else 0


def self_test(ctest):
    with tempfile.TemporaryDirectory(prefix="gsdf timeouts ") as w:
        src, build = os.path.join(w, "src"), os.path.join(w, "build")
        os.makedirs(src)
        cml = os.path.join(src, "CMakeLists.txt")
        base = ("cmake_minimum_required(VERSION 3.21)\nproject(T NONE)\nenable_testing()\n"
                "add_test(NAME limited COMMAND ${CMAKE_COMMAND} -E true)\n"
                "add_test(NAME unlimited COMMAND ${CMAKE_COMMAND} -E true)\n"
                "set_tests_properties(limited PROPERTIES TIMEOUT 10)\n")
        cmake = os.path.join(os.path.dirname(os.path.abspath(ctest)), "cmake")
        cmake = cmake if os.path.exists(cmake) else shutil.which("cmake")

        def configure(text):
            with open(cml, "w") as f:
                f.write(text)
            r = subprocess.run([cmake, "-S", src, "-B", build], capture_output=True, text=True)
            if r.returncode != 0:
                raise SystemExit(f"self-test: configure failed: {r.stdout}{r.stderr}")

        configure(base)
        missing = without_timeout(list_tests(build, ctest))
        if missing != ["unlimited"]:
            print(f"self-test FAIL: expected exactly ['unlimited'] without a TIMEOUT, got {missing}")
            return 1
        if run(build, ctest) != 1:
            print("self-test FAIL: the check passed with a test lacking a TIMEOUT")
            return 1
        configure(base + "set_tests_properties(unlimited PROPERTIES TIMEOUT 0)\n")
        if without_timeout(list_tests(build, ctest)) != ["unlimited"]:
            print("self-test FAIL: a TIMEOUT of 0 (no limit) was accepted")
            return 1
        configure(base + "set_tests_properties(unlimited PROPERTIES TIMEOUT 10)\n")
        if run(build, ctest) != 0:
            print("self-test FAIL: the check failed with every test limited")
            return 1
    print("self-test ok: names exactly the unlimited test, refuses 0, passes once every test has a TIMEOUT")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build-dir")
    ap.add_argument("--ctest", default=shutil.which("ctest") or "ctest")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test(a.ctest)
    if not a.build_dir:
        ap.error("--build-dir or --self-test")
    return run(a.build_dir, a.ctest)


if __name__ == "__main__":
    sys.exit(main())
