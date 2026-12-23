/* port_replay.h - the port's own: replays (DECOMP_PLAN.md Phase 6, Foundation 2; docs/port.md,
 * "Replays"). A race is recorded as what it starts from (the link's seed data, which every race,
 * alone or linked, starts from through statemgr_MergeSeedData, and the water's wave clock) and
 * each race frame's controls in every human player's slot, with a hash of the boats' poses after
 * the frame to tell a replay that has gone out of step. port_hydro/glue/replay_port.c records and
 * plays them back; platform/replay_file.c keeps the files (replays\ in the game folder). That is
 * Hydro's; Offroad's (the Offroad decomp's port/replay_port.c) writes the same header and frames, its own
 * start (OrStart) between them (port_offroad/docs/port_offroad.md, "Replays").
 *
 * __cdecl throughout: this header is compiled with the fastcall default in src/ and port_hydro/glue/
 * and without it in platform/.
 */
#ifndef PORT_REPLAY_H
#define PORT_REPLAY_H

#include <stdint.h>

#define RP_MAGIC 0x50525448u  /* "HTRP" */
#define RP_FORMAT 3  /* 2: waves; 3: RpFrame's ahead */
#define RP_FORMAT_OLDEST 2  /* a format 2 replay plays as one with no pauses (its ahead all 0) */
/* Raise with any change to the port that changes what a race does from the same start and
   controls: a replay made before it then says so rather than going out of step unexplained. */
#define RP_SIM_VERSION 1
#define RP_UNITS 8
#define RP_CONTROLS 0x1C  /* sizeof(Controls), controls.c */

/* the file's header, uncompressed (the REPLAYS page reads only this); the body follows, one zstd
   frame: the seed data (seedBytes), then frames x RpFrame */
typedef struct RpHeader {
    uint32_t magic;
    uint32_t format;
    uint32_t simVersion;
    uint32_t exeStamp;        /* the recording exe's link time stamp (PE header) */
    uint32_t seedBytes;       /* sizeof(NetSeedData) */
    uint32_t frames;
    uint32_t bodyBytes;       /* uncompressed */
    uint32_t packedBytes;
    int32_t waveTick;         /* g_waterWaveTick at the race's start */
    int32_t continues;        /* the statemgr's continues (race_Init's first race or not) */
    int32_t waves;            /* WAVES (percent) the race had: 100 linked (water.c, PORT_WAVES) */
    uint8_t me;               /* the recording machine's unit (its boat is the one followed) */
    uint8_t humans;           /* players driven by people at the start */
    uint8_t track;
    uint8_t boat;             /* me's */
    uint8_t place;            /* me's at the end, 0 none */
    uint8_t arcade, mat3;     /* ARCADE ASSETS and MAT3 ASSETS while recording */
    uint8_t pad;
    float finishTime;         /* me's, 0 not finished */
    uint16_t year, month, day, hour, minute, second;
    char trackName[24];
    char boatName[24];
} RpHeader;

typedef struct RpFrame {
    uint8_t human;            /* the units whose boat a person drove in this frame */
    /* how far g_frameCount had run ahead of the race frames as the frame started, 24 bits, low
       byte first: the frames of the race's pauses. The counter counts every frame drawn, paused
       or not, and the AI and the moving scenery read it (ai_rabbit.c, anim_*.c), so a pause
       changes the race after it; a replay puts it back as it was each frame. */
    uint8_t ahead[3];
    uint32_t hash;            /* port_BoatsHash after the frame */
    uint8_t controls[RP_UNITS][RP_CONTROLS];  /* each human unit's slot as the frame used it */
} RpFrame;

/* replay_port.c, called from src/ (statemgr.c, race.c) and the port */
int __cdecl port_ReplaySeed(void *seed, int bytes, int *waveTick, int *continues);  /* before the merge */
void __cdecl port_ReplayFrameBegin(void);  /* race_Work, before the frame's work */
void __cdecl port_ReplayFrameEnd(void);    /* at its end */
void __cdecl port_ReplayDiscard(void);     /* QUIT RACE, RESTART RACE: not kept */
int __cdecl port_ReplayRaceEnd(void);      /* statemgr_EndRace: 1 if it was a replay's race */
int __cdecl port_ReplayPlaying(void);      /* 1 while a replay plays */
int __cdecl port_ReplayWanted(void);       /* the attract mode: 1 to start the replay asked for */
int __cdecl port_ReplayBegin(int *track, int *boat);  /* statemgr_PortStartReplay: 0 if it can't */
void __cdecl port_ReplayEnd(void);         /* statemgr_PortEndReplay: this machine's unit again */
void __cdecl port_ReplayTick(void);        /* before each frame (rollback_port.c): pause, fast, back */
const char *__cdecl port_ReplayHud(void);  /* the line over a replay, or NULL */
int __cdecl port_ReplayStart(const char *path);  /* --replay FILE, the REPLAYS page: 0 if it can't */
int __cdecl port_ReplayKeepLast(void);     /* the REPLAYS page's KEEP LAST RACE: 1 done */

/* rollback_port.c: the game's memory, for a replay's snapshots */
void *__cdecl port_RbMemTake(unsigned int *bytes);  /* malloc'd; NULL out of memory */
void __cdecl port_RbMemPut(const void *mem);
void __cdecl port_RbQuietFrame(void);       /* one frame run, not shown or heard */

/* sound_port.c: the voices playing, kept with a snapshot and put back with it */
#define RP_VOICES 16
void __cdecl port_SoundVoicesSave(short *out);
void __cdecl port_SoundVoicesLoad(const short *in);
extern int g_portSoundSeek;  /* frames run quietly: one-shots don't start */

/* replay_file.c (platform/) */
#define RP_BEST 10            /* each track's fastest finishes kept, outside the replays setting */
typedef struct RpEntry {
    char file[64];            /* its name in the replays folder */
    int kept;                 /* kept for good (KEEP) */
    int best;                 /* one of its track's RP_BEST fastest finishes (never pruned) */
    RpHeader h;
} RpEntry;
typedef struct RpTrack {
    int track;
    int count;                /* replays of it */
    char name[24];
} RpTrack;
void __cdecl port_ReplayFileInit(const char *gameDir);
int __cdecl port_ReplayFileSave(const RpHeader *h, const void *body);  /* written on a thread of its own */
void *__cdecl port_ReplayFileLoad(const char *path, RpHeader *h);  /* the body, malloc'd; NULL if bad */
int __cdecl port_ReplayFileList(RpEntry *out, int max);  /* newest first */
/* one track's: its finishes fastest first, then those not finished, newest first */
int __cdecl port_ReplayFileListTrack(RpEntry *out, int max, int track);
int __cdecl port_ReplayFileTracks(RpTrack *out, int max);  /* the tracks with replays, in track order */
int __cdecl port_ReplayFileKeep(const char *file, int keep);  /* 1 done */
const char *__cdecl port_ReplayFilePath(const char *file);  /* the file in replays, for port_ReplayStart */
const char *__cdecl port_ReplayFileLast(void);  /* the last race's file, "" none */
/* a replay's snapshots: packed on a thread of its own, unpacked when wanted */
void __cdecl port_ReplayPackClear(void);
int __cdecl port_ReplayPack(int slot, void *mem, unsigned int bytes);  /* takes mem; 0 not taken */
int __cdecl port_ReplayPacked(int slot);  /* 1 ready */
void *__cdecl port_ReplayUnpack(int slot);  /* malloc'd, NULL none */
extern int g_portReplayKeep;  /* the replays setting: recent races kept (0 none; each track's
                                RP_BEST fastest are kept besides, whatever it is) */
extern int g_portReplayWaves;  /* a replay's WAVES while it plays (water.c), -1 none */

#endif
