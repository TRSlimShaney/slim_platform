"""Name the port's functions at crash addresses.

    python tools/crashaddr.py exe+6A099 [exe+1234 ...]   (offsets as the crash report prints)
    python tools/crashaddr.py --report build/scratch/run.err   (every exe+X in a saved report)
    python tools/crashaddr.py --data --report out.txt   (data addresses: the global or static
                                                              at or before each, as --rollback-test prints)

The port's crash report (port_hydro/host/win_sdl.c) prints addresses as offsets from the exe's load
address. zig's linker writes no map file, so this reads the procedures from the exe's PDB with
reccmp's cvdump and the section layout from the exe, and prints the function holding each offset.
"""
import argparse
import bisect
import glob
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # this folder
import pe  # noqa: E402

CVDUMP = os.path.join(os.path.dirname(sys.executable), "..", "Lib", "site-packages", "reccmp", "bin", "cvdump.exe")
PROC = re.compile(r"S_[GL]PROC32: \[([0-9A-F]{4}):([0-9A-F]{8})\], Cb: ([0-9A-F]{8}), Type:\s+\S+, (.+)$")
DATA = re.compile(r"S_[GL]DATA32: \[([0-9A-F]{4}):([0-9A-F]{8})\], Type:\s+.+?, (\S+)$")


def procedures(exe_path, pdb_path):
    """Sorted [(rva, size, name)]."""
    image = pe.Pe(exe_path)
    sec_rva = [va - image.base for _, va, _, _, _ in image.sections]
    out = subprocess.run([CVDUMP, "-s", pdb_path], capture_output=True, text=True, errors="replace").stdout
    procs = []
    for line in out.splitlines():
        m = PROC.search(line)
        if m:
            sec, off, size, name = int(m.group(1), 16), int(m.group(2), 16), int(m.group(3), 16), m.group(4).strip()
            procs.append((sec_rva[sec - 1] + off, size, name))
    return sorted(procs)


def data_symbols(exe_path, pdb_path):
    """Sorted [(rva, name)]: globals (cvdump -g) and file statics (-s)."""
    image = pe.Pe(exe_path)
    sec_rva = [va - image.base for _, va, _, _, _ in image.sections]
    syms = set()
    for flag in ("-g", "-s"):
        out = subprocess.run([CVDUMP, flag, pdb_path], capture_output=True, text=True, errors="replace").stdout
        for line in out.splitlines():
            m = DATA.search(line)
            if m and 0 < int(m.group(1), 16) <= len(sec_rva):
                syms.add((sec_rva[int(m.group(1), 16) - 1] + int(m.group(2), 16), m.group(3)))
    return sorted(syms)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("addrs", nargs="*", help="exe+HEX offsets (or plain hex)")
    ap.add_argument("--report", help="a saved crash report: look up every exe+HEX in it")
    ap.add_argument("--build", help="the build folder with the port_*.exe (default: the one under the current folder's build/)")
    ap.add_argument("--data", action="store_true", help="name data addresses instead of functions")
    args = ap.parse_args()
    where = [args.build] if args.build else ["build/*", "build/port/*"]  # where a port's build may be
    exe = next((e for w in where for e in sorted(glob.glob(os.path.join(w, "port_*.exe")))), None)
    if not exe:
        sys.exit("no port_*.exe in " + " or ".join(where) + ": run this from the port's folder, or give --build")

    addrs = list(args.addrs)
    if args.report:
        addrs += re.findall(r"exe\+[0-9A-Fa-f]+", open(args.report, errors="replace").read())
    if args.data:
        syms = data_symbols(exe, os.path.splitext(exe)[0] + ".pdb")
        starts = [s[0] for s in syms]
        for a in dict.fromkeys(addrs):
            rva = int(a.split("+")[-1], 16)
            i = bisect.bisect_right(starts, rva) - 1
            print(f"{a}: {syms[i][1]}+0x{rva - syms[i][0]:X}" if i >= 0 else f"{a}: (no symbol)")
        return
    procs = procedures(exe, os.path.splitext(exe)[0] + ".pdb")
    starts = [p[0] for p in procs]
    for a in addrs:
        rva = int(a.split("+")[-1], 16)
        i = bisect.bisect_right(starts, rva) - 1
        if i >= 0 and rva < procs[i][0] + procs[i][1]:
            print(f"{a}: {procs[i][2]}+0x{rva - procs[i][0]:X}")
        else:
            print(f"{a}: (no function)")


if __name__ == "__main__":
    main()
