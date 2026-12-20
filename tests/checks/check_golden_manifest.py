#!/usr/bin/env python3
"""Golden manifest: sha256 of every golden file (plan 02-01). Stdlib only.

  --check <dir>        fail if a .f32 / golden.json under dir is missing from manifest.json,
                       listed but absent, or its sha256 differs
  --add-missing <dir>  add entries for new files; refuse (exit 1) to change an existing entry
  --self-test          a changed byte and an unlisted file must both fail
"""
import hashlib
import json
import os
import shutil
import sys
import tempfile


def files(root):
    out = []
    for d, _, names in os.walk(root):
        for n in names:
            if n.endswith(".f32") or n == "golden.json":
                out.append(os.path.relpath(os.path.join(d, n), root).replace(os.sep, "/"))
    return sorted(out)


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def load(root):
    p = os.path.join(root, "manifest.json")
    if not os.path.exists(p):
        return {}
    with open(p) as f:
        return json.load(f)


def check(root):
    man = load(root)
    bad = []
    on_disk = files(root)
    for rel in on_disk:
        if rel not in man:
            bad.append("not in manifest: " + rel)
        elif man[rel] != sha(os.path.join(root, rel)):
            bad.append("sha256 differs: " + rel)
    for rel in man:
        if rel not in on_disk:
            bad.append("listed but missing: " + rel)
    for b in bad:
        print(b, file=sys.stderr)
    if not on_disk:
        print("no golden files found", file=sys.stderr)
        return 1
    return 1 if bad else 0


def add_missing(root):
    man = load(root)
    for rel in files(root):
        h = sha(os.path.join(root, rel))
        if rel in man:
            if man[rel] != h:
                print("refusing to change existing entry: " + rel, file=sys.stderr)
                return 1
            continue
        man[rel] = h
        print("added " + rel)
    with open(os.path.join(root, "manifest.json"), "w") as f:
        json.dump(man, f, indent=1, sort_keys=True)
        f.write("\n")
    return 0


def self_test():
    tmp = tempfile.mkdtemp()
    try:
        os.makedirs(os.path.join(tmp, "m/v1"))
        a = os.path.join(tmp, "m/v1/golden.json")
        b = os.path.join(tmp, "m/v1/1_0.f32")
        for p, data in ((a, b"{}"), (b, b"\x00\x01\x02\x03")):
            with open(p, "wb") as f:
                f.write(data)
        ok = add_missing(tmp) == 0 and check(tmp) == 0
        with open(b, "wb") as f:  # a changed byte
            f.write(b"\x00\x01\x02\x04")
        ok &= check(tmp) == 1 and add_missing(tmp) == 1
        with open(b, "wb") as f:
            f.write(b"\x00\x01\x02\x03")
        ok &= check(tmp) == 0
        with open(os.path.join(tmp, "m/v1/2_0.f32"), "wb") as f:  # an unlisted file
            f.write(b"x")
        ok &= check(tmp) == 1
        print("self-test " + ("ok" if ok else "FAILED"))
        return 0 if ok else 1
    finally:
        shutil.rmtree(tmp)


if __name__ == "__main__":
    if len(sys.argv) == 2 and sys.argv[1] == "--self-test":
        sys.exit(self_test())
    if len(sys.argv) == 3 and sys.argv[1] == "--check":
        sys.exit(check(sys.argv[2]))
    if len(sys.argv) == 3 and sys.argv[1] == "--add-missing":
        sys.exit(add_missing(sys.argv[2]))
    print(__doc__, file=sys.stderr)
    sys.exit(2)
