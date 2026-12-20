#!/usr/bin/env python3
"""A built binary imports no network symbol (no network call anywhere in the test plugins). Stdlib only; macOS (`nm`, `lipo`).

  --binary <path> ...   Mach-O files, read slice by slice (undefined symbols: what the binary imports)
  --self-test           compiles a two-line C file that calls socket() into a temp dir; it must be
                        refused, and a file that calls nothing must pass
"""
import argparse
import os
import subprocess
import sys
import tempfile

# Each symbol is the way a program reaches the network on macOS, and why it is listed.
NETWORK_SYMBOLS = {
    "_socket": "BSD sockets: opens any network connection",
    "_connect": "BSD sockets: connects a socket to a remote host",
    "_getaddrinfo": "name lookup: turns a host name into an address, the first step of any connection",
    "_CFSocketCreate": "CoreFoundation sockets",
    "_CFStreamCreatePairWithSocketToHost": "CoreFoundation streams to a remote host",
    "_OBJC_CLASS_$_NSURLSession": "Foundation's URL loading (HTTP and others)",
    "_OBJC_CLASS_$_NSURLConnection": "Foundation's older URL loading",
    "_nw_connection_create": "Network.framework connections",
}


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True)


def slices(path):
    r = run(["lipo", "-archs", path])
    if r.returncode != 0:
        raise SystemExit(f"{path}: lipo failed: {r.stderr.strip()}")
    archs = r.stdout.split()
    if not archs:
        raise SystemExit(f"{path}: lipo found no architecture")
    return archs


def imports(path, arch):
    r = run(["nm", "-u", "-arch", arch, path])
    if r.returncode != 0:
        raise SystemExit(f"{path} ({arch}): nm failed: {r.stderr.strip()}")
    names = set()
    for line in r.stdout.splitlines():
        line = line.strip()
        if line and not line.endswith(":"):
            names.add(line.split()[-1])
    return names


def check(path):
    problems = []
    for arch in slices(path):
        names = imports(path, arch)
        if not names:
            problems.append(f"{path} ({arch}): imports nothing at all (a check that read nothing must not pass)")
        for sym, why in NETWORK_SYMBOLS.items():
            if sym in names:
                problems.append(f"{path} ({arch}): imports {sym} ({why})")
    return problems


def self_test():
    ok = True
    with tempfile.TemporaryDirectory() as d:
        net, clean = os.path.join(d, "net"), os.path.join(d, "clean")
        with open(os.path.join(d, "net.c"), "w") as f:
            f.write("#include <sys/socket.h>\nint main(void) { return socket(AF_INET, SOCK_STREAM, 0) < 0; }\n")
        with open(os.path.join(d, "clean.c"), "w") as f:
            f.write("#include <stdio.h>\nint main(void) { puts(\"hello\"); return 0; }\n")
        for src, out in (("net.c", net), ("clean.c", clean)):
            r = run(["cc", os.path.join(d, src), "-o", out])
            if r.returncode != 0:
                print(f"self-test FAILED: cc failed on {src}: {r.stderr.strip()}", file=sys.stderr)
                return 1
        bad = check(net)
        if not any("_socket" in p for p in bad):
            print("self-test FAILED: a program calling socket() was not refused", file=sys.stderr)
            ok = False
        else:
            print("self-test ok: socket() refused: " + bad[0])
        if check(clean):
            print("self-test FAILED: a program that calls nothing was refused", file=sys.stderr)
            ok = False
        else:
            print("self-test ok: a clean program passes")
    return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", action="append", default=[])
    ap.add_argument("--self-test", action="store_true", dest="self_test")
    args = ap.parse_args()
    if args.self_test:
        return self_test()
    if not args.binary:
        raise SystemExit("need --binary")
    bad = 0
    for b in args.binary:
        problems = check(b)
        if problems:
            bad += 1
            for p in problems:
                print("FAIL " + p, file=sys.stderr)
        else:
            print(f"ok   {b}: no network symbol imported")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
