/* crash_win.c - the crash report, for every game's host.
 *
 * A crash prints, to stderr: the exception's code and address (the function and line where
 * dbghelp knows them, and always as exe+X for tools/crashaddr.py, since dbghelp doesn't read
 * zig's PDB for the exe itself), the game's frame, the callers up the frame pointers (clang keeps
 * them: -mframe-pointer=all), the address read or written and the registers. Hydro's original
 * reported a crash with the nearest Hydro.map label (Win_ReportException).
 *
 * Normal C conventions.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <stdio.h>
#include <string.h>

#include "port_sdl.h"

static const long *s_frame;

/* The function and source line at addr, through dbghelp. */
static void port_Symbolize(DWORD64 addr, char *out, size_t size)
{
    static int ready;
    union {
        SYMBOL_INFO info;
        char space[sizeof(SYMBOL_INFO) + 256];
    } sym;
    IMAGEHLP_LINE64 line;
    DWORD64 disp = 0;
    DWORD64 base;
    DWORD ldisp = 0;

    if (!ready) {
        SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
        ready = SymInitialize(GetCurrentProcess(), NULL, TRUE) ? 1 : -1;
    }
    base = (DWORD64)(size_t)GetModuleHandleA(NULL);
    snprintf(out, size, "exe+%X", (unsigned)(addr - base));
    if (ready < 0)
        return;
    memset(&sym, 0, sizeof(sym));
    sym.info.SizeOfStruct = sizeof(SYMBOL_INFO);
    sym.info.MaxNameLen = 255;
    if (!SymFromAddr(GetCurrentProcess(), addr, &disp, &sym.info))
        return;
    memset(&line, 0, sizeof(line));
    line.SizeOfStruct = sizeof(line);
    if (SymGetLineFromAddr64(GetCurrentProcess(), addr, &ldisp, &line))
        snprintf(out, size, "%s+0x%X (%s:%lu)", sym.info.Name, (unsigned)disp, line.FileName, line.LineNumber);
    else
        snprintf(out, size, "%s+0x%X", sym.info.Name, (unsigned)disp);
}

/* The callers above a frame, through the saved frame pointers, to stderr. */
void port_Backtrace(void *frame)
{
    char where[512];
    DWORD *fp = frame;
    int i;

    for (i = 0; i < 12 && fp != NULL && !IsBadReadPtr(fp, 8); i++) {
        port_Symbolize(fp[1], where, sizeof(where));
        fprintf(stderr, "port:   from %s\n", where);
        fp = (DWORD *)fp[0];
    }
    fflush(stderr);
}

static LONG WINAPI port_CrashFilter(EXCEPTION_POINTERS *info)
{
    EXCEPTION_RECORD *r = info->ExceptionRecord;
    CONTEXT *c = info->ContextRecord;
    unsigned int base = (unsigned int)GetModuleHandleA(NULL);
    unsigned int at = (unsigned int)r->ExceptionAddress;
    char where[512];

    port_Symbolize(at, where, sizeof(where));
    fflush(stdout);
    fprintf(stderr, "port: exception %08lX at %08X (exe+%X), frame %ld\nport:   in %s\n",
            r->ExceptionCode, at, at - base, s_frame ? *s_frame : -1L, where);
    port_Backtrace((void *)c->Ebp);
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
        fprintf(stderr, "port: %s %08lX\n", r->ExceptionInformation[0] ? "writing" : "reading",
                (unsigned long)r->ExceptionInformation[1]);
    fprintf(stderr, "port: eax %08lX ebx %08lX ecx %08lX edx %08lX esi %08lX edi %08lX ebp %08lX esp %08lX\n",
            c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
    fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* The unhandled-exception filter doesn't always get the crash (a library can install its own, or
   the fault can come where the filter isn't reached), so the fatal exception codes are reported
   first-chance as well, once. IsBadReadPtr's own faults, inside the backtrace, are left alone. */
static LONG WINAPI port_CrashVectored(EXCEPTION_POINTERS *info)
{
    static volatile LONG reported;

    switch (info->ExceptionRecord->ExceptionCode) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_STACK_OVERFLOW:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        if (InterlockedExchange(&reported, 1) == 0) {
            port_CrashFilter(info);
            InterlockedExchange(&reported, 2);
        }
        break;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void port_CrashInstall(const long *frame)
{
    s_frame = frame;
    SetUnhandledExceptionFilter(port_CrashFilter);
    AddVectoredExceptionHandler(1, port_CrashVectored);
}
