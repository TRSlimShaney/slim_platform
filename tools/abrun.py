"""The common part of each port's tools/abcheck.py: the same scripted race on a reference build and on this one,
each on a hidden desktop, must give identical logs and an identical picture. A port calls main() with its game:
name, root (its folder), out (for the output), exe, frames, shot, log (the option), keys(frames), folder().
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def run(g, tag, exe, frames, shot):
    game, OUT = g["name"], g["out"]
    log = os.path.join(OUT, f"{game}_{tag}_log.txt")
    bmp = os.path.join(OUT, f"{game}_{tag}_{shot}.bmp")
    for f in (log, bmp):
        if os.path.exists(f):
            os.remove(f)
    folder = g["folder"]()
    if not os.path.isdir(folder):
        sys.exit(f"no {folder}: run tools/run_port.py --frames 1 once first")
    # Offroad's --shot is the last frame's (its --shot-at F:FILE, frame F of fewer)
    shotArg = ["--shot", f"{shot}:{bmp}"] if game == "hydro" else (
        ["--shot", bmp] if shot >= frames else ["--shot-at", f"{shot}:{bmp}"])
    cmd = [sys.executable, os.path.join(HERE, "hidden.py"), "--timeout", "600",
           "--log", os.path.join(OUT, f"{game}_{tag}.log"), "--", exe, "--game-dir", folder, "--config", "none",
           "--frames", str(frames), g["log"], log] + shotArg + g["keys"](frames)
    rc = subprocess.run(cmd).returncode
    if rc != 0 or not os.path.isfile(log) or not os.path.isfile(bmp):
        sys.exit(f"{tag}: the run failed (exit code {rc}; {os.path.join(OUT, f'{game}_{tag}.log')})")
    return open(log).read().splitlines(), open(bmp, "rb").read()


def main(g, doc):
    ap = argparse.ArgumentParser(description=doc, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ref", help=f"the reference exe (default: reference/port_{g['name']}.exe)")
    ap.add_argument("--frames", type=int)
    ap.add_argument("--shot", type=int)
    args = ap.parse_args()
    OUT = g["out"]
    ref = args.ref or os.path.join(g["root"], "reference", f"port_{g['name']}.exe")
    frames = args.frames or g["frames"]
    shot = args.shot or min(g["shot"], frames)
    if not os.path.isfile(ref):
        sys.exit(f"no reference exe {ref}")
    os.makedirs(OUT, exist_ok=True)
    a_log, a_shot = run(g, "ref", ref, frames, shot)
    b_log, b_shot = run(g, "here", g["exe"], frames, shot)
    ok = True
    what = "steps" if g["name"] == "hydro" else "race frames"
    if a_log != b_log:
        i = next(i for i, (x, y) in enumerate(zip(a_log + [None], b_log + [None])) if x != y)
        print(f"{what}: differ from line {i} ({len(a_log)} and {len(b_log)} lines)")
        ok = False
    elif not a_log:
        print(f"{what}: none logged (the race didn't start?)")
        ok = False
    else:
        print(f"{what}: {len(a_log)} identical")
    if a_shot != b_shot:
        print(f"shot at frame {shot}: differs")
        ok = False
    else:
        print(f"shot at frame {shot}: identical")
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)

