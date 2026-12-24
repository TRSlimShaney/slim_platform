/* menu_chd.c - the dialog that offers to copy the arcade's data out of its disk image (port_chdpage.h),
 * a page of the platform's menu. Moved from Port Hydro's menu_sdl.c; each game gives its part
 * (PortChdGame). */
#include <stdio.h>

#include "port_chd.h"
#include "port_chdpage.h"
#include "port_config.h"
#include "port_menu.h"

static PortChdGame s_game;

enum { CHD_NONE, CHD_ASK, CHD_COPYING, CHD_DONE, CHD_FAILED };
static int s_chd;
static int s_file, s_files;  /* the one being copied, of how many */
static char s_progress[40];

void __cdecl port_ChdPageSet(const PortChdGame *game)
{
    s_game = *game;
}

/* the nth file's copy started; 0 if there is none */
static int chd_Start(int n)
{
    int files = 1;

    if (s_game.start)
        files = s_game.start(n);
    else if (n == 0)
        port_ChdStart();
    else
        files = 0;
    if (files) {
        s_file = n;
        s_files = files;
    }
    return files;
}

static void chd_Show(int percent)
{
    if (s_files > 1)
        snprintf(s_progress, sizeof(s_progress), "FILE %d OF %d... %3d%%", s_file + 1, s_files, percent);
    else
        snprintf(s_progress, sizeof(s_progress), "COPYING... %3d%%", percent);
}

static void __cdecl chd_Yes(int arg, int dir)
{
    (void)arg;
    if (dir)
        return;
    s_chd = chd_Start(0) ? CHD_COPYING : CHD_FAILED;
    chd_Show(0);
}

static void __cdecl chd_Never(int arg, int dir)
{
    (void)arg;
    if (dir)
        return;
    port_SettingStep(s_game.askSetting, 1);  /* off */
    s_chd = CHD_NONE;
    port_MenuShow(0);
}

static void chd_Line(PortMenuItem *items, int *n, int max, const char *text)
{
    if (*n < max) {
        items[*n].label = text;
        items[*n].setting = -1;
        items[*n].line = text != NULL;
        (*n)++;
    }
}

static void chd_Lines(PortMenuItem *items, int *n, int max, const char *const *text)
{
    int i;

    for (i = 0; i < PORT_CHD_LINES && text[i]; i++)
        chd_Line(items, n, max, text[i]);
}

int __cdecl port_ChdPageBuild(PortMenuItem *items, int max)
{
    int n = 0;

    switch (s_chd) {
    case CHD_COPYING:
        chd_Line(items, &n, max, s_game.copying);
        chd_Line(items, &n, max, NULL);
        chd_Line(items, &n, max, s_progress);
        break;
    case CHD_DONE:
        chd_Lines(items, &n, max, s_game.done);
        break;
    case CHD_FAILED:
        chd_Line(items, &n, max, "THE COPY FAILED. THE CONSOLE");
        chd_Line(items, &n, max, "WINDOW SAYS WHY.");
        break;
    default:
        chd_Lines(items, &n, max, s_game.ask);
        chd_Line(items, &n, max, NULL);
        if (n + 2 <= max) {
            items[n] = (PortMenuItem){ "YES, COPY IT", -1, 0, NULL, NULL, chd_Yes, 0 };
            items[n].enterOnly = 1;
            items[n++].prefer = 1;
            items[n] = (PortMenuItem){ "DO NOT ASK AGAIN", -1, 0, NULL, NULL, chd_Never, 0 };
            items[n++].enterOnly = 1;
        }
        break;
    }
    return n;
}

const char *__cdecl port_ChdPageBack(void)
{
    return s_chd == CHD_COPYING ? "PLEASE WAIT" : s_chd == CHD_ASK ? "NOT NOW" : "CONTINUE";
}

/* Back: NOT NOW, or CONTINUE; nothing while copying */
int __cdecl port_ChdPageOnBack(void)
{
    if (s_chd == CHD_COPYING)
        return 1;
    s_chd = CHD_NONE;
    return 0;
}

/* each pass: offered once a run, once the game is ready and nothing is open; the copy followed */
void __cdecl port_ChdPagePass(void)
{
    int progress;

    if (s_chd == CHD_NONE && !port_MenuIsOpen() && s_game.ready && s_game.ready() && port_ChdOffer()) {
        s_chd = CHD_ASK;
        port_MenuOpenPage(s_game.page, 0);
    }
    if (s_chd != CHD_COPYING)
        return;
    progress = port_ChdProgress();
    if (progress == PORT_CHD_DONE || progress == PORT_CHD_FAILED) {
        if (chd_Start(s_file + 1)) {
            chd_Show(0);
        } else if (progress == PORT_CHD_DONE) {
            port_SettingStep(s_game.arcadeSetting, 1);  /* on, from the next start */
            s_chd = CHD_DONE;
            s_game.sound(PORT_MENU_SOUND_ACCEPT);
        } else {
            s_chd = CHD_FAILED;
            s_game.sound(PORT_MENU_SOUND_BACK);
        }
    } else {
        chd_Show(progress);
    }
    if (port_MenuPage() != s_game.page)
        port_MenuOpenPage(s_game.page, 0);  /* it stays while copying, and says how it ended */
}
