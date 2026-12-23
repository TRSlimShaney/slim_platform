/* menu_replays.c - the REPLAYS page of the platform's menu (port_replaypage.h): the races recorded
 * (replay_file.c), played from here. Moved from Port Hydro's menu_sdl.c; each game gives its part
 * (PortReplayGame). */
#include <stdio.h>
#include <string.h>

#include "port_menu.h"
#include "port_replay.h"
#include "port_replaypage.h"

static PortReplayGame s_game;

void __cdecl port_ReplayPageSet(const PortReplayGame *game)
{
    s_game = *game;
}


#define REPLAY_MAX 200
#define REPLAY_TRACKS 64

static RpEntry s_replays[REPLAY_MAX];
static int s_replayCount;
static RpTrack s_replayTracks[REPLAY_TRACKS];
static int s_replayTrackCount;
static int s_replayShow = -1;  /* the track shown (its number), -1 all */
static char s_replayLabels[REPLAY_MAX][48], s_replayValues[REPLAY_MAX][24], s_replayShowText[32];

/* the list as SHOW has it (a track with none left shows them all) */
static void replay_Load(void)
{
    int i;

    s_replayTrackCount = port_ReplayFileTracks(s_replayTracks, REPLAY_TRACKS);
    for (i = 0; i < s_replayTrackCount && s_replayTracks[i].track != s_replayShow; i++)
        ;
    if (i == s_replayTrackCount)
        s_replayShow = -1;
    s_replayCount = s_replayShow < 0 ? port_ReplayFileList(s_replays, REPLAY_MAX)
                                     : port_ReplayFileListTrack(s_replays, REPLAY_MAX, s_replayShow);
}

void __cdecl port_ReplayPageEnter(void)
{
    replay_Load();
}

static const char *__cdecl replay_ShowText(int arg)
{
    int i;

    (void)arg;
    if (s_replayShow < 0)
        return "ALL RACES";
    for (i = 0; i < s_replayTrackCount && s_replayTracks[i].track != s_replayShow; i++)
        ;
    snprintf(s_replayShowText, sizeof(s_replayShowText), "%.24s", i < s_replayTrackCount ? s_replayTracks[i].name : "");
    return s_replayShowText;
}

/* SHOW's Left and Right (Enter too): all, then each track in turn */
static void __cdecl replay_ShowStep(int arg, int dir)
{
    int i;

    (void)arg;
    for (i = 0; i < s_replayTrackCount && s_replayTracks[i].track != s_replayShow; i++)
        ;
    if (i == s_replayTrackCount)
        i = -1;
    i += dir ? dir : 1;
    if (i < -1)
        i = s_replayTrackCount - 1;
    if (i >= s_replayTrackCount)
        i = -1;
    s_replayShow = i < 0 ? -1 : s_replayTracks[i].track;
    replay_Load();
}

static const char *__cdecl replay_Text(int row)
{
    return row >= 0 && row < s_replayCount ? s_replayValues[row] : "";
}

/* a race's row: Enter plays it (now or as the game next can), Left or Right keeps it for good or lets it go */
static void __cdecl replay_Step(int row, int dir)
{
    char file[64];

    if (row < 0 || row >= s_replayCount)
        return;
    if (dir) {
        snprintf(file, sizeof(file), "%s", s_replays[row].file);
        if (port_ReplayFileKeep(file, !s_replays[row].kept))
            replay_Load();  /* renamed: the list again */
        return;
    }
    if (s_game.start && s_game.start(port_ReplayFilePath(s_replays[row].file)))
        port_MenuShow(0);
    else
        port_MenuSay("CAN'T PLAY THAT ONE");
}

int __cdecl port_ReplayPageBuild(PortMenuItem *items, int max)
{
    static const char *const nth[] = { "TH", "ST", "ND", "RD" };
    int n = 0, r;
    const char *rowHint = !s_game.playsNow || s_game.playsNow() ? "ENTER PLAYS    LEFT OR RIGHT: KEEP"
                                                               : s_game.later ? s_game.later : "";

    memset(items, 0, sizeof(*items) * (max < 4 ? max : 4));
    items[n] = (PortMenuItem){ "REPLAYS KEPT", s_game.keepSetting };
    n++;
    items[n] = (PortMenuItem){ "SHOW", -1, 0, NULL, replay_ShowText, replay_ShowStep, 0 };
    items[n].hint = "LEFT OR RIGHT: A TRACK";
    n++;
    items[n++] = (PortMenuItem){ NULL, -1 };
    if (s_replayCount == 0) {
        items[n] = (PortMenuItem){ "NO RACES RECORDED YET", -1 };
        items[n++].line = 1;
    }
    for (r = 0; r < s_replayCount && n < max; r++) {
        const RpEntry *e = &s_replays[r];
        char place[8];
        int done = e->h.place >= 1 && e->h.place <= 16 && e->h.finishTime > 0.0f;

        if (done)
            snprintf(place, sizeof(place), "%u%s", e->h.place,
                     e->h.place % 10 < 4 && (e->h.place < 11 || e->h.place > 13) ? nth[e->h.place % 10] : "TH");
        else
            snprintf(place, sizeof(place), "---");
        if (s_replayShow >= 0) {
            /* a track's: finishes fastest first, so a finish's rank is its row */
            unsigned int cs = (unsigned int)(e->h.finishTime * 100.0f + 0.5f);

            snprintf(s_replayLabels[r], sizeof(s_replayLabels[r]), "%c%d. %.11s", e->kept ? '+' : e->best ? '*' : ' ',
                     r + 1, e->h.boatName);
            if (e->h.finishTime > 0.0f)
                snprintf(s_replayValues[r], sizeof(s_replayValues[r]), "%s %u:%02u.%02u", place, cs / 6000,
                         cs / 100 % 60, cs % 100);
            else
                snprintf(s_replayValues[r], sizeof(s_replayValues[r]), "%s", place);
        } else {
            snprintf(s_replayLabels[r], sizeof(s_replayLabels[r]), "%c%.14s, %.11s", e->kept ? '+' : e->best ? '*' : ' ',
                     e->h.trackName, e->h.boatName);
            snprintf(s_replayValues[r], sizeof(s_replayValues[r]), "%s %02u/%02u %02u:%02u", place, e->h.month,
                     e->h.day, e->h.hour, e->h.minute);
        }
        items[n] = (PortMenuItem){ s_replayLabels[r], -1, 0, NULL, replay_Text, replay_Step, r };
        items[n++].hint = rowHint;
    }
    return n;
}
