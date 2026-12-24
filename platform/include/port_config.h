/* port_config.h - a game port's own settings and config file (platform/settings.c).
 *
 * Each setting is one of the port's command-line options, saved by its name in the port's config
 * file (port_<game>.cfg in the game folder) and shown as an item on a settings menu page. The
 * command line wins over the file for the run it's given to. A setting is either applied at once
 * from the menu (live) or at the next start, when the menu marks the value it will take with a
 * '*'. After the settings the file holds INI-style sections ("[options]", ...) with the game's own
 * options and data (port_CfgGet/Set).
 *
 * The game gives its settings as a table (PortSettingDef, its index the setting's number) and
 * hooks (PortSettingsGame) through port_SettingsRegister, before anything else here.
 *
 * __cdecl on both sides: a game's glue may include this with another default convention.
 */
#ifndef PORT_CONFIG_H
#define PORT_CONFIG_H

#define PORT_SETTING_WORD_MAX 128  /* a value's longest, with its 0 (an audio device's name) */

typedef struct PortSettingDef {
    const char *key;            /* the file's name and the command-line option's */
    const char *const *words;   /* the values the menu steps through, NULL-terminated; NULL: a
                                   number or text, "0" by default */
    const char *const *names;   /* the same as the menu shows them (a value past these, or not on
                                   the list, shows in upper case) */
    int live;                   /* applied from the menu at once */
} PortSettingDef;

/* The game's part. Every hook may be NULL but apply. */
typedef struct PortSettingsGame {
    const PortSettingDef *defs;
    int count;
    const char *header;         /* the first line of a new file, a '#' comment with its '\n' */
    /* apply a value: at start-up (menu 0), or the menu's change of a live setting (menu 1) */
    void(__cdecl *apply)(int setting, const char *word, int menu);
    /* the default (else the first word, or "0") */
    const char *(__cdecl *defaultWord)(int setting);
    /* a value not on the list in its own form into out (PORT_SETTING_WORD_MAX), 1; or 0 */
    int(__cdecl *normalise)(int setting, const char *word, char *out);
    /* the values the menu steps through, if not the table's (read again each time) */
    const char *const *(__cdecl *wordList)(int setting);
    /* the value running, if something besides the menu changes it (else NULL) */
    const char *(__cdecl *running)(int setting);
    /* 0 if the data the setting opens isn't there: it shows NOT FOUND and can't be turned on */
    int(__cdecl *available)(int setting);
    /* an earlier name of a setting in the file: its number, or -1 */
    int(__cdecl *alias)(const char *key, int len);
    /* after the file's value was read into saved (a fix-up for an earlier form) */
    void(__cdecl *loaded)(int setting, char *saved);
    /* port_SettingPending's answer for the setting, or -1 for the usual one */
    int(__cdecl *pending)(int setting);
    /* where a pending value takes effect, for the menu and the log (else "at the next start") */
    const char *(__cdecl *pendingNote)(int setting);
} PortSettingsGame;

void __cdecl port_SettingsRegister(const PortSettingsGame *game);

/* At start-up: read the config file (path; NULL for none, and nothing is saved), take the command
   line's values (port_SettingArg: 0 if word isn't a value of that setting; port_SettingArgKey by
   the setting's name, -1 if no setting has it), then apply them all once. */
void __cdecl port_SettingsLoad(const char *path);
int __cdecl port_SettingArg(int setting, const char *word);
int __cdecl port_SettingArgKey(const char *key, const char *word);
const char *__cdecl port_SettingArgWord(int setting);  /* the command line's, "" if none */
/* the typed settings' forms: a player's name in a lobby (up to 15 letters, digits, spaces, '.' and
   '-'), and a host's address (a name or IPv4 address, then :PORT if any); "" is either */
int __cdecl port_SettingIsName(const char *word);
int __cdecl port_SettingIsAddress(const char *word);
void __cdecl port_SettingsApply(void);

/* A menu: the value as it shows it (upper case, '*' after it if it takes effect at the next
   start), and a step through the values: dir -1 or +1 (stopping at the ends), or 0 (on to the
   next, wrapping round). A step is saved to the file at once. */
const char *__cdecl port_SettingText(int setting);
void __cdecl port_SettingStep(int setting, int dir);
int __cdecl port_SettingPending(int setting);
const char *__cdecl port_SettingPendingNote(int setting);  /* where a pending value takes effect: "at the next start" */
int __cdecl port_SettingAvailable(int setting);

/* Settings that are numbers or text, which a menu's own items show and assign: the value running,
   and a new one (applied, and saved if it changed). port_SettingSetText: 0 if it isn't a value
   the setting takes. */
int __cdecl port_SettingInt(int setting);
void __cdecl port_SettingSetInt(int setting, int value);
int __cdecl port_SettingSetText(int setting, const char *text);
const char *__cdecl port_SettingSaved(int setting);    /* the value saved, as the file has it */
const char *__cdecl port_SettingRunning(int setting);  /* the value this run */

/* The rest of the file: the game's own options and data, in INI-style sections after the settings
   ("[options]", then "name = value" lines). port_CfgGet: a value, or NULL if the file has no such
   key (or there is no file); port_CfgSet keeps the key's place, or adds it at the end of its
   section; port_CfgSave writes the file (nothing without one). */
const char *__cdecl port_CfgGet(const char *section, const char *key);
void __cdecl port_CfgSet(const char *section, const char *key, const char *value);
void __cdecl port_CfgSave(void);
int __cdecl port_CfgHasFile(void);

#endif
