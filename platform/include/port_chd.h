/* port_chd.h - a file of the arcade's copied out of its disk image (platform/chd.c): Hydro's
 * HT.R2 out of hydro.chd, Offroad's GD3.R2 out of offrthnd.chd.
 *
 * With the image in the game folder and no copy there, a game can offer once a run to copy the
 * file out of it (Hydro: over the attract mode, menu_sdl.c's dialog). The copy runs on a thread of
 * its own while the dialog shows its progress.
 *
 * __cdecl on both sides: Hydro includes this in code with the fastcall default.
 */
#ifndef PORT_CHD_H
#define PORT_CHD_H

/* At start-up, before the rest: the image's name in the game folder ("hydro.chd"), the file on it
   ("HT.R2", 8.3, in the root of a FAT16 partition), and its SHA-256 in hex (NULL: none checked). */
void __cdecl port_ChdSetFile(const char *chdName, const char *fileName, const char *sha256);
/* After the settings: look for the image without the file in the game folder (offer 0: never, as
   when the command line names the arcade's data). */
void __cdecl port_ChdInit(const char *gameDir, int offer);
/* the game's chd-ask setting (on, off: "DO NOT ASK AGAIN") */
void __cdecl port_ChdSetAsk(int on);
/* once the game can show its dialog: 1 once, when it should open */
int __cdecl port_ChdOffer(void);

/* The dialog: start the copy, then follow it. */
void __cdecl port_ChdStart(void);
#define PORT_CHD_DONE 1000   /* copied */
#define PORT_CHD_FAILED (-1) /* the reason is on the console */
int __cdecl port_ChdProgress(void);  /* 0-100 while copying, or one of the above */

/* The copy itself, on the calling thread (--arcade-chd FILE): 1 if done. Prints its progress. */
int __cdecl port_ChdExtract(const char *chdPath, const char *outPath);

#endif
