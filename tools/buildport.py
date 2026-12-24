"""Configure and build a port with zig, cmake and ninja from slim_platform's venv: each port's tools/build.py
calls main() with its own folder and help text."""
import argparse
import os
import shutil
import subprocess
import sys

SLIM = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # slim_platform
VENV = os.path.join(SLIM, ".venv")


def tool(*path):
    exe = os.path.join(VENV, *path)
    if not os.path.isfile(exe):
        sys.exit(f"no {exe}: set up slim_platform's venv first (its README.md)")
    return exe.replace("\\", "/")


def build_dir(root, config="RelWithDebInfo", target="x86-windows-gnu"):
    name = "build" if target == "x86-windows-gnu" else f"build-{target}"
    if config == "Release":
        name += "-release"
    return os.path.join(root, name)


def main(root, doc):
    ap = argparse.ArgumentParser(description=doc, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--zig-target", default="x86-windows-gnu", help="zig target triple (default x86-windows-gnu)")
    ap.add_argument("--config", default="RelWithDebInfo")
    ap.add_argument("--clean", action="store_true")
    ap.add_argument("--target", help="build only this CMake target")
    ap.add_argument("-D", dest="defs", action="append", default=[], metavar="NAME=VALUE",
                    help="a CMake cache entry (configures again)")
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()

    build = build_dir(root, args.config, args.zig_target)
    if args.clean and os.path.isdir(build):
        shutil.rmtree(build)
    cmake, ninja = tool("Scripts", "cmake.exe"), tool("Scripts", "ninja.exe")
    if args.defs or not os.path.isfile(os.path.join(build, "CMakeCache.txt")):
        subprocess.run([cmake, "-S", root, "-B", build, "-G", "Ninja",
                        f"-DCMAKE_MAKE_PROGRAM={ninja}",
                        f"-DCMAKE_TOOLCHAIN_FILE={os.path.join(SLIM, 'cmake', 'zig-toolchain.cmake')}",
                        f"-DZIG_EXE={tool('Lib', 'site-packages', 'ziglang', 'zig.exe')}", f"-DZIG_TARGET={args.zig_target}",
                        f"-DCMAKE_BUILD_TYPE={args.config}", "-DSLIM_PLATFORM_ROOT=" + SLIM.replace("\\", "/")] + [f"-D{d}" for d in args.defs], check=True)
    cmd = [cmake, "--build", build]
    if args.target:
        cmd += ["--target", args.target]
    if args.verbose:
        cmd += ["--", "-v"]
    sys.exit(subprocess.run(cmd).returncode)

