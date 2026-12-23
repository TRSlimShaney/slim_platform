"""Run a command on a Windows desktop of its own, so the game's windows are never seen and never
take the focus or the screen from whoever is using the PC.

    python tools/hidden.py [--timeout S] [--log FILE] [--cwd DIR] [--env NAME=VALUE ...] [--audible] -- COMMAND ...

Everything the command starts runs on that desktop too (a tool such as fpscheck.py, and the ports
it runs). The port draws and presents there as usual (OpenGL renders to its own target; --shot and
--fps-shots work), and its keys come from --key scripts as they would anyway. Its output goes to
--log, or to this script's own output. Give the port absolute paths (--shot, --wav, logs): it works
from its game folder.

The command and its children are in a job: at --timeout seconds (default 600) all of them are
stopped and the exit code is 124, as with timeout(1). Otherwise the exit code is the command's.
The sound is silenced unless --audible (OpenAL Soft's null backend and SDL's dummy driver, as the
port's --audio auto|openal|sdl would otherwise play on the PC's speakers).

From Python: `hidden.run(cmd, log=None, timeout=600, env=None, cwd=None, audible=False)` returns the
exit code, or "watchdog".
"""
import argparse
import ctypes as C
import msvcrt
import os
import shutil
import subprocess
import sys
import time
from ctypes import wintypes as T

U = C.WinDLL("user32", use_last_error=True)
K = C.WinDLL("kernel32", use_last_error=True)

DESKTOP_ALL = 0x10000000          # GENERIC_ALL
STARTF_USESTDHANDLES = 0x100
CREATE_SUSPENDED = 0x4
CREATE_UNICODE_ENVIRONMENT = 0x400
CREATE_NO_WINDOW = 0x08000000
HANDLE_FLAG_INHERIT = 1
JOB_LIMIT_KILL_ON_CLOSE = 0x2000
JOB_EXTENDED_LIMITS = 9           # JobObjectExtendedLimitInformation
STD_OUTPUT, STD_ERROR = -11, -12
WAIT_OBJECT_0 = 0


class STARTUPINFO(C.Structure):
    _fields_ = [("cb", T.DWORD), ("lpReserved", T.LPWSTR), ("lpDesktop", T.LPWSTR), ("lpTitle", T.LPWSTR),
                ("dwX", T.DWORD), ("dwY", T.DWORD), ("dwXSize", T.DWORD), ("dwYSize", T.DWORD),
                ("dwXCountChars", T.DWORD), ("dwYCountChars", T.DWORD), ("dwFillAttribute", T.DWORD),
                ("dwFlags", T.DWORD), ("wShowWindow", T.WORD), ("cbReserved2", T.WORD), ("lpReserved2", C.c_void_p),
                ("hStdInput", T.HANDLE), ("hStdOutput", T.HANDLE), ("hStdError", T.HANDLE)]


class PROCESS_INFORMATION(C.Structure):
    _fields_ = [("hProcess", T.HANDLE), ("hThread", T.HANDLE), ("dwProcessId", T.DWORD), ("dwThreadId", T.DWORD)]


class IO_COUNTERS(C.Structure):
    _fields_ = [(n, C.c_ulonglong) for n in ("r", "w", "o", "rb", "wb", "ob")]


class BASIC_LIMITS(C.Structure):
    _fields_ = [("PerProcessUserTimeLimit", C.c_longlong), ("PerJobUserTimeLimit", C.c_longlong),
                ("LimitFlags", T.DWORD), ("MinimumWorkingSetSize", C.c_size_t), ("MaximumWorkingSetSize", C.c_size_t),
                ("ActiveProcessLimit", T.DWORD), ("Affinity", C.c_size_t), ("PriorityClass", T.DWORD),
                ("SchedulingClass", T.DWORD)]


class EXTENDED_LIMITS(C.Structure):
    _fields_ = [("BasicLimitInformation", BASIC_LIMITS), ("IoInfo", IO_COUNTERS), ("ProcessMemoryLimit", C.c_size_t),
                ("JobMemoryLimit", C.c_size_t), ("PeakProcessMemoryUsed", C.c_size_t),
                ("PeakJobMemoryUsed", C.c_size_t)]


U.CreateDesktopW.restype = T.HANDLE
U.CreateDesktopW.argtypes = [T.LPCWSTR, C.c_void_p, C.c_void_p, T.DWORD, T.DWORD, C.c_void_p]
U.CloseDesktop.argtypes = [T.HANDLE]
K.CreateProcessW.argtypes = [T.LPCWSTR, T.LPWSTR, C.c_void_p, C.c_void_p, T.BOOL, T.DWORD, C.c_void_p, T.LPCWSTR,
                             C.POINTER(STARTUPINFO), C.POINTER(PROCESS_INFORMATION)]
K.CreateJobObjectW.restype = T.HANDLE
K.CreateJobObjectW.argtypes = [C.c_void_p, T.LPCWSTR]
K.SetInformationJobObject.argtypes = [T.HANDLE, C.c_int, C.c_void_p, T.DWORD]
K.AssignProcessToJobObject.argtypes = [T.HANDLE, T.HANDLE]
K.TerminateJobObject.argtypes = [T.HANDLE, T.UINT]
K.ResumeThread.argtypes = [T.HANDLE]
K.WaitForSingleObject.argtypes = [T.HANDLE, T.DWORD]
K.GetExitCodeProcess.argtypes = [T.HANDLE, C.POINTER(T.DWORD)]
K.CloseHandle.argtypes = [T.HANDLE]
K.SetHandleInformation.argtypes = [T.HANDLE, T.DWORD, T.DWORD]
K.GetStdHandle.restype = T.HANDLE
K.GetStdHandle.argtypes = [T.DWORD]


def _check(ok):
    if not ok:
        raise C.WinError(C.get_last_error())
    return ok


def _environment(env, audible):
    e = dict(os.environ)
    if not audible:
        e.update(ALSOFT_DRIVERS="null", SDL_AUDIODRIVER="dummy")
    e.update(env or {})
    # sorted by name, ignoring case, as Windows keeps an environment block
    block = "".join(f"{k}={v}\0" for k, v in sorted(e.items(), key=lambda kv: kv[0].upper())) + "\0"
    return C.create_unicode_buffer(block, len(block))


def run(cmd, log=None, timeout=600, env=None, cwd=None, audible=False):
    """Run cmd (a list) on a desktop of its own; its exit code, or "watchdog" after timeout seconds."""
    name = f"hydro_hidden_{os.getpid()}_{time.monotonic_ns()}"
    desk = _check(U.CreateDesktopW(name, None, None, 0, DESKTOP_ALL, None))
    job = None
    out = open(log, "wb") if log else None
    try:
        if out:
            handle_out = handle_err = msvcrt.get_osfhandle(out.fileno())
        else:
            sys.stdout.flush()
            sys.stderr.flush()
            handle_out, handle_err = K.GetStdHandle(STD_OUTPUT), K.GetStdHandle(STD_ERROR)
        for h in {handle_out, handle_err}:
            if h:
                K.SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)
        job = _check(K.CreateJobObjectW(None, None))
        limits = EXTENDED_LIMITS()
        limits.BasicLimitInformation.LimitFlags = JOB_LIMIT_KILL_ON_CLOSE
        _check(K.SetInformationJobObject(job, JOB_EXTENDED_LIMITS, C.byref(limits), C.sizeof(limits)))

        si, pi = STARTUPINFO(), PROCESS_INFORMATION()
        si.cb = C.sizeof(si)
        si.lpDesktop = name
        si.dwFlags = STARTF_USESTDHANDLES
        si.hStdOutput, si.hStdError = handle_out, handle_err
        cmd = [str(c) for c in cmd]
        # the program as a full path: CreateProcess doesn't take a relative one written with '/'
        found = cmd[0] if os.path.isfile(cmd[0]) else shutil.which(cmd[0])
        if not found:
            raise FileNotFoundError(cmd[0])
        cmd[0] = os.path.abspath(found)
        line = C.create_unicode_buffer(subprocess.list2cmdline(cmd))
        block = _environment(env, audible)
        _check(K.CreateProcessW(None, line, None, None, True,
                                CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW,
                                block, cwd, C.byref(si), C.byref(pi)))
        try:
            _check(K.AssignProcessToJobObject(job, pi.hProcess))
            K.ResumeThread(pi.hThread)
            if K.WaitForSingleObject(pi.hProcess, int(timeout * 1000)) != WAIT_OBJECT_0:
                K.TerminateJobObject(job, 1)
                return "watchdog"
            code = T.DWORD()
            K.GetExitCodeProcess(pi.hProcess, C.byref(code))
            return code.value
        finally:
            K.CloseHandle(pi.hProcess)
            K.CloseHandle(pi.hThread)
    finally:
        if job:
            K.CloseHandle(job)  # stops anything the command left running (kill on close)
        if out:
            out.close()
        U.CloseDesktop(desk)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--timeout", type=float, default=600, help="seconds before the command is stopped (default 600)")
    ap.add_argument("--log", help="write the command's output here")
    ap.add_argument("--cwd", help="the command's working directory")
    ap.add_argument("--env", action="append", default=[], metavar="NAME=VALUE", help="set in the command's environment")
    ap.add_argument("--audible", action="store_true", help="leave the sound on")
    ap.add_argument("command", nargs=argparse.REMAINDER, help="-- then the command and its arguments")
    args = ap.parse_args()
    cmd = args.command[1:] if args.command[:1] == ["--"] else args.command
    if not cmd:
        ap.error("no command (put it after --)")
    env = dict(e.split("=", 1) for e in args.env)
    rc = run(cmd, args.log, args.timeout, env, args.cwd, args.audible)
    if rc == "watchdog":
        print(f"hidden.py: stopped after {args.timeout:g} s", file=sys.stderr)
        return 124
    return rc


if __name__ == "__main__":
    sys.exit(main())
