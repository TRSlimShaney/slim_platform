/* vblank_sdl.c - the display's vertical blank, for --fps vsync when the driver doesn't wait for it.
 *
 * A driver setting can override the swap interval the port asks for (gl_sdl.c): Radeon Enhanced
 * Sync, NVIDIA's Fast Sync, vsync forced off. Presents then return at once, the game draws as fast
 * as it can, and the display shows whichever frame finished last before each refresh. The frames
 * between steps are placed in time by the clock when they start (frame_port.c), so frames shown at
 * uneven moments move unevenly: a micro stutter, worst at the 30 Hz steps' rhythm (a step's frame
 * takes longer than the rest). frame_port.c notices (more frames shown a second than the monitor
 * refreshes) and from then on waits for the vertical blank itself before each frame, as vsync
 * would: each frame starts just after a refresh and has the whole period to be ready for the next.
 *
 * The wait is D3DKMTWaitForVerticalBlankEvent (gdi32; the Windows Driver Kit's documented
 * kernel-mode thunks) on the adapter and output showing the window's monitor, opened with
 * D3DKMTOpenAdapterFromHdc on a device context of that monitor, and opened again when the window
 * moves to another. If it can't be used, frame_port.c falls back to a timer at the refresh rate.
 */

#include <windows.h>
#include <string.h>

#include "port_sdl.h"
#include <SDL_syswm.h>

/* The thunks' arguments, as documented (D3DKMT_HANDLE is a UINT). */
typedef struct KmtOpenFromHdc {
    HDC hDc;
    UINT hAdapter;          /* out */
    LUID AdapterLuid;       /* out */
    UINT VidPnSourceId;     /* out: the output */
} KmtOpenFromHdc;

typedef struct KmtWaitVblank {
    UINT hAdapter;
    UINT hDevice;           /* 0: none */
    UINT VidPnSourceId;
} KmtWaitVblank;

typedef struct KmtClose {
    UINT hAdapter;
} KmtClose;

typedef LONG(APIENTRY *KmtOpenFn)(KmtOpenFromHdc *);
typedef LONG(APIENTRY *KmtWaitFn)(const KmtWaitVblank *);
typedef LONG(APIENTRY *KmtCloseFn)(const KmtClose *);

static KmtOpenFn s_open;
static KmtWaitFn s_wait;
static KmtCloseFn s_close;
static int s_loaded, s_broken;
static HMONITOR s_monitor;   /* the monitor the adapter was opened for */
static UINT s_adapter, s_source;

static HWND vb_window(void)
{
    SDL_SysWMinfo info;
    SDL_Window *w = port_GetWindow();

    SDL_VERSION(&info.version);
    if (w && SDL_GetWindowWMInfo(w, &info) && info.subsystem == SDL_SYSWM_WINDOWS)
        return info.info.win.window;
    return NULL;
}

static void vb_close(void)
{
    if (s_adapter && s_close) {
        KmtClose c;

        c.hAdapter = s_adapter;
        s_close(&c);
    }
    s_adapter = 0;
    s_monitor = NULL;
}

/* The adapter and output of the window's monitor, opened again if the window has moved. */
static int vb_open(void)
{
    HWND hwnd;
    HMONITOR m;
    MONITORINFOEXA mi;
    KmtOpenFromHdc o;
    HDC dc;

    if (!s_loaded) {
        HMODULE gdi = LoadLibraryA("gdi32.dll");

        s_loaded = 1;
        if (gdi) {
            s_open = (KmtOpenFn)(void *)GetProcAddress(gdi, "D3DKMTOpenAdapterFromHdc");
            s_wait = (KmtWaitFn)(void *)GetProcAddress(gdi, "D3DKMTWaitForVerticalBlankEvent");
            s_close = (KmtCloseFn)(void *)GetProcAddress(gdi, "D3DKMTCloseAdapter");
        }
    }
    if (s_broken || !s_open || !s_wait || !s_close || !(hwnd = vb_window()))
        return 0;
    m = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (s_adapter && m == s_monitor)
        return 1;
    vb_close();
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoA(m, (MONITORINFO *)&mi))
        return 0;
    dc = CreateDCA(mi.szDevice, NULL, NULL, NULL);
    if (!dc)
        return 0;
    memset(&o, 0, sizeof(o));
    o.hDc = dc;
    if (s_open(&o) == 0) {
        s_adapter = o.hAdapter;
        s_source = o.VidPnSourceId;
        s_monitor = m;
    }
    DeleteDC(dc);
    return s_adapter != 0;
}

int __cdecl port_VblankWait(void)
{
    KmtWaitVblank v;

    if (!vb_open())
        return 0;
    v.hAdapter = s_adapter;
    v.hDevice = 0;
    v.VidPnSourceId = s_source;
    if (s_wait(&v) != 0) {
        vb_close();
        s_broken = 1;  /* the timer from now on */
        return 0;
    }
    return 1;
}

int __cdecl port_DisplayHz(void)
{
    SDL_Window *w = port_GetWindow();
    SDL_DisplayMode mode;
    int i = w ? SDL_GetWindowDisplayIndex(w) : -1;

    if (i < 0 || SDL_GetCurrentDisplayMode(i, &mode) != 0)
        return 0;
    return mode.refresh_rate;
}
