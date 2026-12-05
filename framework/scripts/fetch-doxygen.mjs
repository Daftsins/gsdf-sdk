// SPDX-License-Identifier: Apache-2.0
// Fetch Doxygen for `npm run docs` on Windows and macOS, into sdk/tools/doxygen/.
//
//   npm run docs:fetch
//
// sdk/tools/ is gitignored and holds the other fetched binaries the gates use
// (clap-validator, pluginval); this puts doxygen(.exe) beside them, where
// scripts/docs.mjs looks first. Windows gets the release zip, macOS the release
// disk image (Doxygen.app's own binary, an x86_64 build that runs under Rosetta
// on Apple silicon). On Linux the package manager's doxygen is the one to use
// (`apt install doxygen`), and this script says so.
//
// ── Why 1.9.8, and why a hash ───────────────────────────────────────────────
//
// 1.9.8 is the doxygen Ubuntu 24.04 installs with apt, which is what CI runs
// `npm run docs` with. Doxygen's warnings change between releases -- a newer
// parser finds things an older one did not, and the other way round -- so a
// different version here would make the warning gate mean one thing on this
// machine and another in CI. Bump both together.
//
// The SHA-256 is of the official release file as downloaded from the doxygen
// GitHub releases (the zip on 2026-10-14, the macOS image on 2026-12-05). A version number is not integrity: a hash is.
// The download is refused, and nothing is unpacked, when it does not match.
import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const VERSION = "1.9.8";
const RELEASE = `https://github.com/doxygen/doxygen/releases/download/Release_${VERSION.replace(/\./g, "_")}/`;
// Per platform: the release file, its SHA-256 (measured on download, dated above), the binary it yields.
const PLATFORMS = {
  win32: {
    file: `doxygen-${VERSION}.windows.x64.bin.zip`,
    sha256: "03f98f585acee18df0575262feffccc8a93a5aeacd4ee8c21872aeef12532244",
    exe: "doxygen.exe",
  },
  darwin: {
    file: `Doxygen-${VERSION}.dmg`,
    sha256: "028d120e4baea55005c7ec1086bbbd56802730bcf80f99d730b56cbb5816f197",
    exe: "doxygen",
  },
};

const root = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const dest = join(root, "sdk", "tools", "doxygen");
const stamp = join(dest, "VERSION");
const plat = PLATFORMS[process.platform];

if (!plat) {
  console.log("fetch-doxygen: this fetches the Windows and macOS builds. Here, install doxygen " +
              `${VERSION} or later with the package manager (apt install doxygen) ` +
              "and `npm run docs` finds it on PATH.");
  process.exit(0);
}
const ZIP = plat.file, SHA256 = plat.sha256, URL_ = RELEASE + plat.file;
const exe = join(dest, plat.exe);

if (existsSync(exe) && existsSync(stamp) && readFileSync(stamp, "utf8").trim() === VERSION) {
  console.log(`fetch-doxygen: doxygen ${VERSION} is already in ${dest}`);
  process.exit(0);
}

console.log(`fetch-doxygen: downloading ${URL_}`);
const response = await fetch(URL_, { redirect: "follow" });
if (!response.ok) {
  console.error(`fetch-doxygen: HTTP ${response.status} for ${URL_}`);
  process.exit(1);
}
const bytes = Buffer.from(await response.arrayBuffer());
const got = createHash("sha256").update(bytes).digest("hex");
if (got !== SHA256) {
  console.error(`fetch-doxygen: SHA-256 mismatch for ${ZIP}\n  expected ${SHA256}\n  got      ${got}\n` +
                "Nothing was unpacked. If doxygen re-issued this release, check it by hand " +
                "and update SHA256 in this script.");
  process.exit(1);
}

// A clean directory: an older version's files left beside the new ones would
// be loaded by the new doxygen.exe (libclang.dll ships in the same zip).
rmSync(dest, { recursive: true, force: true });
mkdirSync(dest, { recursive: true });
const zipPath = join(dest, ZIP);
writeFileSync(zipPath, bytes);

let r;
if (process.platform === "darwin") {
  // Mount the image read-only and unlisted, copy the binary out, detach.
  const mount = join(dest, "mnt");
  mkdirSync(mount, { recursive: true });
  r = spawnSync("hdiutil", ["attach", "-nobrowse", "-readonly", "-mountpoint", mount, zipPath], { stdio: "inherit" });
  if (r.status === 0) {
    r = spawnSync("cp", [join(mount, "Doxygen.app", "Contents", "Resources", "doxygen"), exe], { stdio: "inherit" });
    spawnSync("hdiutil", ["detach", mount], { stdio: "inherit" });
  }
  rmSync(mount, { recursive: true, force: true });
} else {
  // Windows 10 and later ship bsdtar as System32\tar.exe, which reads zips.
  // Named by full path: Git for Windows puts GNU tar first on PATH, and GNU
  // tar does not.
  const tar = join(process.env.SystemRoot || "C:\\Windows", "System32", "tar.exe");
  r = existsSync(tar) ? spawnSync(tar, ["-xf", zipPath, "-C", dest], { stdio: "inherit" }) : { status: 1 };
  if (r.status !== 0) {
    r = spawnSync("powershell", ["-NoProfile", "-Command",
                                 `Expand-Archive -LiteralPath '${zipPath}' -DestinationPath '${dest}' -Force`],
                  { stdio: "inherit" });
  }
}
rmSync(zipPath, { force: true });
if (r.status !== 0 || !existsSync(exe)) {
  console.error(`fetch-doxygen: unpacking ${ZIP} did not produce ${exe}`);
  process.exit(1);
}
writeFileSync(stamp, VERSION + "\n");
console.log(`fetch-doxygen: doxygen ${VERSION} is in ${dest}`);
