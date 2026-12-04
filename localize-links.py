#!/usr/bin/env python3
"""localize-links.py <framework dir> <upstream commit>  — run by sync-sonore.sh.

The kit's help (llms.txt, llms-full.txt, the sonore-sdk skill) links to the SDK's live GitHub
repo, i.e. its LATEST code, not the version GSDF pins. A builder following such a link reads an
API the kit may not have. Every link to a file the kit carries becomes a local path relative to
the file that links it; a link to a file the kit leaves out is pinned to the exact upstream
commit; "clone the repo" advice points at the kit copy instead. tests/test_core.py
(test_kit_help_is_offline_and_pinned) fails if any live link survives.
"""
import os, re, sys
from pathlib import Path

REPO = "https://github.com/SonorieAI/sonore-sdk"
LINK = re.compile(re.escape(REPO) + r"/(?:blob|tree)/[^/\s)\"'`]+/([^\s)\"'`#]*)(#[^\s)\"'`]*)?")
CLONE = re.compile(r"clone\s+" + re.escape(REPO) + r"(?:\.git)?\.?")
BARE = re.compile(re.escape(REPO) + r"(?:\.git)?(?![/\w])")


def localize(fw: Path, sha: str) -> int:
    texts = [fw / "llms.txt", fw / "llms-full.txt"] + sorted((fw / "skills").rglob("*.md"))
    changed = 0
    for f in texts:
        t = f.read_text()
        def to_local(m):
            rel, anchor = m.group(1).rstrip("."), m.group(2) or ""
            if (fw / rel).exists():
                return os.path.relpath(fw / rel, f.parent) + anchor
            return "%s/blob/%s/%s%s" % (REPO, sha, rel, anchor)
        n = LINK.sub(to_local, t)
        n = CLONE.sub("use GSDF's pinned copy of the SDK (the folder above `gsdf kit path`).", n)
        n = BARE.sub("%s/tree/%s/" % (REPO, sha), n)
        if n != t:
            f.write_text(n); changed += 1
    return changed


if __name__ == "__main__":
    fw, sha = Path(sys.argv[1]), sys.argv[2]
    if not re.fullmatch(r"[0-9a-f]{40}", sha): sys.exit("need the full 40-character upstream commit")
    print("localized links in %d file(s)" % localize(fw, sha))
