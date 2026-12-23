/* port_menu.h - the platform's menu (platform/menu.c): the port's own settings menu, the same in
 * every game, drawn over the game's picture at the window's own pixels (gl_sdl.c's overlay) with
 * a Windows font, and worked by the keyboard, a game controller or the mouse.
 *
 * A game gives its pages: each a title and items. An item is a setting of port_config.h's
 * (left and right step it, Enter wraps it on), a page it opens, an action (it runs and the menu
 * closes), a value of the game's own (its text and its step), or a binding: a key (Enter, then the
 * key; Esc cancels) or a button (pressed while the item is picked; the game polls for it), or a
 * typed setting (an address, a name, a password), or a line of text. A page's items can be built
 * by the game each pass (lists, a race's items), and a long page scrolls. The menu adds BACK to
 * each page (CLOSE to the first).
 *
 * F1, or on a game controller Guide or Back then Start, opens and closes it (the game's own keys
 * and buttons stay the game's; a game opens it with its own too, port_MenuShow: Esc, its pause). In it, Start
 * alone goes back as B does. While it is open the game reads no input
 * (port_InputHold) and the host doesn't run the game: it calls port_MenuFrame and presents each
 * pass.
 */
#ifndef PORT_MENU_H
#define PORT_MENU_H

typedef struct PortMenuItem {
    const char *label;             /* NULL: a gap between groups */
    int setting;                   /* >= 0: a setting (port_config.h); else -1 */
    int page;                      /* > 0: the page it opens */
    void(__cdecl *action)(void);   /* else: run, and the menu closes */
    /* a value of the game's own: its text (NULL: none shown), and a step: dir -1, +1 (left,
       right), 0 (Enter; on a binding, clearing it) */
    const char *(__cdecl *text)(int arg);
    void(__cdecl *step)(int arg, int dir);
    int arg;
    /* binding a key: Enter waits for the next key (not Esc, which cancels, or F1), offered to
       bindKey in ascending virtual-key codes until it takes one (1) */
    int(__cdecl *bindKey)(int arg, int vk);
    /* binding a button: called each pass while the item is picked, to bind what is pressed; a game
       controller's A and B are then the game's to bind, not the menu's */
    void(__cdecl *bindPoll)(int arg);
    /* a typed setting (one of port_config.h's text settings): Enter starts typing (port_text.h)
       from its saved value, Enter keeps it (port_SettingSetText; refused, typing goes on, the line
       under saying bad), Esc leaves it; shown as empty when it has none */
    int type;           /* PORT_MENU_TYPE_*; 0: not typed */
    int typeMax;        /* characters at most */
    const char *empty;  /* shown with no value ("NONE") */
    const char *bad;    /* the line under, for a value refused ("NOT AN ADDRESS") */
    int line;           /* 1: a line of text (label), never picked */
    const char *hint;   /* the line under while it is picked; NULL: the menu's own */
    /* typed, not a setting (setting -1, type set): Enter types from text(arg) ("" for a secret);
       Enter offers it to typed (1 taken; 0 refused: typing goes on, saying bad) */
    int(__cdecl *typed)(int arg, const char *text);
    int prefer;     /* 1: the cursor goes to it on a built page until moved (START RACE) */
    int enterOnly;  /* 1: step takes Enter only (no arrows; left and right do nothing) */
    /* a binding that takes a key or a button: while Enter's wait for a key (bindKey) goes on,
       called each pass (first: 1 on the wait's first pass, what is held then being no press);
       1 when a button pressed was bound, ending the wait */
    int(__cdecl *bindWait)(int arg, int first);
} PortMenuItem;

/* the menu's sounds, each game's own (PortMenuGame's sound): OPEN as it opens */
enum { PORT_MENU_SOUND_MOVE, PORT_MENU_SOUND_ACCEPT, PORT_MENU_SOUND_BACK, PORT_MENU_SOUND_OPEN };
enum { PORT_MENU_TYPE_ADDRESS = 1, PORT_MENU_TYPE_NAME, PORT_MENU_TYPE_SECRET };

typedef struct PortMenuPage {
    const char *title;
    const PortMenuItem *items;
    int count;
    /* a page whose items change with the game: build fills items (at most max) each pass and
       returns how many (items and count then unused); its strings must last until the next call */
    int(__cdecl *build)(PortMenuItem *items, int max);
    const char *(__cdecl *titleText)(void);  /* the title each pass (NULL: title) */
    const char *back;                        /* the back row's label (NULL: BACK, or CLOSE) */
    void(__cdecl *enter)(void);              /* the page is opened (NULL: nothing) */
    int startOnBack;                         /* 1: the cursor starts on the back row (a "NO") */
    int(__cdecl *onBack)(void);              /* Back (Esc, B, the back row): 1 the page took it */
    const char *(__cdecl *backText)(void);   /* the back row's label each pass (NULL: back) */
} PortMenuPage;

typedef struct PortMenuGame {
    const PortMenuPage *pages;  /* pages[0] opens first */
    int count;
    void(__cdecl *opened)(int open);  /* the menu opened (1) or closed (0); may be NULL */
    void(__cdecl *sound)(int what);   /* PORT_MENU_SOUND_*: the cursor moved or a value stepped,
                                         something chosen, back; may be NULL */
} PortMenuGame;

void __cdecl port_MenuRegister(const PortMenuGame *game);
/* once a pass, before the game's frame: reads the menu's keys and buttons (opening it too);
   1 while it is open, when the host presents instead of running the game */
int __cdecl port_MenuFrame(void);
int __cdecl port_MenuIsOpen(void);
void __cdecl port_MenuShow(int open);
/* the port's watermark ("PORT HYDRO"): the game's scalefx_game.h's SCALEFX_WATERMARK. Drawn by
   the platform over the picture, top left, unless the game draws it itself (SCALEFX_WATERMARK_OWN) */
const char *__cdecl port_WatermarkText(void);

/* the line under says text for a moment ("CAN'T PLAY THAT ONE") */
void __cdecl port_MenuSay(const char *text);
/* opens the menu at a page: over the first (Back goes there), or alone (Back closes it) */
void __cdecl port_MenuOpenPage(int page, int overFirst);
/* the item the cursor was on before this pass's build (a copy), or NULL: for a built page */
const PortMenuItem *__cdecl port_MenuPicked(void);
int __cdecl port_MenuPage(void);  /* the page open, -1 closed */
/* a built page: the cursor goes, at its next build, to the item with this step and arg (step NULL:
   the back row). Else, when its item goes, to the preferred one, or the back row. */
void __cdecl port_MenuPickNext(void(__cdecl *step)(int arg, int dir), int arg);

#endif
