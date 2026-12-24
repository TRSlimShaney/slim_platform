/* menu.c - the platform's menu (port_menu.h): pages of settings (port_config.h) and actions over
 * the game's picture, the same in every game.
 *
 * Input: the keyboard through port_InputMenuKey (so the key script works it too), a game
 * controller through port_PadMenuRaw (a virtual one's too), the mouse through port_MenuEvent.
 * Drawn through gl_sdl.c's overlay at the window's own pixels, its text from font_win.c.
 *
 * Normal C conventions.
 */
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "port_sdl.h"
#include "port_input.h"
#include "port_config.h"
#include "port_menu.h"
#include "port_font.h"
#include "port_text.h"
#include "scalefx_game.h"  /* SCALEFX_WATERMARK */

#define VK_BACK_ 0x08
#define VK_RETURN_ 0x0D
#define VK_ESCAPE_ 0x1B
#define VK_LEFT_ 0x25
#define VK_UP_ 0x26
#define VK_RIGHT_ 0x27
#define VK_DOWN_ 0x28
#define VK_F1_ 0x70

#define MAX_ROWS 16    /* rows shown at once; a longer page scrolls */
#define MAX_BUILT 256  /* a built page's items at most */
#define REPEAT_FIRST 400  /* ms a held direction waits before it repeats */
#define REPEAT_NEXT 120

static const PortMenuGame *s_game;
static int s_open;
static int s_page, s_row;
static int s_stack[8], s_stackRows[8], s_depth;
static unsigned int s_padLast;
static unsigned int s_repeatAt;
static int s_waitKey;  /* a key binding's row waits for its key (PortMenuItem.bindKey) */
static int s_waitFirst;  /* the wait's first pass, for bindWait */
static int s_typing;   /* a typed setting's row is being typed (port_text.h) */
static char s_typed[64];
static unsigned int s_badUntil;  /* the line under says the item's bad note until then */
static PortFont s_font, s_title, s_small;
static PortMenuItem s_built[MAX_BUILT];  /* a built page's items (PortMenuPage.build) */
static int s_builtCount;
static int s_top;  /* the first row shown */
static char s_say[64];
static unsigned int s_sayUntil;
static PortMenuItem s_picked;  /* the cursor's item before a build */
static int s_hasPicked;
static int s_moved;  /* the cursor moved since the page opened (PortMenuItem.prefer) */
static int s_want;   /* port_MenuPickNext asked: */
static void(__cdecl *s_wantStep)(int, int);
static int s_wantArg;

/* the rows as last drawn, in window pixels, for the mouse */
static struct {
    float y0, y1, xValue;
} s_rowRect[MAX_ROWS];
static float s_rowX0, s_rowX1;
static int s_rowsDrawn;

static void menu_Draw(int x, int y, int w, int h);
static void menu_Overlay(int x, int y, int w, int h);

const char *__cdecl port_WatermarkText(void)
{
    return SCALEFX_WATERMARK;
}

/* the overlay (gl_sdl.c): the watermark when the platform draws it, the menu while it's open;
   none otherwise, so the shots stay the game's own picture */
static void menu_SetOverlay(void)
{
    port_GpuSetOverlay(!SCALEFX_WATERMARK_OWN || s_open ? menu_Overlay : NULL);
}

void __cdecl port_MenuRegister(const PortMenuGame *game)
{
    s_game = game;
    menu_SetOverlay();
}

int __cdecl port_MenuIsOpen(void)
{
    return s_open;
}

static const PortMenuPage *menu_Page(void)
{
    return &s_game->pages[s_page];
}

/* a built page's items again (each pass, and as a page opens) */
static const PortMenuItem *menu_Item(int row);
static int menu_Selectable(int row);
static int menu_Rows(void);

static int menu_Same(const PortMenuItem *a, const PortMenuItem *b)
{
    if (a->setting != b->setting || a->page != b->page || a->action != b->action || a->step != b->step ||
        a->text != b->text || a->typed != b->typed || a->arg != b->arg)
        return 0;
    if (a->setting >= 0 || a->page || a->action || a->step || a->typed)
        return 1;
    return a->label == b->label || (a->label && b->label && !strcmp(a->label, b->label));
}

/* a built page's items again (each pass, and as a page opens); the cursor stays on its item, or
   goes to a preferred one until moved */
static void menu_Refresh(void)
{
    const PortMenuPage *page = menu_Page();
    const PortMenuItem *it = menu_Item(s_row);
    int r, onBack = s_row == menu_Rows() - 1;

    s_hasPicked = it != NULL;
    if (it)
        s_picked = *it;
    if (!page->build)
        return;
    memset(s_built, 0, sizeof(s_built));
    s_builtCount = page->build(s_built, MAX_BUILT);
    if (s_builtCount < 0)
        s_builtCount = 0;
    if (s_builtCount > MAX_BUILT)
        s_builtCount = MAX_BUILT;
    if (s_want) {
        s_want = 0;
        s_row = s_builtCount;  /* the back row, unless it's there */
        for (r = 0; r < s_builtCount; r++) {
            if (s_wantStep && s_built[r].step == s_wantStep && s_built[r].arg == s_wantArg && menu_Selectable(r)) {
                s_row = r;
                break;
            }
        }
        return;
    }
    if (!s_moved) {
        for (r = 0; r < s_builtCount; r++) {
            if (s_built[r].prefer && menu_Selectable(r)) {
                s_row = r;
                return;
            }
        }
    }
    if (onBack) {
        s_row = s_builtCount;
        return;
    }
    if (s_hasPicked) {
        for (r = 0; r < s_builtCount; r++) {
            if (menu_Same(&s_built[r], &s_picked) && menu_Selectable(r)) {
                s_row = r;
                return;
            }
        }
        /* its item went: the preferred one, or the back row */
        for (r = 0; r < s_builtCount; r++) {
            if (s_built[r].prefer && menu_Selectable(r)) {
                s_row = r;
                return;
            }
        }
        s_row = s_builtCount;
    }
}

void __cdecl port_MenuPickNext(void(__cdecl *step)(int arg, int dir), int arg)
{
    s_want = 1;
    s_wantStep = step;
    s_wantArg = arg;
}

const PortMenuItem *__cdecl port_MenuPicked(void)
{
    return s_open && s_hasPicked ? &s_picked : NULL;
}

int __cdecl port_MenuPage(void)
{
    return s_open ? s_page : -1;
}

static int menu_Count(void)
{
    return menu_Page()->build ? s_builtCount : menu_Page()->count;
}

/* rows: the page's items, then BACK (CLOSE on the first page) */
static int menu_Rows(void)
{
    return menu_Count() + 1;
}

static const PortMenuItem *menu_Item(int row)
{
    if (row < 0 || row >= menu_Count())
        return NULL;
    return menu_Page()->build ? &s_built[row] : &menu_Page()->items[row];
}

static int menu_Selectable(int row)
{
    const PortMenuItem *it = menu_Item(row);

    if (!it)
        return row == menu_Count();
    if (!it->label || it->line)
        return 0;
    return it->setting < 0 || port_SettingAvailable(it->setting);
}

static void menu_Sound(int what)
{
    if (s_game->sound)
        s_game->sound(what);
}

static void menu_Move(int dir)
{
    int n = menu_Rows(), row = s_row < 0 && dir < 0 ? 0 : s_row, k;

    for (k = 0; k < n; k++) {
        row = (row + dir + n) % n;
        if (menu_Selectable(row)) {
            s_row = row;
            return;
        }
    }
}

/* a value's text: a setting's, or the game's own */
static const char *menu_Value(const PortMenuItem *it)
{
    if (it->type && it->setting >= 0 && !port_SettingSaved(it->setting)[0])
        return it->empty;
    if (it->setting >= 0)
        return port_SettingText(it->setting);
    if (it->text)
        return it->text(it->arg);
    return NULL;
}

static void menu_Draw(int x, int y, int w, int h);

void __cdecl port_MenuSay(const char *text)
{
    snprintf(s_say, sizeof(s_say), "%s", text ? text : "");
    s_sayUntil = SDL_GetTicks() + 2000;
}

/* page p opened, the cursor on its first row that can be picked */
static void menu_Enter(int p)
{
    s_page = p;
    s_top = 0;
    s_moved = 0;
    s_hasPicked = 0;
    s_want = 0;
    s_row = -1;
    s_say[0] = 0;
    if (s_game->pages[p].enter)
        s_game->pages[p].enter();
    menu_Refresh();
    s_row = -1;
    if (s_game->pages[p].startOnBack)
        s_row = menu_Count();
    else
        menu_Move(1);
}

/* what opens and closes it on a game controller: Guide, or Start pressed with Back held (Back
   reaches the game first: in Offroad it pauses the race, under the menu) */
static int menu_PadToggle(unsigned int pad, unsigned int down)
{
    return (down & PORT_PAD_GUIDE) || ((down & PORT_PAD_START) && (pad & PORT_PAD_BACK));
}

void __cdecl port_MenuShow(int open)
{
    open = open != 0;
    if (!s_game || open == s_open)
        return;
    s_open = open;
    if (open) {
        s_depth = 0;
        menu_Enter(0);
        s_padLast = port_PadMenuRaw(1);  /* what opened it isn't a press in it */
        s_waitKey = 0;
        s_typing = 0;
        port_InputMenuClear();
        port_InputHold(1);
        menu_SetOverlay();
        menu_Sound(PORT_MENU_SOUND_OPEN);
        printf("port: menu open\n");
    } else {
        if (s_typing)
            port_TextEnd();
        s_typing = 0;
        menu_SetOverlay();
        port_InputHold(0);
        printf("port: menu closed\n");
    }
    if (s_game->opened)
        s_game->opened(open);
}

void __cdecl port_MenuOpenPage(int page, int overFirst)
{
    if (!s_game || page < 0 || page >= s_game->count)
        return;
    if (!s_open)
        port_MenuShow(1);
    if (s_typing)
        port_TextEnd();
    s_typing = 0;
    s_waitKey = 0;
    s_depth = 0;
    if (page != 0 && overFirst) {
        /* over the first page, as if opened from it: Back goes there */
        menu_Enter(0);
        s_stack[0] = 0;
        s_stackRows[0] = s_row;
        s_depth = 1;
    }
    menu_Enter(page);
}

static void menu_Back(void)
{
    if (menu_Page()->onBack && menu_Page()->onBack()) {
        menu_Sound(PORT_MENU_SOUND_MOVE);
        return;
    }
    menu_Sound(PORT_MENU_SOUND_BACK);
    if (s_depth == 0) {
        port_MenuShow(0);
        return;
    }
    s_depth--;
    s_page = s_stack[s_depth];
    s_top = 0;
    menu_Refresh();
    s_row = s_stackRows[s_depth];
    if (!menu_Selectable(s_row))
        menu_Move(1);
}

static void menu_TypeBegin(const PortMenuItem *it, const char *text)
{
    if (!text)
        text = "";
    if (it->type == PORT_MENU_TYPE_NAME)
        port_TextBeginName(text, it->typeMax);
    else if (it->type == PORT_MENU_TYPE_SECRET)
        port_TextBeginSecret(it->typeMax);
    else
        port_TextBegin(text, it->typeMax);
    s_typing = 1;
    s_typed[0] = 0;
    menu_Sound(PORT_MENU_SOUND_ACCEPT);
}

/* the typing's end: Enter keeps what's typed if the setting takes it */
static void menu_Type(void)
{
    const PortMenuItem *it = menu_Item(s_row);
    int r = port_TextPoll(s_typed, sizeof(s_typed));
    size_t n;

    if (r == 0)
        return;
    s_typing = 0;
    if (r < 0 || !it)
        return;
    n = strlen(s_typed);
    while (n > 0 && s_typed[n - 1] == ' ')
        s_typed[--n] = 0;  /* a name's trailing spaces */
    if (it->setting >= 0 ? port_SettingSetText(it->setting, s_typed) : it->typed && it->typed(it->arg, s_typed)) {
        menu_Sound(PORT_MENU_SOUND_MOVE);
    } else {
        s_badUntil = SDL_GetTicks() + 1500;
        menu_TypeBegin(it, s_typed);  /* again, to put right */
    }
}

/* Enter, A or a click: dir 0; left and right: -1, +1 (values only) */
static void menu_Choose(int dir)
{
    const PortMenuItem *it = menu_Item(s_row);

    if (!it) {
        if (dir == 0)
            menu_Back();
        return;
    }
    if (!it->label)
        return;
    if (it->type && it->setting < 0) {
        if (dir == 0)
            menu_TypeBegin(it, it->type == PORT_MENU_TYPE_SECRET || !it->text ? "" : it->text(it->arg));
    } else if (it->type && it->setting >= 0) {
        if (dir == 0 && port_SettingAvailable(it->setting))
            menu_TypeBegin(it, port_SettingSaved(it->setting));
    } else if (it->setting >= 0) {
        if (port_SettingAvailable(it->setting)) {
            port_SettingStep(it->setting, dir);
            menu_Sound(dir ? PORT_MENU_SOUND_MOVE : PORT_MENU_SOUND_ACCEPT);
        }
    } else if (it->bindKey && dir == 0) {
        s_waitKey = 1;
        s_waitFirst = 1;
        menu_Sound(PORT_MENU_SOUND_ACCEPT);
    } else if (it->step) {
        if (dir && it->enterOnly)
            return;
        it->step(it->arg, dir);
        menu_Sound(dir ? PORT_MENU_SOUND_MOVE : PORT_MENU_SOUND_ACCEPT);
    } else if (dir != 0) {
        return;
    } else if (it->page > 0 && it->page < s_game->count && s_depth < 8) {
        menu_Sound(PORT_MENU_SOUND_ACCEPT);
        s_stack[s_depth] = s_page;
        s_stackRows[s_depth] = s_row;
        s_depth++;
        menu_Enter(it->page);
    } else if (it->action) {
        menu_Sound(PORT_MENU_SOUND_ACCEPT);
        port_MenuShow(0);
        it->action();
    }
}

/* a key binding's wait: Esc cancels; F1 is the menu's; any other key is offered to the game, and
   a button pressed to bindWait */
static void menu_WaitKey(void)
{
    const PortMenuItem *it = menu_Item(s_row);
    int vk = 0, first = s_waitFirst;

    s_waitFirst = 0;
    if (!it || !it->bindKey || port_InputMenuKey(VK_ESCAPE_)) {
        s_waitKey = 0;
        return;
    }
    while ((vk = port_InputMenuAnyKey(vk)) != 0) {
        if (vk != VK_F1_ && it->bindKey(it->arg, vk)) {
            s_waitKey = 0;
            menu_Sound(PORT_MENU_SOUND_ACCEPT);
            return;
        }
    }
    if (it->bindWait && it->bindWait(it->arg, first)) {
        s_waitKey = 0;
        menu_Sound(PORT_MENU_SOUND_ACCEPT);
    }
}

int __cdecl port_MenuFrame(void)
{
    unsigned int pad, down, now = SDL_GetTicks();

    if (!s_game)
        return 0;
    if (s_open && !s_typing) {
        menu_Refresh();
        if (!menu_Selectable(s_row))
            menu_Move(1);  /* the row went (a built page) */
    }
    pad = port_PadMenuRaw(1);
    down = pad & ~s_padLast;
    s_padLast = pad;
    if (!s_open) {
        if (port_InputMenuKey(VK_F1_) || menu_PadToggle(pad, down))
            port_MenuShow(1);
        port_InputMenuClear();
        return s_open;
    }
    if (s_typing) {
        menu_Type();  /* the keys are the typing's */
        port_InputMenuClear();
        s_padLast = pad;
        return s_open;
    }
    if (s_waitKey) {
        menu_WaitKey();
        port_InputMenuClear();
        return s_open;
    }
    {
        const PortMenuItem *it = menu_Item(s_row);

        if (it && it->bindPoll) {
            it->bindPoll(it->arg);           /* a button pressed binds */
            down &= ~(PORT_PAD_A | PORT_PAD_B);  /* A and B are the game's to bind here */
        }
    }
    /* a direction held repeats */
    if (pad & (PORT_PAD_UP | PORT_PAD_DOWN | PORT_PAD_LEFT | PORT_PAD_RIGHT)) {
        if (down & (PORT_PAD_UP | PORT_PAD_DOWN | PORT_PAD_LEFT | PORT_PAD_RIGHT))
            s_repeatAt = now + REPEAT_FIRST;
        else if ((int)(now - s_repeatAt) >= 0) {
            down |= pad & (PORT_PAD_UP | PORT_PAD_DOWN | PORT_PAD_LEFT | PORT_PAD_RIGHT);
            s_repeatAt = now + REPEAT_NEXT;
        }
    }
    if (port_InputMenuKey(VK_F1_) || menu_PadToggle(pad, down)) {
        port_MenuShow(0);
    } else if (port_InputMenuKey(VK_ESCAPE_) | port_InputMenuKey(VK_BACK_) | !!(down & PORT_PAD_B) |
               !!((down & PORT_PAD_START) && !(pad & PORT_PAD_BACK))) {
        menu_Back();
    } else {
        int row = s_row;

        if (port_InputMenuKey(VK_UP_) | !!(down & PORT_PAD_UP))
            menu_Move(-1);
        if (port_InputMenuKey(VK_DOWN_) | !!(down & PORT_PAD_DOWN))
            menu_Move(1);
        if (s_row != row) {
            menu_Sound(PORT_MENU_SOUND_MOVE);
            s_moved = 1;
        }
        if (port_InputMenuKey(VK_LEFT_) | !!(down & PORT_PAD_LEFT))
            menu_Choose(-1);
        if (port_InputMenuKey(VK_RIGHT_) | !!(down & PORT_PAD_RIGHT))
            menu_Choose(1);
        if (s_open && (port_InputMenuKey(VK_RETURN_) | !!(down & PORT_PAD_A)))
            menu_Choose(0);
    }
    port_InputMenuClear();
    return s_open;
}

/* the mouse: hovering picks a row, the left button chooses (on a setting's value, a step on),
   the right button steps a setting back */
int port_MenuEvent(const SDL_Event *e)
{
    int ww, wh, dw, dh, row;
    float mx, my;

    if (!s_open)
        return 0;
    if (e->type != SDL_MOUSEMOTION && e->type != SDL_MOUSEBUTTONDOWN && e->type != SDL_MOUSEBUTTONUP &&
        e->type != SDL_MOUSEWHEEL)
        return 0;
    if (e->type == SDL_MOUSEBUTTONUP)
        return 1;
    if (e->type == SDL_MOUSEWHEEL) {
        menu_Move(e->wheel.y > 0 ? -1 : 1);
        return 1;
    }
    SDL_GetWindowSize(port_GetWindow(), &ww, &wh);
    SDL_GL_GetDrawableSize(port_GetWindow(), &dw, &dh);
    mx = (e->type == SDL_MOUSEMOTION ? e->motion.x : e->button.x) * (float)dw / (ww ? ww : 1);
    my = (e->type == SDL_MOUSEMOTION ? e->motion.y : e->button.y) * (float)dh / (wh ? wh : 1);
    if (mx < s_rowX0 || mx > s_rowX1)
        return 1;
    for (row = 0; row < s_rowsDrawn; row++) {
        if (my >= s_rowRect[row].y0 && my < s_rowRect[row].y1 && menu_Selectable(s_top + row))
            break;
    }
    if (row == s_rowsDrawn)
        return 1;
    row += s_top;
    if (row != s_row)
        s_moved = 1;
    s_row = row;
    if (e->type == SDL_MOUSEBUTTONDOWN) {
        const PortMenuItem *it = menu_Item(row);
        int value = it && !it->type && !it->enterOnly &&
                    (it->setting >= 0 || (it->step && it->text && !it->bindKey && !it->bindPoll));
        int onValue = value && mx >= s_rowRect[row - s_top].xValue;

        if (e->button.button == SDL_BUTTON_LEFT)
            menu_Choose(onValue ? 1 : 0);
        else if (e->button.button == SDL_BUTTON_RIGHT && value)
            menu_Choose(-1);
    }
    return 1;
}

/* ---- drawing ---------------------------------------------------------------------------- */

static void menu_Rect(float x0, float y0, float x1, float y1, const float *c)
{
    const float q[6][2] = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y0 }, { x1, y1 }, { x0, y1 } };
    PortOverlayVertex v[6];
    int k;

    for (k = 0; k < 6; k++) {
        v[k].x = q[k][0];
        v[k].y = q[k][1];
        v[k].u = v[k].v = 0.0f;
        v[k].r = c[0];
        v[k].g = c[1];
        v[k].b = c[2];
        v[k].a = c[3];
    }
    port_GpuOverlayDraw(0, v, 6);
}

static const float c_dim[4] = { 0.0f, 0.0f, 0.0f, 0.55f };
static const float c_panel[4] = { 0.05f, 0.07f, 0.11f, 0.92f };
static const float c_line[4] = { 1.0f, 0.66f, 0.1f, 1.0f };
static const float c_bar[4] = { 1.0f, 0.66f, 0.1f, 0.95f };
static const float c_text[4] = { 0.93f, 0.94f, 0.96f, 1.0f };
static const float c_value[4] = { 0.55f, 0.8f, 1.0f, 1.0f };
static const float c_dark[4] = { 0.06f, 0.06f, 0.08f, 1.0f };
static const float c_grey[4] = { 0.45f, 0.47f, 0.52f, 1.0f };

static void menu_Draw(int x, int y, int w, int h)
{
    const PortMenuPage *page = menu_Page();
    const PortMenuItem *picked;
    float u = h / 480.0f, px, pw, py, rowH, top, valueX;
    int rows = menu_Rows(), shown, r, warn = 0;
    const char *hint = "ARROWS / D-PAD: MOVE AND CHANGE    ESC / B: BACK    F1: CLOSE";
    const char *title = page->titleText ? page->titleText() : page->title;

    shown = rows < MAX_ROWS ? rows : MAX_ROWS;
    if (s_row >= 0 && s_row < s_top)
        s_top = s_row;
    if (s_row >= s_top + shown)
        s_top = s_row - shown + 1;
    if (s_top > rows - shown)
        s_top = rows - shown;
    if (s_top < 0)
        s_top = 0;
    port_FontBuild(&s_font, (int)(15.0f * u + 0.5f), 0);
    port_FontBuild(&s_title, (int)(21.0f * u + 0.5f), 1);
    port_FontBuild(&s_small, (int)(11.0f * u + 0.5f), 0);
    rowH = 24.0f * u;
    pw = 460.0f * u;
    if (pw > w - 16.0f * u)
        pw = w - 16.0f * u;
    px = x + (w - pw) / 2.0f;
    top = 44.0f * u + shown * rowH + 40.0f * u;
    py = y + (h - top) / 2.0f;
    if (py < y)
        py = (float)y;

    menu_Rect((float)x, (float)y, (float)(x + w), (float)(y + h), c_dim);
    menu_Rect(px, py, px + pw, py + top, c_panel);
    menu_Rect(px, py, px + pw, py + 3.0f * u, c_line);
    port_FontDraw(&s_title, px + 18.0f * u, py + 12.0f * u, title ? title : "", c_line);
    if (s_top > 0)
        port_FontDraw(&s_small, px + pw - 18.0f * u - port_FontWidth(&s_small, "MORE ^"), py + 18.0f * u, "MORE ^",
                      c_grey);
    if (s_top + shown < rows)
        port_FontDraw(&s_small, px + pw - 18.0f * u - port_FontWidth(&s_small, "MORE v"),
                      py + 44.0f * u + shown * rowH, "MORE v", c_grey);

    valueX = px + pw * 0.52f;
    s_rowX0 = px;
    s_rowX1 = px + pw;
    for (r = 0; r < shown; r++) {
        int row = s_top + r;
        const PortMenuItem *it = menu_Item(row);
        float ry = py + 44.0f * u + r * rowH, ty;
        const char *label = it                ? it->label
                            : page->backText ? page->backText()
                            : page->back     ? page->back
                            : s_depth        ? "BACK"
                                             : "CLOSE";
        int selected = row == s_row, usable = menu_Selectable(row);

        s_rowRect[r].y0 = ry;
        s_rowRect[r].y1 = ry + rowH;
        s_rowRect[r].xValue = valueX - 8.0f * u;
        if (!label)
            continue;
        ty = ry + (rowH - 2.0f * u - s_font.height) / 2.0f;
        if (it && it->line) {
            const char *value = it->text ? it->text(it->arg) : NULL;

            port_FontDraw(&s_font, px + 18.0f * u, ty, label, c_text);
            if (value)
                port_FontDraw(&s_font, valueX + 16.0f * u, ty, value, c_value);
            continue;
        }
        if (selected)
            menu_Rect(px + 8.0f * u, ry, px + pw - 8.0f * u, ry + rowH - 2.0f * u, c_bar);
        port_FontDraw(&s_font, px + 18.0f * u, ty, label, selected ? c_dark : usable ? c_text : c_grey);
        if (it && (it->setting >= 0 || it->text)) {
            const int noArrows =
                it->bindKey || it->bindPoll || it->type || it->enterOnly || !(it->setting >= 0 || it->step);
            const char *value = selected && s_waitKey ? (it->bindWait ? "PRESS A KEY OR BUTTON" : "PRESS A KEY") : menu_Value(it);
            const float *c = selected ? c_dark : usable ? c_value : c_grey;
            char typed[80];

            if (selected && s_typing) {
                port_TextPeek(typed, sizeof(typed) - 1);  /* what's typed so far */
                if (it->type == PORT_MENU_TYPE_SECRET)
                    memset(typed, '*', strlen(typed));
                strcat(typed, "_");
                value = typed;
            }
            if (selected && !noArrows) {
                port_FontDraw(&s_font, valueX, ty, "<", c);
                port_FontDraw(&s_font, px + pw - 18.0f * u - port_FontWidth(&s_font, ">"), ty, ">", c);
            }
            if (value)
                port_FontDraw(&s_font, valueX + 16.0f * u, ty, value, c);
        } else if (it && it->page > 0) {
            port_FontDraw(&s_font, px + pw - 18.0f * u - port_FontWidth(&s_font, ">"), ty, ">",
                          selected ? c_dark : c_grey);
        }
    }
    s_rowsDrawn = shown;

    /* the line under: a message, a refusal, '*', the picked item's own, or the menu's */
    picked = menu_Item(s_row);
    if (picked) {
        if (picked->hint)
            hint = picked->hint;
        if (picked->type)
            hint = s_typing ? "ENTER KEEPS    ESC CANCELS" : "ENTER TO TYPE";
        else if (picked->bindKey && picked->bindWait)
            hint = s_waitKey ? "PRESS A KEY OR BUTTON TO BIND    ESC: CANCEL" : "ENTER: BIND A KEY OR BUTTON    ESC: BACK";
        else if (picked->bindKey)
            hint = s_waitKey ? "PRESS THE KEY TO BIND    ESC: CANCEL" : "ENTER: PRESS A KEY TO BIND    ESC: BACK";
        else if (picked->bindPoll)
            hint = "PRESS A BUTTON TO BIND IT    ENTER: CLEAR    ESC: BACK";
        if (picked->setting >= 0 && port_SettingPending(picked->setting)) {
            static char pending[64];
            char *c;

            snprintf(pending, sizeof(pending), "* TAKES EFFECT %s", port_SettingPendingNote(picked->setting));
            for (c = pending; *c; c++)
                *c = (char)toupper((unsigned char)*c);
            hint = pending;
            warn = 1;
        }
        if (picked->bad && (int)(SDL_GetTicks() - s_badUntil) < 0) {
            hint = picked->bad;
            warn = 1;
        }
    }
    if (s_say[0] && (int)(SDL_GetTicks() - s_sayUntil) < 0) {
        hint = s_say;
        warn = 1;
    }
    port_FontDraw(&s_small, px + 18.0f * u, py + top - 26.0f * u, hint, warn ? c_line : c_grey);
}

/* the watermark, top left of the picture, small, in the menu's font with a shadow (the game's own
   letters instead where it has them: SCALEFX_WATERMARK_OWN) */
static void menu_Watermark(int x, int y, int h)
{
    static const float shadow[4] = { 0.0f, 0.0f, 0.0f, 0.6f };
    static const float text[4] = { 0.85f, 0.86f, 0.9f, 0.75f };
    float u = h / 480.0f;

    port_FontBuild(&s_small, (int)(11.0f * u + 0.5f), 0);
    port_FontDraw(&s_small, x + 6.0f * u + 1.0f, y + 4.0f * u + 1.0f, SCALEFX_WATERMARK, shadow);
    port_FontDraw(&s_small, x + 6.0f * u, y + 4.0f * u, SCALEFX_WATERMARK, text);
}

static void menu_Overlay(int x, int y, int w, int h)
{
    if (!SCALEFX_WATERMARK_OWN)
        menu_Watermark(x, y, h);
    if (s_open)
        menu_Draw(x, y, w, h);
}
