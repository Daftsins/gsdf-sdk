#!/usr/bin/env python3
"""Shared code stays buildable on Windows and macOS: no OS-only header or type outside platform/<os>/."""
import argparse
import os
import re
import sys
import tempfile

SRC_EXTS = (".h", ".hpp", ".hh", ".inl", ".c", ".cc", ".cpp", ".cxx")
OBJC_EXTS = (".m", ".mm")
# The shared code, relative to the GSDF root: the test plugins and their tests, and the SDK headers that hold the
# DSP the test plugins play (their blocks, the block list and the graph that runs them) and the licensing slot.
# Each is a folder (walked) or a file.
SDK = "framework/sdk"
SHARED = (SDK + "/tests/plugins/test", SDK + "/tests/plugins/test_instrument", SDK + "/tests/plugins/tests",
          SDK + "/include/gsdf/ducker.h", SDK + "/include/gsdf/tanh_saturator.h",
          SDK + "/include/gsdf/instruments.h", SDK + "/include/gsdf/license_slot.h",
          SDK + "/include/gsdf/fader_mix.h", SDK + "/include/gsdf/sidechain_key.h", SDK + "/include/gsdf/blocks.h",
          SDK + "/include/gsdf/block_graph.h")
PLATFORMS = ("mac", "win", "linux", "apple", "windows", "macos")  # the <os> in platform/<os>/

APPLE_HEADERS = ["Cocoa/", "AppKit/", "Foundation/", "CoreFoundation/", "CoreAudio/", "AudioToolbox/",
                 "AudioUnit/", "CoreMIDI/", "Accelerate/", "CoreGraphics/", "QuartzCore/", "Metal/",
                 "WebKit/", "Carbon/", "IOKit/", "mach/", "mach-o/", "objc/", "os/", "libkern/",
                 "dispatch/", "TargetConditionals.h>"]
RULES = [
    ("Apple header", re.compile(r"#\s*include\s*<(?:" + "|".join(re.escape(h) for h in APPLE_HEADERS) + ")")),
    ("Windows header", re.compile(r"#\s*include\s*<[Ww]indows\.h>")),
    ("Apple-only name", re.compile(
        r"__APPLE__|TARGET_OS_\w+|\bCF[A-Z]\w*Ref\b|\bNS[A-Z][a-z]\w*|\bOSStatus\b|\bAudioComponent\w*"
        r"|\bAURenderCallback\w*|\b[SU]Int(?:8|16|32|64)\b|\bFloat(?:32|64)\b|\bdispatch_\w+"
        r"|\bos_unfair_lock\w*|\bmach_\w+|@interface|@implementation")),
    ("Windows-only name", re.compile(r"_WIN32|\bHWND\b|\bDWORD\b|\bHRESULT\b")),
]

# Comments and string/char literals are blanked first (newlines kept so line numbers hold).
STRIP = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', re.S)


def blank(m):
    return re.sub(r"[^\n]", " ", m.group(0))


def in_platform_dir(rel):
    parts = rel.split(os.sep)
    return any(parts[i] == "platform" and parts[i + 1] in PLATFORMS for i in range(len(parts) - 1))


def candidates(root, shared):
    """Every (path, relative path) under the shared folders and files."""
    for d in shared:
        top = os.path.join(root, d)
        if os.path.isfile(top):
            yield top, d
            continue
        for r, _, names in os.walk(top):
            for n in names:
                path = os.path.join(r, n)
                yield path, os.path.relpath(path, root)


def scan(root, shared=SHARED):
    problems, files = [], 0
    for d in shared:  # a renamed or removed shared path must not leave the check reading less than it says
        if not os.path.exists(os.path.join(root, d)):
            problems.append(f"{d}: shared path does not exist")
    for path, rel in candidates(root, shared):
        n = os.path.basename(path)
        if in_platform_dir(rel):
            continue
        if n.endswith(OBJC_EXTS):
            files += 1
            problems.append(f"{rel}: Objective-C file outside a platform/<os>/ folder")
            continue
        if not n.endswith(SRC_EXTS):
            continue
        files += 1
        with open(path, encoding="utf-8", errors="replace") as f:
            text = f.read()
        # Includes are checked on the original line text, so keep <...> includes: blank
        # only comments and literals, which never contain an `#include <` form.
        text = STRIP.sub(blank, text)
        for i, line in enumerate(text.splitlines(), 1):
            for name, rx in RULES:
                m = rx.search(line)
                if m:
                    problems.append(f"{rel}:{i}: {name} '{m.group(0)}'")
    return problems, files


def self_test():
    with tempfile.TemporaryDirectory() as t:
        def w(rel, text):
            p = os.path.join(t, rel)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "w") as f:
                f.write(text)

        w("shared/x.h", "#include <CoreFoundation/CoreFoundation.h>\n")
        w("shared/y.cpp", "UInt32 a;\n")
        bad, _ = scan(t, ("shared",))
        rejected = any(p.startswith(os.path.join("shared", "x.h")) for p in bad) and \
            any(p.startswith(os.path.join("shared", "y.cpp")) for p in bad)
        os.remove(os.path.join(t, "shared/x.h"))
        os.remove(os.path.join(t, "shared/y.cpp"))
        w("shared/platform/mac/z.cpp", "#include <CoreFoundation/CoreFoundation.h>\nUInt32 a;\n")
        w("shared/ok.cpp", "int a; // UInt32 in a comment\nconst char* s = \"HWND\";\n")
        good, n2 = scan(t, ("shared",))
        accepted = not good and n2 == 1
        print(f"self-test: shared files rejected={rejected} platform folder accepted={accepted}")
        return 0 if rejected and accepted else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=".")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    problems, files = scan(a.root)
    for p in problems:
        print(p)
    print(f"platform check: scanned {files} files in shared folders")
    if files == 0:
        print("scanned 0 files")
        return 1
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
