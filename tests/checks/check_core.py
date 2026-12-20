#!/usr/bin/env python3
"""A private core reaches a plugin's plugin.cpp, everything builds without one, and GSDF never names it. Stdlib only.

  --root <GSDF root>   (default: two folders up from this file)
  --self-test          the scratch name written into an untracked file in the tree must fail the name search

The check makes a scratch core under a random name (c + 16 hex digits, secrets.token_hex) in a temp folder:
gsdf-core.cmake (the INTERFACE target gsdf_core) and include/<name>/flip.h (a polarity flip), and a core file naming
it (GSDF_CORE_FILE, `gsdf core set`'s JSON). A nested project adds the SDK, a scratch plugin.cpp that includes
<name>/flip.h (gsdf_add_plugin, CLAP only), and a driver (core_driver) that opens that plugin.cpp through
gsdf::testing::ClapTestHost, processes one block of constant 0.5 and prints the first output sample.

  with the core:         it builds; first: -0.5 (the core's flip ran in plugin.cpp)
  core file at nothing:  it builds; first: 0.5; no byte of the CoreScratch.clap bundle holds the name
  then:                  the name is in no tracked file (git grep -F) and no untracked one (git ls-files --others
                         --exclude-standard), and GSDF_DENYLIST=<a file holding it> leakcheck.py --repo <root> passes
"""
import argparse
import os
import secrets
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
BUNDLE_EXTS = (".clap", ".vst3", ".component")
# The block the driver processes: 64 frames at 48000 Hz, the rate and size the SDK's own CLAP tests activate at
# (GSDF bin/gsdf PROBE_RATE, PROBE_FRAMES); 0.5 is any non-zero level whose sign a flip changes.
PROBE_RATE, PROBE_FRAMES, PROBE_LEVEL = 48000.0, 64, 0.5


def core_files(name):
    return {
        "gsdf-core.cmake": f'''add_library(gsdf_core INTERFACE)
target_include_directories(gsdf_core INTERFACE "${{CMAKE_CURRENT_LIST_DIR}}/include")
target_link_libraries(gsdf_core INTERFACE gsdf_sdk)
''',
        f"include/{name}/flip.h": f'''#pragma once
#include <gsdf/audio.h>
namespace {name} {{
// Flips the polarity of every channel, scaled by `amount` (1: a full flip).
class Flip {{
 public:
  void process(gsdf::AudioBlock<float>& io, float amount) {{
    for (size_t c = 0; c < io.getNumChannels(); ++c) {{
      float* d = io.getChannelPointer(c);
      for (size_t i = 0; i < io.getNumSamples(); ++i) d[i] = -amount * d[i];
    }}
  }}
}};
}}  // namespace {name}
''',
    }


def project_files(name, sdk):
    sdk_cm = sdk.replace("\\", "/")
    return {
        "CMakeLists.txt": f'''cmake_minimum_required(VERSION 3.21)
project(CoreScratch VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
add_compile_definitions(GSDF_TEST_PLUGINS_VERSION="${{PROJECT_VERSION}}")
add_subdirectory("{sdk_cm}" gsdf-sdk EXCLUDE_FROM_ALL)
gsdf_add_plugin(CoreScratch SOURCES plugin.cpp CLAP CoreScratch)
# The plugin's own source in one executable with the test host, as sdk/tests/plugins/tests/render does.
add_executable(core_driver driver.cpp plugin.cpp)
if(TARGET gsdf_core)
  target_link_libraries(core_driver PRIVATE gsdf_core)
  target_compile_definitions(CoreScratch_objects PRIVATE CORE_SCRATCH_HAS_CORE=1)
  target_compile_definitions(core_driver PRIVATE CORE_SCRATCH_HAS_CORE=1)
endif()
gsdf_use_test_host(core_driver)
''',
        "plugin.cpp": f'''#define GSDF_NUM_PARAMS 0
#include <gsdf/dsp.h>
#if defined(CORE_SCRATCH_HAS_CORE)
#include <{name}/flip.h>
#endif
struct GsdfDsp {{
  void prepare(const gsdf::ProcessSpec&) {{}}
  void reset() {{}}
  void process(gsdf::ProcessContext& ctx, const float*) {{
#if defined(CORE_SCRATCH_HAS_CORE)
    flip_.process(ctx.main, 1.0f);
#else
    (void) ctx;
#endif
  }}
#if defined(CORE_SCRATCH_HAS_CORE)
  {name}::Flip flip_;
#endif
}};
#include <gsdf/plugin.h>
static const gsdf::PluginDescriptor kDesc = {{
    "dev.gsdf.corescratch", "Core Scratch", "GSDF", GSDF_TEST_PLUGINS_VERSION, "", "", false,
    nullptr, 0, nullptr, 0, "utility", nullptr, nullptr, 1, 2,
}};
#include <gsdf/formats.h>
''',
        "driver.cpp": f'''#include <gsdf/testing/clap_test_host.h>
#include <cstdio>
#include <vector>
int main() {{
  gsdf::testing::ClapTestHost host;
  if (!host.open() || !host.activate({PROBE_RATE}, 1, {PROBE_FRAMES}) || !host.startProcessing()) return 2;
  std::vector<float> inL({PROBE_FRAMES}, {PROBE_LEVEL}f), inR({PROBE_FRAMES}, {PROBE_LEVEL}f);
  std::vector<float> outL({PROBE_FRAMES}, 0.0f), outR({PROBE_FRAMES}, 0.0f);
  float* in[2] = {{inL.data(), inR.data()}};
  float* out[2] = {{outL.data(), outR.data()}};
  if (!host.process(in, out, 2, {PROBE_FRAMES}, nullptr, 0)) return 3;
  host.stopProcessing();
  host.close();
  std::printf("first: %g\\n", outL[0]);
  return 0;
}}
''',
    }


def write_tree(base, files):
    for rel, text in files.items():
        path = os.path.join(base, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            f.write(text)


def build(src, out, core_file, log):
    env = dict(os.environ)
    env["GSDF_CORE_FILE"] = core_file
    env.pop("GSDF_CORE_DIR", None)
    for cmd in (["cmake", "-G", "Ninja", "-S", src, "-B", out, "-DCMAKE_BUILD_TYPE=Release"],
                ["cmake", "--build", out, "--target", "CoreScratch", "core_driver"]):
        r = subprocess.run(cmd, capture_output=True, text=True, env=env)
        with open(log, "a") as f:
            f.write(r.stdout + r.stderr)
        if r.returncode != 0:
            tail = "\n".join((r.stdout + r.stderr).strip().splitlines()[-15:])
            return f"`{' '.join(cmd[:3])}` failed ({r.returncode}):\n{tail}"
    return None


def driver(out):
    exe = os.path.join(out, "core_driver")
    r = subprocess.run([exe], capture_output=True, text=True)
    got = {}
    for line in r.stdout.splitlines():
        k, _, v = line.partition(": ")
        got[k] = v
    return r.returncode, got


def scratch_bundles(out):
    found = []
    for r, dirs, files in os.walk(out):
        dirs[:] = [d for d in dirs if d != "CMakeFiles"]
        for d in list(dirs):
            if d.startswith("CoreScratch") and d.endswith(BUNDLE_EXTS):
                found.append(os.path.join(r, d))
                dirs.remove(d)
    return found


def bundle_holds(bundle, needle):
    for r, _, files in os.walk(bundle):
        for name in files:
            p = os.path.join(r, name)
            if os.path.isfile(p) and not os.path.islink(p):
                with open(p, "rb") as f:
                    if needle in f.read():
                        return p
    return None


def name_in_tree(root, name):
    """Every tracked or untracked (not ignored) file of the GSDF tree that holds `name`."""
    hits = []
    r = subprocess.run(["git", "-C", root, "grep", "-l", "-F", "-I", name], capture_output=True, text=True)
    if r.returncode not in (0, 1):
        raise SystemExit(f"git grep failed: {r.stderr.strip()}")
    hits += r.stdout.split()
    r = subprocess.run(["git", "-C", root, "ls-files", "-z", "--others", "--exclude-standard"], capture_output=True)
    needle = name.encode()
    for rel in r.stdout.decode().split("\0"):
        p = os.path.join(root, rel)
        if rel and os.path.isfile(p) and not os.path.islink(p):
            with open(p, "rb") as f:
                if needle in f.read():
                    hits.append(rel)
    return hits


def check(root):
    fails = []

    def expect(ok, what):
        print(f"  {'ok' if ok else 'FAIL'}  {what}")
        if not ok:
            fails.append(what)

    sdk = os.path.join(root, "framework", "sdk")
    name = "c" + secrets.token_hex(8)  # a random name: no GSDF file can hold it by chance
    with tempfile.TemporaryDirectory() as t:
        core = os.path.join(t, name)
        write_tree(core, core_files(name))
        core_file = os.path.join(t, "core.json")
        with open(core_file, "w") as f:
            f.write('{\n  "name": "%s",\n  "path": "%s"\n}\n' % (name, core.replace("\\", "/")))
        src = os.path.join(t, "project")
        write_tree(src, project_files(name, sdk))
        log = os.path.join(t, "build.log")

        print("with the core")
        out = os.path.join(t, "with")
        err = build(src, out, core_file, log)
        expect(err is None, "the project builds with the core" + (f": {err}" if err else ""))
        if err is None:
            rc, got = driver(out)
            expect(rc == 0 and got.get("first") == "-0.5",
                   f"the core's flip ran in plugin.cpp (first: {got.get('first', '?')}, want -0.5)")

        print("with the core file pointing at nothing")
        out = os.path.join(t, "without")
        err = build(src, out, os.path.join(t, "no_core_here.json"), log)
        expect(err is None, "the project builds with no core" + (f": {err}" if err else ""))
        if err is None:
            rc, got = driver(out)
            expect(rc == 0 and got.get("first") == "0.5",
                   f"plugin.cpp without a core passes the input (first: {got.get('first', '?')}, want 0.5)")
            bundles = scratch_bundles(out)
            expect(len(bundles) >= 1, f"the CoreScratch bundle was built ({len(bundles)})")
            for b in bundles:
                hit = bundle_holds(b, name.encode())
                expect(hit is None, f"no byte of {os.path.basename(b)} holds the name" + (f" ({hit})" if hit else ""))

        print("GSDF never names it")
        hits = name_in_tree(root, name)
        expect(not hits, "the name is in no tracked or untracked GSDF file" + (f": {hits}" if hits else ""))
        deny = os.path.join(t, "deny.txt")
        with open(deny, "w") as f:
            f.write(name + "\n")
        env = dict(os.environ, GSDF_DENYLIST=deny)
        r = subprocess.run([sys.executable, os.path.join(HERE, "leakcheck.py"), "--repo", root], capture_output=True,
                           text=True, env=env)
        denied = [l for l in r.stdout.splitlines() if "denylist entry" in l]
        expect(not denied, "the leak check finds the name nowhere" + (f": {denied[:5]}" if denied else ""))
        expect(r.returncode == 0, "the leak check with the name denied passes" +
               ("" if r.returncode == 0 else ": " + (r.stdout + r.stderr).strip()[-400:]))
    print("core check " + ("passed" if not fails else f"FAILED ({len(fails)})"))
    return 1 if fails else 0


def self_test(root):
    name = "c" + secrets.token_hex(8)
    ok = not name_in_tree(root, name)
    print(f"  {'ok' if ok else 'FAIL'}  a fresh name is in no GSDF file")
    fd, planted = tempfile.mkstemp(prefix="core_selftest_", suffix=".txt", dir=HERE)
    try:
        with os.fdopen(fd, "w") as f:
            f.write(f"planted: {name}\n")
        hits = name_in_tree(root, name)
        caught = any(os.path.basename(planted) in h for h in hits)
        print(f"  {'ok' if caught else 'FAIL'}  the name in an untracked file fails the search: {hits}")
    finally:
        os.remove(planted)
    passed = ok and caught
    print("self-test " + ("passed" if passed else "FAILED"))
    return 0 if passed else 1


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default=os.path.dirname(os.path.dirname(HERE)))
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args(argv)
    root = os.path.abspath(a.root)
    return self_test(root) if a.self_test else check(root)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
