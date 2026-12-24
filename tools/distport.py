"""The common part of each port's tools/make_dist.py: assemble the player's package, a folder and a 7z of it,
in the port's build/dist/, from its Release build. A port calls main() with its package:

  name       the package's folder and archive (PortHydro)
  root       the port's folder; its dist/ holds the player's own files
  build      the Release build's folder (build-release/hydro)
  exe        the port's program in it
  target     the CMake target --build makes
  password   the archive's
  from_repo  the files of dist/ that go in
  game_files the names, in lower case, that must never be in a package: the game's own files, what a run writes
  add_game   add_game(folder): the retail files a player adds, copied into a copy of the package
  check_args the port's arguments for --check's run ({work}: the folder it runs in)
  passed     passed(folder, text): whether that run, whose exit code was 0 and whose output is text, really ran

The package holds only what the projects make and the libraries' own files: the port's exe, htmaster.exe (the
lobby server), the DLLs, the licenses of the code in them (in licenses/), the port's from_repo files and
SHA256SUMS.txt. The archive has a password (AES-256, names too), which isn't a secret: the release notes give it.
Antivirus programs wrongly flagged a plain zip of the exe. Once unpacked, the files are ordinary ones that the
player's antivirus can scan, and SHA256SUMS.txt lets anyone check them. Making the archive needs 7-Zip's 7z.exe: on
PATH, in Program Files, or named by SEVENZIP.

--check copies the package and the retail files into build/dist/check/ and runs it for a few seconds on a hidden
desktop (hidden.py), so a package that won't start is caught before it's shared. The folder is deleted after a run
that passed.
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
# from the build, besides the port's exe: the libraries it loads and the lobby server
PROGRAMS = ["SDL2.dll", "OpenAL32.dll", "htmaster.exe"]
# from the build too: the licenses of the code in the programs (cmake/deps.cmake), in a folder of their own
LICENSES = ["SDL2-LICENSE.txt", "OpenAL32-COPYING.txt", "SMAA-LICENSE.txt", "libchdr-LICENSE.txt",
            "HydroThunderOnline-LICENSE.txt", "miniupnpc-LICENSE.txt", "miniz-LICENSE.txt",
            "zstd-LICENSE.txt", "mingw-w64-COPYING.txt"]
LICENSE_DIR = "licenses"


def find_7z():
    cands = [os.environ.get("SEVENZIP"), shutil.which("7z"), shutil.which("7za")]
    for env in ("ProgramFiles", "ProgramFiles(x86)", "ProgramW6432"):
        if os.environ.get(env):
            cands.append(os.path.join(os.environ[env], "7-Zip", "7z.exe"))
    for c in cands:
        if c and os.path.isfile(c):
            return c
    sys.exit("7z.exe not found (install 7-Zip, or set SEVENZIP to its 7z.exe)")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def assemble(g):
    dist, name, build = os.path.join(g["root"], "build", "dist"), g["name"], g["build"]
    out = os.path.join(dist, name)
    programs = [g["exe"]] + PROGRAMS
    missing = [n for n in programs + LICENSES if not os.path.isfile(os.path.join(build, n))]
    if missing:
        sys.exit(f"not in {build}: {', '.join(missing)} (--build builds it)")
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(os.path.join(out, LICENSE_DIR))
    for n in programs:
        shutil.copy2(os.path.join(build, n), out)
    for n in LICENSES:
        shutil.copy2(os.path.join(build, n), os.path.join(out, LICENSE_DIR))
    for n in g["from_repo"]:
        shutil.copy2(os.path.join(g["root"], "dist", n), out)
    files = []  # every file, by its path in the package
    for d, _, names in os.walk(out):
        for n in names:
            if n.lower() in g["game_files"]:
                sys.exit(f"{n} must not be in a package")
            files.append(os.path.relpath(os.path.join(d, n), out).replace(os.sep, "/"))
    with open(os.path.join(out, "SHA256SUMS.txt"), "w", newline="\r\n") as f:
        for n in sorted(files):
            f.write(f"{sha256(os.path.join(out, n))}  {n}\n")
    archive = os.path.join(dist, name + ".7z")
    if os.path.isfile(archive):
        os.remove(archive)
    sz, pw = find_7z(), "-p" + g["password"]
    subprocess.run([sz, "a", "-t7z", "-mx=9", "-mhe=on", pw, "-bso0", "-bsp0", archive, name], cwd=dist, check=True)
    subprocess.run([sz, "t", pw, "-bso0", "-bsp0", archive], check=True)  # opens with the password
    print(f"{out}\n{archive} ({os.path.getsize(archive) / 1e6:.1f} MB, password {g['password']})")
    return out


def check(g, pkg):
    """The package with the retail files, run on a hidden desktop."""
    dist = os.path.dirname(pkg)
    work, log = os.path.join(dist, "check"), os.path.join(dist, "check.log")
    if os.path.isdir(work):
        shutil.rmtree(work)
    shutil.copytree(pkg, work)
    g["add_game"](work)
    cmd = [sys.executable, os.path.join(HERE, "hidden.py"), "--timeout", "120", "--log", log, "--",
           os.path.join(work, g["exe"])] + [a.format(work=work) for a in g["check_args"]]
    rc = subprocess.run(cmd).returncode
    with open(log, errors="replace") as f:
        text = f.read()
    print(text[-600:])
    if rc != 0 or not g["passed"](work, text):
        sys.exit(f"the package didn't run (exit code {rc}; {log})")
    shutil.rmtree(work)  # it holds copies of the game's files
    print("check: the package starts and runs on the retail files")


def main(g, doc):
    ap = argparse.ArgumentParser(description=doc, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", action="store_true", help="build the Release port first (tools/build.py --config Release)")
    ap.add_argument("--check", action="store_true", help="run the package on the retail files")
    args = ap.parse_args()
    if args.build:
        subprocess.run([sys.executable, os.path.join(g["root"], "tools", "build.py"), "--config", "Release",
                        "--target", g["target"]], check=True)
    pkg = assemble(g)
    if args.check:
        check(g, pkg)
