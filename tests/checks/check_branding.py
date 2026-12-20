#!/usr/bin/env python3
"""Branding check: no third-party SDK mark in any built bundle, except in the one notices file the licence asks to travel.

GSDF's own licence files are judged by tests/test_core.py. This file holds the vendor's name on purpose (it is the
thing searched for), so it lives in tests/checks/, outside framework, which test_core.py scans for that name.
"""
import argparse
import os
import plistlib
import re
import shutil
import sys
import tempfile

# The names of the vendor the SDK was derived from, as they appear in the kit's own NOTICE ("Sonore SDK", "Sonorie").
MARKS = re.compile(r"sonore|sonorie", re.I)
EXTS = (".clap", ".vst3", ".component", ".app")
# The one bundle file allowed to name the SDK vendor: Apache-2.0 asks the SDK's NOTICE to travel with
# the plugins. Name from the kit's own file ($(gsdf kit path)/../THIRD_PARTY_NOTICES.md); Contents/Resources
# is where a macOS bundle keeps resources.
NOTICES_REL = "Contents/Resources/THIRD_PARTY_NOTICES.md"
MARKS_BYTES = re.compile(MARKS.pattern.encode(), re.I)


def strings_of(v):
    if isinstance(v, str):
        yield v
    elif isinstance(v, dict):
        for k, x in v.items():
            yield from strings_of(k)
            yield from strings_of(x)
    elif isinstance(v, (list, tuple)):
        for x in v:
            yield from strings_of(x)


def check_plists(build_dir):
    problems, seen = [], 0
    for r, dirs, files in os.walk(build_dir):
        dirs[:] = [d for d in dirs if d != "CMakeFiles"]
        if "Info.plist" in files and any(p.endswith(EXTS) for p in r.split(os.sep)):
            path = os.path.join(r, "Info.plist")
            seen += 1
            try:
                with open(path, "rb") as f:
                    data = plistlib.load(f)
            except Exception as e:
                problems.append(f"{path}: unreadable plist ({e})")
                continue
            for s in strings_of(data):
                if MARKS.search(s):
                    problems.append(f"{path}: third-party mark in value '{s}'")
    if seen == 0:
        problems.append(f"no Info.plist found in a built bundle under {build_dir}")
    return problems, seen


def bundle_root(parts):
    """Index of the outermost bundle folder in a path's parts, or None."""
    for i, p in enumerate(parts):
        if p.endswith(EXTS):
            return i
    return None


def check_bundle_files(build_dir):
    problems = []
    for r, dirs, files in os.walk(build_dir, followlinks=False):
        dirs[:] = [d for d in dirs if d != "CMakeFiles"]
        rel_parts = os.path.relpath(r, build_dir).split(os.sep)
        i = bundle_root(rel_parts)
        if i is None:
            continue
        for name in files:
            path = os.path.join(r, name)
            if os.path.islink(path) or not os.path.isfile(path):
                continue
            inside = "/".join(rel_parts[i + 1:] + [name])
            if inside == NOTICES_REL:
                continue
            try:
                with open(path, "rb") as f:
                    data = f.read()
            except OSError as e:
                problems.append(f"{'/'.join(rel_parts[i:] + [name])}: unreadable ({e.strerror})")
                continue
            m = MARKS_BYTES.search(data)
            if m:
                problems.append(f"{'/'.join(rel_parts[i:] + [name])}: third-party mark '{m.group().decode().lower()}'")
    return problems


def self_test():
    with tempfile.TemporaryDirectory() as t:
        b = os.path.join(t, "build", "X.clap", "Contents")
        os.makedirs(b)
        with open(os.path.join(b, "Info.plist"), "wb") as f:
            plistlib.dump({"CFBundleIdentifier": "com.sonorie.X"}, f)
        pl, _ = check_plists(os.path.join(t, "build"))
        plist_ok = any("third-party mark" in p for p in pl)
        print("self-test: plist rejected:", plist_ok)

        def scan(rel, text):
            d = os.path.join(t, "scan")
            shutil.rmtree(d, ignore_errors=True)
            path = os.path.join(d, "X.clap", rel)
            os.makedirs(os.path.dirname(path))
            with open(path, "w") as f:
                f.write(text)
            return check_bundle_files(d)

        a = scan("Contents/Resources/planted.txt", "made with Sonore")
        a_ok = any("planted.txt" in p for p in a)
        b_ok = scan(NOTICES_REL, "Sonore SDK") == []
        c = scan("Contents/THIRD_PARTY_NOTICES.md", "Sonore SDK")
        c_ok = any("THIRD_PARTY_NOTICES.md" in p for p in c)
        print("self-test: word in another bundle file rejected:", a_ok and c_ok, "| notices file allowed:", b_ok)
        return 0 if (plist_ok and a_ok and b_ok and c_ok) else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", default="build")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    problems = []
    pp, seen = check_plists(a.build_dir)
    problems += pp
    problems += check_bundle_files(a.build_dir)
    for p in problems:
        print(p)
    if problems:
        return 1
    print(f"branding ok: {seen} Info.plist files and every bundle file clean")
    return 0


if __name__ == "__main__":
    sys.exit(main())
