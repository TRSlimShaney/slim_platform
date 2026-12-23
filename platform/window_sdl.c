/* window_sdl.c - the game's window, for every game's host: made, tiled, in full screen or out of
 * it, and its pointer hidden as the original's.
 *
 * Full screen is the player's choice (port_WinSetScreen: --fullscreen, --window, a settings menu,
 * Alt+Enter through port_WindowEvent) or else what the game's display mode says
 * (port_SetFullscreen, port_gpu.h: Hydro's d3d_SetFullscreen; a game with no such mode says 0).
 * Full screen is SDL's desktop full screen: the picture is scaled into it (gl_sdl.c).
 *
 * Normal C conventions.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

#include <SDL.h>
#include <SDL_syswm.h>

#include "port_gpu.h"
#include "port_sdl.h"

static SDL_Window *s_window;
static HWND s_hwnd;
static int s_choice = -1;           /* the player's: 1 full screen, 0 window, -1 the mode's */
static int s_modeFullscreen;        /* the display mode's (port_SetFullscreen) */
static int s_tileIndex, s_tileCount;

SDL_Window *port_GetWindow(void)
{
    return s_window;
}

/* The hidden pointer is no cursor (SetCursor(NULL)), as the original's. SDL_ShowCursor(SDL_DISABLE)
   alone leaves a 32x32 colour cursor whose pixels are all zero, invisible only by its mask, which
   full screen can be shown as a black square that follows the mouse. SDL puts that cursor back on
   WM_SETCURSOR, which is answered here first, and when the mouse enters or the pointer is hidden,
   which port_WindowHidePointer follows. */
static WNDPROC s_cursorNextProc;

static LRESULT CALLBACK port_CursorProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_SETCURSOR && s_modeFullscreen && LOWORD(lParam) == HTCLIENT) {
        SetCursor(NULL);
        return TRUE;
    }
    return CallWindowProcW(s_cursorNextProc, hwnd, msg, wParam, lParam);
}

void port_WindowHidePointer(void)
{
    if (s_modeFullscreen && SDL_GetMouseFocus() == s_window && GetCursor() != NULL)
        SetCursor(NULL);
}

void port_WindowSetTile(int index, int count)
{
    s_tileIndex = index;
    s_tileCount = count;
}

/* --tile I:N: the window as the I-th of N on the main display's usable area (N 2: side by side;
   3 or 4: two by two; 5 or 6: three by two; 7 or 8: four by two; row by row), each as large as
   fits in its share at 4:3 with its frame. */
static void port_WindowTile(void)
{
    SDL_Rect r;
    int cols, rows, cw, ch, w, h, col, row;
    int top = 0, left = 0, bottom = 0, right = 0;

    if (!s_tileCount || SDL_GetDisplayUsableBounds(0, &r) != 0)
        return;
    cols = s_tileCount >= 7 ? 4 : s_tileCount >= 5 ? 3 : s_tileCount >= 2 ? 2 : 1;
    rows = s_tileCount >= 3 ? 2 : 1;
    if (SDL_GetWindowBordersSize(s_window, &top, &left, &bottom, &right) != 0)
        top = 31, left = right = bottom = 8;  /* Windows 10's usual frame, if SDL can't say yet */
    cw = r.w / cols;
    ch = r.h / rows;
    w = cw - left - right;
    h = ch - top - bottom;
    if (w * 3 > h * 4)
        w = h * 4 / 3;
    else
        h = w * 3 / 4;
    col = (s_tileIndex - 1) % cols;
    row = (s_tileIndex - 1) / cols;
    SDL_SetWindowSize(s_window, w, h);
    SDL_SetWindowPosition(s_window, r.x + col * cw + left + (cw - w - left - right) / 2,
                          r.y + row * ch + top + (ch - h - top - bottom) / 2);
}

SDL_Window *port_WindowOpen(const char *title)
{
    SDL_SysWMinfo info;

    s_window = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 640, 480,
                                SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (s_window == NULL)
        return NULL;
    port_WindowTile();
    SDL_VERSION(&info.version);
    if (SDL_GetWindowWMInfo(s_window, &info) && info.subsystem == SDL_SYSWM_WINDOWS)
        s_hwnd = info.info.win.window;
    if (s_hwnd != NULL)  /* W: SDL's window is Unicode */
        s_cursorNextProc = (WNDPROC)SetWindowLongPtrW(s_hwnd, GWLP_WNDPROC, (LONG_PTR)port_CursorProc);
    return s_window;
}

void *port_WindowHwnd(void)
{
    return s_hwnd;
}

void port_WindowClose(void)
{
    if (s_window)
        SDL_DestroyWindow(s_window);
    s_window = NULL;
    s_hwnd = NULL;
}

/* Puts the window in full screen or out of it, as the player's choice or else the display mode
   says. */
static void port_WindowApply(void)
{
    int on;

    if (s_window == NULL)
        return;
    on = s_choice >= 0 ? s_choice : s_modeFullscreen;
    SDL_ShowCursor(s_modeFullscreen ? SDL_DISABLE : SDL_ENABLE);
    port_WindowHidePointer();
    if (!(SDL_GetWindowFlags(s_window) & SDL_WINDOW_FULLSCREEN) == !on)
        return;
    if (SDL_SetWindowFullscreen(s_window, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) != 0)
        fprintf(stderr, "port: full screen %s: %s\n", on ? "on" : "off", SDL_GetError());
    else
        printf("port: %s\n", on ? "full screen" : "window");
}

int port_WinScreen(void)
{
    return s_choice;
}

void port_WinSetScreen(int choice)
{
    s_choice = choice > 0 ? 1 : choice == 0 ? 0 : -1;
    port_WindowApply();
}

void __cdecl port_SetFullscreen(int on)
{
    s_modeFullscreen = on != 0;
    port_WindowApply();
}

int port_WindowEvent(const SDL_Event *e)
{
    if (e->type == SDL_KEYDOWN && !e->key.repeat && (e->key.keysym.mod & KMOD_ALT) &&
        (e->key.keysym.scancode == SDL_SCANCODE_RETURN || e->key.keysym.scancode == SDL_SCANCODE_KP_ENTER)) {
        s_choice = !(SDL_GetWindowFlags(s_window) & SDL_WINDOW_FULLSCREEN);
        port_WindowApply();
        return 1;
    }
    return 0;
}

/* While the window is dragged or resized (or its system menu is open), Windows runs a message
   loop of its own and SDL's pump doesn't return until it ends, so the game stops: as the
   originals' do. A linked game can't stop, or the other units wait for its controls and drop it
   (Hydro's after 1.55 seconds: port_hydro/docs/port.md, "LAN play"), so while the game says it is
   linked (port_WindowModalHook's active) the port keeps stepping it from a timer inside that loop
   (its frame). Moved here from Port Hydro's win_sdl.c for Port Offroad. */
#define MODAL_TIMER 0x4854
static WNDPROC s_sdlWndProc;
static int s_inModal;     /* between WM_ENTERSIZEMOVE and WM_EXITSIZEMOVE (or the menu loop's) */
static int s_modalFrame;  /* in a frame run from the timer */
static int s_inWait;      /* in port_WindowWaitPump */
static int(__cdecl *s_modalActive)(void);
static void(__cdecl *s_modalStep)(void);

/* Called by the link's waits inside a frame (Hydro's net_link_PreWorkReceive and
   statemgr_RaceStartState's ready wait, Offroad's gamenet wait for controls): let Windows know the
   window is still answering. Events are only queued, for the next frame's pump. */
void port_WindowWaitPump(void)
{
    if (s_modalFrame || s_inWait)
        return;
    s_inWait = 1;
    SDL_PumpEvents();
    port_WindowHidePointer();
    s_inWait = 0;
}

static LRESULT CALLBACK port_ModalProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    static int dragging;
    static POINT grab;  /* the cursor's offset from the window's corner when the drag began */
    LRESULT r;
    POINT p;
    RECT rc;

    /* with the link down (Hydro's LAN MODE turned off, a lobby left), the window as SDL has it, Aero Snap
       and all; a drag or a move loop under way is seen out */
    if (!s_modalActive() && !dragging && !s_inModal)
        return CallWindowProcA(s_sdlWndProc, hwnd, msg, wParam, lParam);
    switch (msg) {
    case WM_NCLBUTTONDOWN:
        /* The title bar: the port moves the window itself, with the mouse captured, so Windows'
           move loop never runs and the game keeps its own loop at full speed. In that loop the
           frames only come from the timer, whose messages Windows delivers when nothing else is
           waiting: fewer than 30 a second while the mouse moves, and none at all while the title
           bar is held still (Windows sends WM_ENTERSIZEMOVE only once the mouse moves), so the
           unit fell behind the others (found with Hydro's play_local.cmd). The cost: no Aero Snap from a
           linked unit's title bar.
           Not handing the press on to SDL's procedure (and DefWindowProc) also skips the
           activation a click on the title bar makes there, so the window stayed inactive and
           SDL never had the keyboard: the keys did nothing until a click on the picture. So it's
           activated here first, which SDL sees (WM_ACTIVATE, WM_SETFOCUS) as any activation. */
        if (wParam == HTCAPTION && !IsZoomed(hwnd) && !(SDL_GetWindowFlags(port_GetWindow()) & SDL_WINDOW_FULLSCREEN)) {
            if (GetForegroundWindow() != hwnd)
                SetForegroundWindow(hwnd);
            GetCursorPos(&p);
            GetWindowRect(hwnd, &rc);
            grab.x = p.x - rc.left;
            grab.y = p.y - rc.top;
            dragging = 1;
            SetCapture(hwnd);
            return 0;
        }
        /* the frame's edges (a resize): Windows' loop, with the timer running from the press on,
           as Windows waits there too before WM_ENTERSIZEMOVE */
        if (s_inModal)
            break;
        s_inModal = 1;
        SetTimer(hwnd, MODAL_TIMER, 10, NULL);
        r = CallWindowProcA(s_sdlWndProc, hwnd, msg, wParam, lParam);
        s_inModal = 0;
        KillTimer(hwnd, MODAL_TIMER);
        return r;
    case WM_MOUSEMOVE:
        if (dragging) {
            GetCursorPos(&p);
            SetWindowPos(hwnd, NULL, p.x - grab.x, p.y - grab.y, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (dragging) {
            dragging = 0;
            ReleaseCapture();
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        dragging = 0;
        break;
    case WM_ENTERSIZEMOVE:
    case WM_ENTERMENULOOP:
        s_inModal = 1;
        SetTimer(hwnd, MODAL_TIMER, 10, NULL);
        printf("port: window move loop: linked, so the game keeps running\n");
        break;
    case WM_EXITSIZEMOVE:
    case WM_EXITMENULOOP:
        s_inModal = 0;
        KillTimer(hwnd, MODAL_TIMER);
        printf("port: window move loop ended\n");
        break;
    case WM_TIMER:
        if (wParam == MODAL_TIMER) {
            /* not inside a link wait (port_NetWaitPump): that frame isn't finished */
            if (s_inModal && !s_modalFrame && !s_inWait) {
                s_modalFrame = 1;
                s_modalStep();
                s_modalFrame = 0;
            }
            return 0;
        }
        break;
    }
    return CallWindowProcA(s_sdlWndProc, hwnd, msg, wParam, lParam);
}

/* 1 while a frame runs from inside Windows' move loop: the host's pump leaves the messages to it */
int port_WindowInModalFrame(void)
{
    return s_modalFrame;
}

/* port_ModalProc on the window, once, when the game says it is linked (now, or at a later call:
   a link that came up after start-up); it stays when the link goes down, and passes everything on */
void port_WindowModalHook(int(__cdecl *active)(void), void(__cdecl *frame)(void))
{
    s_modalActive = active;
    s_modalStep = frame;
    if (s_hwnd != NULL && s_sdlWndProc == NULL && active())
        s_sdlWndProc = (WNDPROC)SetWindowLongPtrA(s_hwnd, GWLP_WNDPROC, (LONG_PTR)port_ModalProc);
}
