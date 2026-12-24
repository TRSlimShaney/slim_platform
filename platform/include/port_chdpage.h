/* port_chdpage.h - the dialog that offers to copy the arcade's data out of its disk image in the game
 * folder (platform/menu_chd.c, over port_chd.h), a page of the platform's menu, for every game with one.
 *
 * It opens alone once a run, where the game is ready for it, if port_ChdInit found the image without the
 * file. YES copies it on a thread of its own while the page shows how far it has got, then turns the
 * arcade setting on; NOT NOW (Back) asks again next time; DO NOT ASK AGAIN turns the chd-ask setting off.
 * While copying the page stays, whatever is pressed.
 *
 * A game gives the page its table entry (build, onBack, backText: port_ChdPage*), what it needs to know of
 * the game (PortChdGame, port_ChdPageSet), and calls port_ChdPagePass each pass, before port_MenuFrame.
 * Every function is __cdecl, whatever the game's default.
 */
#ifndef PORT_CHDPAGE_H
#define PORT_CHDPAGE_H

struct PortMenuItem;

#define PORT_CHD_LINES 3

typedef struct PortChdGame {
    int page;            /* the dialog's number in the game's table */
    int askSetting;      /* the chd-ask setting's number (on, off) */
    int arcadeSetting;   /* the setting turned on once copied (off, on) */
    const char *ask[PORT_CHD_LINES];      /* the question's lines (NULL: fewer) */
    const char *copying;                  /* the line over the progress */
    const char *done[PORT_CHD_LINES];     /* once copied */
    int(__cdecl *ready)(void);            /* the game can show it now: its attract mode, no screen of its own up */
    void(__cdecl *sound)(int what);       /* the menu's sounds (PORT_MENU_SOUND_*) */
    /* more than one file: start the copy of the nth still to be copied (0 up: port_ChdSetFile, port_ChdInit,
       port_ChdStart) and return how many there are, or 0 past the last. The last is the one the game needs:
       one before it that fails is passed over (the console says why). NULL: port_ChdInit's file alone. */
    int(__cdecl *start)(int n);
} PortChdGame;

void __cdecl port_ChdPageSet(const PortChdGame *game);
void __cdecl port_ChdPagePass(void);

/* the page's entry in the game's table (port_menu.h's PortMenuPage) */
int __cdecl port_ChdPageBuild(struct PortMenuItem *items, int max);
int __cdecl port_ChdPageOnBack(void);
const char *__cdecl port_ChdPageBack(void);

#endif
