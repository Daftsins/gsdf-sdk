#!/usr/bin/env python3
"""Leak check: private words, keys, tokens and home-folder paths, in the working tree and all git history.

Private words come only from the file named by $GSDF_DENYLIST, which is kept outside the repo; there is no default
path. The generic patterns (keys, tokens, home folders) always run. A hit names the file or the commit, never the text.

--staged and --text are what the commit hooks run (hooks/): what the next commit holds, and its message.
"""
import argparse
import hashlib
import os
import random
import re
import subprocess
import sys
import tempfile

# Each pattern is built from pieces so this file's own text does not match it.
GENERIC = [
    # PEM private keys: RFC 7468 section 11 ("-----BEGIN ... PRIVATE KEY-----")
    ("PEM private key", re.compile("-----" + "BEGIN [A-Z ]*PRIVATE" + " KEY-----")),
    # AWS access key ids: AWS IAM docs, "AKIA" + 16 upper-case alphanumerics
    ("AWS access key id", re.compile("AK" + "IA[0-9A-Z]{16}")),
    # GitHub token formats: GitHub docs "About authentication to GitHub"
    ("GitHub token", re.compile(r"\bgh[pousr]" + "_[A-Za-z0-9]{36}")),
    ("GitHub fine-grained token", re.compile("github" + "_pat_[A-Za-z0-9_]{22,}")),
    # Slack tokens: xox[baprs]-...
    ("Slack token", re.compile("xo" + "x[baprs]-[A-Za-z0-9-]{10,}")),
    # Google API keys: "AIza" + 35 URL-safe characters
    ("Google API key", re.compile("AI" + "za[0-9A-Za-z_-]{35}")),
    # Anthropic API keys
    ("Anthropic API key", re.compile("sk" + "-ant-[A-Za-z0-9_-]{20,}")),
    # OpenAI-style secret keys
    ("OpenAI-style key", re.compile(r"\bsk" + "-[A-Za-z0-9]{32,}")),
    # Home folders: macOS, Linux, Windows, followed by a real name segment
    ("macOS home path", re.compile("/Us" + "ers/[A-Za-z0-9._-]+")),
    ("Linux home path", re.compile("/ho" + "me/[A-Za-z0-9._-]+")),
    ("Windows home path", re.compile(r"[A-Za-z]:\\+Us" + r"ers\\+[A-Za-z0-9._-]+")),
]


NOT_CHECKED = "private words: not checked, GSDF_DENYLIST not set"

# The owner's allow list: one generic-pattern hit per entry, named by file or commit, rule and a fingerprint of
# that line's text (never the text), so the entry survives the line moving but not the line changing. A private
# word (denylist entry) can never be allowed. Entries are added only with the owner's OK.
ALLOW_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "leak_allow.txt")


def fingerprint(line):
    return hashlib.sha256(line.strip().encode("utf-8")).hexdigest()[:16]


def load_allow(path):
    """{(label, rule, fingerprint)}; a malformed entry is a problem, never silently skipped."""
    allow, problems = set(), []
    if not os.path.exists(path):
        return allow, problems
    with open(path, encoding="utf-8") as f:
        for n, raw in enumerate(f, 1):
            line = raw.split("#", 1)[0].strip()
            if not line:
                continue
            parts = [p.strip() for p in line.split("|")]
            if len(parts) != 3 or parts[1] not in dict(GENERIC) or not re.fullmatch(r"[0-9a-f]{16}", parts[2]):
                problems.append(f"{os.path.basename(path)}:{n}: malformed allow entry")
                continue
            allow.add(tuple(parts))
    return allow, problems


def load_denylist():
    """(words, problem). Unset variable: no words and no problem, the generic patterns still run.
    A variable that names an unreadable or empty file is a problem: a check that read nothing must not pass."""
    path = os.environ.get("GSDF_DENYLIST")
    if not path:
        return None, None
    try:
        with open(path, encoding="utf-8") as f:
            words = [l.strip().lower() for l in f if l.strip() and not l.lstrip().startswith("#")]
    except OSError as e:
        return [], f"GSDF_DENYLIST names a file that cannot be read ({e.strerror})"
    if not words:
        return [], "GSDF_DENYLIST names a file with no words in it"
    return words, None


def patch_files(text):
    """{line number: (file, line without its diff marker)} for a commit's patch, so a line the owner
    allowed in a file is the same allowed line when a commit adds or removes it in that file."""
    out, cur = {}, None
    for n, line in enumerate(text.splitlines(), 1):
        if line.startswith("diff --git "):
            cur = line.rsplit(" b/", 1)[-1] if " b/" in line else None
        elif line.startswith(("+++ ", "--- ")):
            continue
        elif cur and line[:1] in ("+", "-", " "):
            out[n] = (cur, line[1:])
    return out


def masked(label, deny):
    """The label as it is printed: a file's own name may hold a private word."""
    for w in deny:
        label = re.sub(re.escape(w), "***", label, flags=re.IGNORECASE)
    return label


def scan_text(label, text, deny, findings, allow=frozenset(), used=None, files=None):
    """label is a file or commit; one finding per rule per line, never the matched text.
    files: for a commit, patch_files(text), so an allowed file line is recognised in history too."""
    low_cache = None
    for n, line in enumerate(text.splitlines(), 1):
        low_cache = line.lower()
        for i, w in enumerate(deny, 1):
            if w in low_cache:
                findings.append(f"{masked(label, deny)}:{n}: denylist entry #{i}")
        for name, rx in GENERIC:
            if rx.search(line):
                keys = [(label, name, fingerprint(line))]
                if files and n in files:
                    keys.append((files[n][0], name, fingerprint(files[n][1])))
                hit = next((k for k in keys if k in allow), None)
                if hit:
                    if used is not None:
                        used.add(hit)
                    continue
                findings.append(f"{masked(label, deny)}:{n}: {name}")


# Limit of one git call. Measured on this repo (141 commits) on 2026-12-10, Mac16,8: slowest `git show` of one commit
# 0.42 s, slowest listing (ls-files, diff, rev-list, log --all) 0.03 s; 6x the slowest = 2.5 s (x6: framework/
# sdk/tests/plugins/test_durations.json `rule`) -> the 10 s floor of that rule.
GIT_TIMEOUT = 10


def git(repo, *args):
    try:
        r = subprocess.run(["git", "-C", repo, *args], capture_output=True, timeout=GIT_TIMEOUT)
    except subprocess.TimeoutExpired:
        print(f"leakcheck: git {args[0]} stopped at its {GIT_TIMEOUT} s limit (GIT_TIMEOUT) - the scan is incomplete")
        sys.exit(1)
    return r.returncode, r.stdout


def changed_names(repo):
    """The files the next commit adds or changes: tracked files that differ from HEAD (a deleted one has no content
    left to scan) and new files git does not ignore. With no commit yet, every file."""
    rc, out = git(repo, "diff", "-z", "--name-only", "--no-renames", "--relative", "HEAD", "--")
    if rc != 0:
        rc, out = git(repo, "ls-files", "-co", "--exclude-standard", "-z")
        return [n for n in out.decode("utf-8", "replace").split("\0") if n] if rc == 0 else []
    rc2, new = git(repo, "ls-files", "-z", "--others", "--exclude-standard")
    names = out.decode("utf-8", "replace").split("\0") + (new.decode("utf-8", "replace").split("\0") if rc2 == 0 else [])
    return sorted({n for n in names if n})


def scan_data(name, data, deny, findings, allow=frozenset(), used=None):
    if b"\0" in data:
        # Binary files are scanned too: a cache, fixture or built file carries names and paths
        # just as well (a .pyc held the home path). Its printable runs, one per line, like `strings`.
        runs = re.findall(rb"[\x20-\x7e]{4,}", data)
        scan_text(f"{name} (binary)", "\n".join(r.decode("ascii") for r in runs), deny, findings, allow, used)
        return
    scan_text(name, data.decode("utf-8", "replace"), deny, findings, allow, used)


def scan_tree(repo, deny, findings, allow=frozenset(), used=None, names=None):
    if names is None:
        rc, out = git(repo, "ls-files", "-co", "--exclude-standard", "-z")
        names = [n for n in out.decode("utf-8", "replace").split("\0") if n] if rc == 0 else []
    count = 0
    for name in names:
        path = os.path.join(repo, name)
        if not os.path.isfile(path):
            continue  # deleted but still indexed, or a submodule
        count += 1
        scan_text(f"{name} (name)", name, deny, findings, allow, used)
        try:
            with open(path, "rb") as f:
                data = f.read()
        except OSError:
            continue
        scan_data(name, data, deny, findings, allow, used)
    return count


def scan_staged(repo, deny, findings, allow=frozenset(), used=None):
    """What the next commit adds or changes, from git's index: the folder may hold another text by now."""
    rc, out = git(repo, "diff", "--cached", "--raw", "-z", "--no-renames", "--no-ext-diff", "--diff-filter=d")
    if rc != 0:
        findings.append("the index: git can't read it")
        return 0
    parts = out.decode("utf-8", "surrogateescape").split("\0")
    count = 0
    for meta, name in zip(parts[::2], parts[1::2]):
        count += 1
        shown = name.encode("utf-8", "surrogateescape").decode("utf-8", "replace")
        scan_text(f"{shown} (name)", shown, deny, findings, allow, used)
        if meta.split()[1] == "160000":
            continue  # a submodule: the commit holds its number, no content
        # cat-file, not show: the bytes as they are committed, without a diff filter of .gitattributes
        rc, data = git(repo, "cat-file", "blob", f":0:{name}")
        if rc != 0:
            findings.append(f"{masked(shown, deny)}: git can't read what is staged")
            continue
        scan_data(shown, data, deny, findings, allow, used)
    return count


def scan_history(repo, deny, findings, allow=frozenset(), used=None):
    rc, out = git(repo, "rev-list", "--all", "--count")
    commits = int(out.strip() or 0) if rc == 0 else 0
    if commits == 0:
        return 0
    rc, out = git(repo, "log", "--all", "--format=commit %H%nAuthor: %an <%ae>%nCommitter: %cn <%ce>%n%B")
    scan_text("history (metadata)", out.decode("utf-8", "replace"), deny, findings, allow, used)
    # One pass per commit so a finding names the commit.
    rc, revs = git(repo, "rev-list", "--all")
    for rev in revs.decode().split():
        rc, patch = git(repo, "show", "--text", "--format=", "-m", rev)
        text = patch.decode("utf-8", "replace")
        scan_text(f"commit {rev[:10]}", text, deny, findings, allow, used, patch_files(text))
    return commits


def run_part(scan, allow_file=ALLOW_FILE):
    """A fast scan of one part, no history. scan(deny, findings, allow) returns what it scanned, in words. The same
    patterns, denylist and allow file as run()."""
    findings = []
    deny, problem = load_denylist()
    if problem:
        print(problem)
        return 1
    allow, problems = load_allow(allow_file)
    if problems:
        print("\n".join(problems))
        return 1
    if deny is None:
        print(NOT_CHECKED)
        deny = []
    what = scan(deny, findings, allow)
    for f in sorted(set(findings)):
        print(f)
    print(f"leakcheck: scanned {what}, no history, {len(deny)} denylist entries")
    return 1 if findings else 0


def run_changed(repo, allow_file=ALLOW_FILE):
    return run_part(lambda *a: f"{scan_tree(repo, *a, set(), changed_names(repo))} changed files", allow_file)


def run_staged(repo, allow_file=ALLOW_FILE):
    return run_part(lambda *a: f"{scan_staged(repo, *a)} staged files", allow_file)


def run_text(path, allow_file=ALLOW_FILE):
    try:
        with open(path, "rb") as f:
            text = f.read().decode("utf-8", "replace")
    except OSError as e:
        print(f"the message cannot be read ({e.strerror})")
        return 1

    def scan(deny, findings, allow):
        # `git commit -v` puts the patch below the message: a line the owner allowed in a file is allowed there too.
        scan_text("commit message", text, deny, findings, allow, None, patch_files(text))
        return "the commit message"
    return run_part(scan, allow_file)


def run(repo, allow_file=ALLOW_FILE):
    findings = []
    deny, problem = load_denylist()
    if problem:
        print(problem)
        return 1
    allow, problems = load_allow(allow_file)
    if problems:
        print("\n".join(problems))
        return 1
    if deny is None:
        print(NOT_CHECKED)
        deny = []
    used = set()
    files = scan_tree(repo, deny, findings, allow, used)
    commits = scan_history(repo, deny, findings, allow, used)
    # An entry that no longer matches anything is stale: it must be removed, not left to allow a future line.
    for label, rule, fp in sorted(allow - used):
        findings.append(f"{os.path.basename(allow_file)}: stale entry {label} | {rule} | {fp}")
    for f in sorted(set(findings)):
        print(f)
    print(f"leakcheck: scanned {files} files, {commits} commits, {len(deny)} denylist entries, "
          f"{len(used)} allowed by the owner")
    if files == 0:
        print("scanned 0 files")
        return 1
    return 1 if findings else 0


def self_test():
    word = "planted" + "".join(random.choice("0123456789abcdef") for _ in range(8))
    me = os.path.abspath(__file__)

    def sh(repo, *a):
        subprocess.run(["git", "-C", repo, "-c", "user.name=t", "-c", "user.email=t@example.com", *a],
                       check=True, capture_output=True)

    # Run from a git hook, git's own variables would point every call below at the repo of that hook.
    for k in [k for k in os.environ if k.startswith("GIT_")]:
        del os.environ[k]

    def child(repo, env_deny, allow=None, changed=False, more=()):
        env = dict(os.environ)
        env.pop("GSDF_DENYLIST", None)
        if env_deny:
            env["GSDF_DENYLIST"] = env_deny
        extra = ["--allow", allow] if allow else ["--allow", os.path.join(repo, "no-allow-list")]
        return subprocess.run([sys.executable, me, "--repo", repo, *extra, *(["--changed"] if changed else []), *more], env=env, capture_output=True, text=True)

    with tempfile.TemporaryDirectory() as t:
        deny = os.path.join(t, "deny.txt")
        with open(deny, "w") as f:
            f.write("# self-test list\n" + word + "\n")
        r1 = os.path.join(t, "r1")
        os.makedirs(r1)
        sh(r1, "init", "-q")
        with open(os.path.join(r1, "a.txt"), "w") as f:
            f.write("hello " + word + "\n")
        sh(r1, "add", "a.txt")
        sh(r1, "commit", "-q", "-m", "add")
        sh(r1, "rm", "-q", "a.txt")
        sh(r1, "commit", "-q", "-m", "remove")
        key = os.path.join(r1, "k.txt")
        with open(key, "w") as f:
            f.write("AK" + "IA" + "X" * 16 + "\n")
        blob = os.path.join(r1, "cache.bin")  # a binary file (NUL bytes) carrying a private word and a home path
        with open(blob, "wb") as f:
            f.write(b"\0\x01\x02" + word.encode() + b"\0/Us" + b"ers/someone/project\0")
        word_file = os.path.join(r1, "notes.txt")  # an untracked file in the tree with the word
        with open(word_file, "w") as f:
            f.write("a line with " + word + " in it\n")
        o1 = child(r1, deny)
        hist_hit = o1.returncode == 1 and "commit " in o1.stdout and "denylist entry #1" in o1.stdout
        tree_hit = "k.txt:1: AWS access key id" in o1.stdout
        bin_hit = "cache.bin" in o1.stdout and "denylist entry #1" in o1.stdout
        word_hit = "notes.txt:1: denylist entry #1" in o1.stdout
        # The variable unset: the generic patterns still run and the line says private words were not checked.
        o_unset = child(r1, None)
        unset_ok = (o_unset.returncode == 1 and NOT_CHECKED in o_unset.stdout.splitlines()
                    and "k.txt:1: AWS access key id" in o_unset.stdout and "denylist entry" not in o_unset.stdout)
        os.remove(key); os.remove(blob); os.remove(word_file)
        # clean repo
        r2 = os.path.join(t, "r2")
        os.makedirs(r2)
        sh(r2, "init", "-q")
        with open(os.path.join(r2, "b.txt"), "w") as f:
            f.write("nothing private here\n")
        sh(r2, "add", "b.txt")
        sh(r2, "commit", "-q", "-m", "clean")
        o2 = child(r2, deny)
        clean_ok = o2.returncode == 0
        o3 = child(r2, None)
        unset_clean_ok = o3.returncode == 0 and NOT_CHECKED in o3.stdout.splitlines()
        o4 = child(r2, os.path.join(t, "missing.txt"))
        missing_fails = o4.returncode == 1 and "cannot be read" in o4.stdout
        # The allow list: an allowed line passes; the same line changed fails; an entry matching nothing is stale.
        r3 = os.path.join(t, "r3")
        os.makedirs(r3)
        sh(r3, "init", "-q")
        ex = "path = '/ho" + "me/user/kick.wav'"
        with open(os.path.join(r3, "ex.txt"), "w") as f:
            f.write(ex + "\n")
        allow = os.path.join(t, "allow.txt")
        with open(allow, "w") as f:
            f.write(f"ex.txt | Linux home path | {fingerprint(ex)}  # example path\n")
        sh(r3, "add", "ex.txt")
        sh(r3, "commit", "-q", "-m", "an allowed line, committed")   # the same line in history is the same line
        allowed_ok = child(r3, None, allow).returncode == 0
        with open(os.path.join(r3, "ex.txt"), "w") as f:
            f.write(ex.replace("user", "someone") + "\n")
        o5 = child(r3, None, allow)
        changed_fails = o5.returncode == 1 and "ex.txt:1: Linux home path" in o5.stdout
        with open(os.path.join(t, "stale.txt"), "w") as f:
            f.write(f"gone.txt | Linux home path | {fingerprint(ex)}\n")
        stale_fails = "stale entry gone.txt" in child(r3, None, os.path.join(t, "stale.txt")).stdout
        with open(allow, "w") as f:
            f.write("ex.txt | denylist entry #1 | " + "0" * 16 + "\n")
        o6 = child(r3, None, allow)
        word_not_allowable = o6.returncode == 1 and "malformed allow entry" in o6.stdout
        # --changed: a planted key in an untracked file is reported; a key only in history, or a clean change, passes.
        r4 = os.path.join(t, "r4")
        os.makedirs(r4)
        sh(r4, "init", "-q")
        with open(os.path.join(r4, "old.txt"), "w") as f:
            f.write("AK" + "IA" + "Y" * 16 + "\n")
        sh(r4, "add", "old.txt")
        sh(r4, "commit", "-q", "-m", "a key in history")
        sh(r4, "rm", "-q", "old.txt")
        sh(r4, "commit", "-q", "-m", "gone")
        with open(os.path.join(r4, "fine.txt"), "w") as f:
            f.write("nothing private\n")
        c_clean = child(r4, None, changed=True)
        changed_clean_ok = c_clean.returncode == 0 and "scanned 1 changed files" in c_clean.stdout
        with open(os.path.join(r4, "k.txt"), "w") as f:
            f.write("AK" + "IA" + "Z" * 16 + "\n")
        c_key = child(r4, None, changed=True)
        changed_hit = c_key.returncode == 1 and "k.txt:1: AWS access key id" in c_key.stdout
        with open(os.path.join(r4, "fine.txt"), "w") as f:
            f.write("a line with " + word + "\n")
        c_word = child(r4, deny, changed=True)
        changed_word = c_word.returncode == 1 and "fine.txt:1: denylist entry #1" in c_word.stdout
        full_sees_history = child(r4, None).returncode == 1
        # --staged: what is in the index counts, not what the folder holds.
        r5 = os.path.join(t, "r5")
        os.makedirs(r5)
        sh(r5, "init", "-q")

        def put(name, text):
            with open(os.path.join(r5, name), "wb") as f:
                f.write(text.encode())

        def staged(allow=None):
            return child(r5, deny, allow, more=["--staged"])
        put("a.txt", "a line with " + word + "\n")
        sh(r5, "add", "a.txt")
        put("a.txt", "clean again\n")
        o = staged()
        index_only = o.returncode == 1 and "a.txt:1: denylist entry #1" in o.stdout   # before the first commit too
        tree_blind = child(r5, deny, changed=True).returncode == 0                   # the folder alone looks clean
        sh(r5, "add", "a.txt")
        sh(r5, "commit", "-q", "-m", "clean")
        put("a.txt", "a line with " + word + "\n")
        folder_only = staged().returncode == 0                                       # not in this commit
        put("a.txt", "clean again\n")
        put(word.upper() + " notes.txt", "nothing\n")
        sh(r5, "add", ".")
        o = staged()
        name_hit = (o.returncode == 1 and "*** notes.txt (name):1: denylist entry #1" in o.stdout
                    and word not in (o.stdout + o.stderr).lower())
        sh(r5, "rm", "-q", "--cached", word.upper() + " notes.txt")
        put("b.bin", "\0\1" + word + "\0")
        put("k.txt", "AK" + "IA" + "Q" * 16 + "\n")
        sh(r5, "add", "b.bin", "k.txt")
        o = staged()
        kinds = "b.bin (binary):1: denylist entry #1" in o.stdout and "k.txt:1: AWS access key id" in o.stdout
        sh(r5, "rm", "-q", "--cached", "b.bin", "k.txt")
        put("ex.txt", ex + "\n")
        sh(r5, "add", "ex.txt")
        with open(allow, "w") as f:
            f.write(f"ex.txt | Linux home path | {fingerprint(ex)}\n")
        staged_allow = staged(allow).returncode == 0 and staged().returncode == 1
        # --text: a commit's message, with and without the patch of `git commit -v` below it.
        msg = os.path.join(t, "message.txt")

        def message(text, allow=None):
            with open(msg, "w") as f:
                f.write(text)
            return child(r5, deny, allow, more=["--text", msg])
        o = message("the filter opens slower\n\nas in " + word.upper() + "\n")
        text_hit = (o.returncode == 1 and "commit message:3: denylist entry #1" in o.stdout and word not in o.stdout.lower())
        text_clean = message("the filter opens slower\n").returncode == 0
        text_key = message("AK" + "IA" + "R" * 16 + "\n").returncode == 1
        patch = "diff --git a/ex.txt b/ex.txt\n+++ b/ex.txt\n+" + ex + "\n"
        text_patch = message("fine\n" + patch, allow).returncode == 0 and message("fine\n" + patch).returncode == 1
        new = {"word only in the index": index_only, "the folder scan misses it": tree_blind, "word only in the folder passes": folder_only,
               "file name, masked": name_hit, "binary and key": kinds, "allowed line passes": staged_allow,
               "message word": text_hit, "clean message passes": text_clean, "message key": text_key, "allowed line below it": text_patch}
        print("self-test commit: " + " ".join(f"{k}={v}" for k, v in new.items()))
        print(f"self-test changed: untracked key={changed_hit} changed word={changed_word} clean change passes={changed_clean_ok} "
              f"history-only key not in the fast scan={full_sees_history}")
        print(f"self-test: history hit={hist_hit} tree key={tree_hit} tree word={word_hit} binary hit={bin_hit} "
              f"unset still catches a key={unset_ok} clean passes={clean_ok} unset on a clean repo passes={unset_clean_ok} "
              f"unreadable list fails={missing_fails} allowed line passes={allowed_ok} changed line fails={changed_fails} "
              f"private word not allowable={word_not_allowable} stale entry fails={stale_fails}")
        ok = (hist_hit and tree_hit and word_hit and bin_hit and unset_ok and clean_ok and unset_clean_ok
              and missing_fails and allowed_ok and changed_fails and word_not_allowable and stale_fails
              and changed_hit and changed_word and changed_clean_ok and full_sees_history and all(new.values()))
        return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
    ap.add_argument("--self-test", action="store_true")
    ap.add_argument("--changed", action="store_true", help="scan only the files the next commit adds or changes; no history")
    ap.add_argument("--staged", action="store_true", help="scan the names and contents the next commit adds or changes, from git's index")
    ap.add_argument("--text", metavar="FILE", help="scan a commit's message")
    ap.add_argument("--allow", default=ALLOW_FILE)
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    if a.text:
        return run_text(a.text, a.allow)
    return (run_staged if a.staged else run_changed if a.changed else run)(os.path.abspath(a.repo), a.allow)


if __name__ == "__main__":
    sys.exit(main())
