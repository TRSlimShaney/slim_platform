/* settings.c - a game port's own settings: its config file, the command line over it, and the
 * values a settings menu shows and steps through (platform/include/port_config.h). The game gives
 * the settings and what they do (port_SettingsRegister: Hydro's port_hydro/host/settings_sdl.c).
 *
 * The file is text: one "name = value" a line, with the command-line option's name and one of its
 * values ("aa = smaa-ultra"), and '#' starting a comment. Lines it doesn't know are kept as they
 * are when it's written again. After the settings come INI-style sections ("[options]",
 * "[hiscores]", ...) with the game's own options and data (port_CfgGet/Set).
 *
 * Each setting has two values: the one saved (the file's, or the menu's last choice) and the one
 * running (the command line's for this run if it gave one, else the saved one). A live setting is
 * applied from the menu at once, so both change together. The others take effect at the next start:
 * the menu shows the saved value, with a '*' while it isn't the running one.
 *
 * Normal C conventions; the interface is __cdecl.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#ifdef _WIN32
#include <windows.h>
#define replace_file(from, to) MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING)
#else
#define replace_file(from, to) (rename(from, to) == 0)
#endif

#include "port_config.h"

#define WORD_MAX PORT_SETTING_WORD_MAX
#define MAX_SETTINGS 128

static const PortSettingsGame *s_game;
static int s_count;

static char s_saved[MAX_SETTINGS][WORD_MAX];
static char s_running[MAX_SETTINGS][WORD_MAX];
static char s_arg[MAX_SETTINGS][WORD_MAX];  /* the command line's, "" if none */
static char *s_path;   /* the file; NULL: none, nothing saved */
static char **s_lines; /* the file as read, to write back with the values changed */
static int s_lineCount;

void __cdecl port_SettingsRegister(const PortSettingsGame *game)
{
    s_game = game;
    s_count = game->count < MAX_SETTINGS ? game->count : MAX_SETTINGS;
}

static int valid(int i)
{
    return s_game && i >= 0 && i < s_count;
}

static const char *default_word(int i)
{
    const char *w = s_game->defaultWord ? s_game->defaultWord(i) : NULL;

    if (w)
        return w;
    return s_game->defs[i].words ? s_game->defs[i].words[0] : "0";
}

static const char *const *word_list(int i)
{
    const char *const *w = s_game->wordList ? s_game->wordList(i) : NULL;

    return w ? w : s_game->defs[i].words;
}

static int word_index(int i, const char *word)
{
    const char *const *w = word_list(i);
    int k;

    if (!w)
        return -1;
    for (k = 0; w[k]; k++) {
        if (!strcmp(w[k], word))
            return k;
    }
    return -1;
}

/* word in the setting's own form, in out (WORD_MAX); 0 if it isn't one of its values */
static int word_normalise(int i, const char *word, char *out)
{
    out[0] = 0;
    if (strlen(word) >= WORD_MAX)
        return 0;
    if (word_index(i, word) >= 0) {
        strcpy(out, word);
        return 1;
    }
    return s_game->normalise ? s_game->normalise(i, word, out) : 0;
}

static const char *running(int i)
{
    const char *r = s_game->running ? s_game->running(i) : NULL;

    return r ? r : s_running[i];
}

/* "name = value" in line: the setting's number, and the value's start and end; -1 not a
   "name = value" line, -2 a name no setting has */
static int parse_line(const char *line, const char **value, const char **valueEnd)
{
    const char *p = line, *k;
    size_t len;
    int i;

    while (*p == ' ' || *p == '\t')
        p++;
    k = p;
    while (*p && *p != '=' && *p != ' ' && *p != '\t' && *p != '#')
        p++;
    len = (size_t)(p - k);
    while (*p == ' ' || *p == '\t')
        p++;
    if (!len || *p != '=')
        return -1;
    p++;
    while (*p == ' ' || *p == '\t')
        p++;
    *value = p;
    while (*p && *p != '#' && *p != '\r' && *p != '\n')
        p++;
    while (p > *value && (p[-1] == ' ' || p[-1] == '\t'))
        p--;
    *valueEnd = p;
    for (i = 0; i < s_count; i++) {
        if (strlen(s_game->defs[i].key) == len && !strncmp(s_game->defs[i].key, k, len))
            return i;
    }
    if (s_game->alias && (i = s_game->alias(k, (int)len)) >= 0 && i < s_count)
        return i;  /* written back by its name now */
    return -2;
}

static void add_line(const char *text)
{
    char **lines = realloc(s_lines, (s_lineCount + 1) * sizeof(*s_lines));
    char *copy = malloc(strlen(text) + 1);

    if (!lines || !copy) {
        free(copy);
        return;
    }
    strcpy(copy, text);
    s_lines = lines;
    s_lines[s_lineCount++] = copy;
}

static void write_sections(FILE *f);
static int parse_header(const char *line, char *out);
static void section_line(const char *section, const char *line);
static void entry_insert(int at, const char *section, const char *key, size_t keyLen,
                         const char *value, size_t valueLen);

static void save(void)
{
    char tmp[1024];
    int written[MAX_SETTINGS];
    FILE *f;
    int n, i;

    if (!s_path || !s_game)
        return;
    snprintf(tmp, sizeof(tmp), "%s.new", s_path);
    f = fopen(tmp, "w");
    if (!f) {
        fprintf(stderr, "port: can't write %s\n", tmp);
        return;
    }
    memset(written, 0, sizeof(written));
    if (!s_lineCount && s_game->header)
        fputs(s_game->header, f);
    for (n = 0; n < s_lineCount; n++) {
        const char *v, *e;

        i = parse_line(s_lines[n], &v, &e);
        if (i >= 0 && !written[i]) {
            fprintf(f, "%s = %s\n", s_game->defs[i].key, s_saved[i]);
            written[i] = 1;
        } else if (i < 0) {
            fputs(s_lines[n], f);
            if (!strchr(s_lines[n], '\n'))
                fputc('\n', f);
        }
    }
    for (i = 0; i < s_count; i++) {
        if (!written[i] && strcmp(s_saved[i], default_word(i)))
            fprintf(f, "%s = %s\n", s_game->defs[i].key, s_saved[i]);
    }
    write_sections(f);
    if (fclose(f) != 0 || !replace_file(tmp, s_path)) {
        fprintf(stderr, "port: can't write %s\n", s_path);
        remove(tmp);
    }
}

/* ---- the file's sections: the game's options and data (port_CfgGet) ----

   After the settings, the file has INI-style sections ("[options]", "[hiscores]", ...), each with
   "name = value" lines. They are kept in order as entries: a header (key and value NULL), a comment
   (key NULL, the line as it was) or a value. A value runs to the end of its line ('#' is only a
   comment at the start of a line here). Blank lines in a section aren't kept: one is written
   before each header. */

typedef struct CfgEntry {
    char *section;
    char *key;     /* NULL: a header (value NULL) or a comment line (value the line) */
    char *value;
} CfgEntry;

static CfgEntry *s_entries;
static int s_entryCount;

static char *dup_text(const char *s, size_t n)
{
    char *d = malloc(n + 1);

    if (d) {
        memcpy(d, s, n);
        d[n] = 0;
    }
    return d;
}

/* a new entry at index at (the end if at < 0) */
static void entry_insert(int at, const char *section, const char *key, size_t keyLen,
                         const char *value, size_t valueLen)
{
    CfgEntry *e = realloc(s_entries, (s_entryCount + 1) * sizeof(*s_entries));

    if (!e)
        return;
    s_entries = e;
    if (at < 0 || at > s_entryCount)
        at = s_entryCount;
    memmove(&s_entries[at + 1], &s_entries[at], (s_entryCount - at) * sizeof(*s_entries));
    s_entries[at].section = dup_text(section, strlen(section));
    s_entries[at].key = key ? dup_text(key, keyLen) : NULL;
    s_entries[at].value = value ? dup_text(value, valueLen) : NULL;
    s_entryCount++;
}

/* "[name]" in line: the name into out (64); 0 if it isn't a header */
static int parse_header(const char *line, char *out)
{
    const char *p = line, *e;

    while (*p == ' ' || *p == '\t')
        p++;
    if (*p != '[')
        return 0;
    e = strchr(++p, ']');
    if (!e || e == p || e - p >= 64)
        return 0;
    memcpy(out, p, e - p);
    out[e - p] = 0;
    return 1;
}

/* a line inside a section */
static void section_line(const char *section, const char *line)
{
    const char *p = line, *k, *v, *e;

    while (*p == ' ' || *p == '\t')
        p++;
    if (!*p || *p == '\r' || *p == '\n')
        return;  /* blank: not kept */
    e = p + strcspn(p, "\r\n");
    if (*p == '#') {
        entry_insert(-1, section, NULL, 0, p, (size_t)(e - p));
        return;
    }
    k = p;
    while (p < e && *p != '=' && *p != ' ' && *p != '\t')
        p++;
    v = p;
    while (v < e && (*v == ' ' || *v == '\t'))
        v++;
    if (p == k || v >= e || *v != '=') {
        printf("port: %s: [%s] \"%.*s\" isn't name = value; dropped\n", s_path, section,
               (int)(e - line), line);
        return;
    }
    v++;
    while (v < e && (*v == ' ' || *v == '\t'))
        v++;
    while (e > v && (e[-1] == ' ' || e[-1] == '\t'))
        e--;
    entry_insert(-1, section, k, (size_t)(p - k), v, (size_t)(e - v));
}

static void write_sections(FILE *f)
{
    int n;

    for (n = 0; n < s_entryCount; n++) {
        CfgEntry *e = &s_entries[n];

        if (!e->key && !e->value)
            fprintf(f, "\n[%s]\n", e->section);
        else if (!e->key)
            fprintf(f, "%s\n", e->value);
        else
            fprintf(f, "%s = %s\n", e->key, e->value);
    }
}

const char *__cdecl port_CfgGet(const char *section, const char *key)
{
    int n;

    for (n = 0; n < s_entryCount; n++) {
        if (s_entries[n].key && !strcmp(s_entries[n].section, section) && !strcmp(s_entries[n].key, key))
            return s_entries[n].value;
    }
    return NULL;
}

void __cdecl port_CfgSet(const char *section, const char *key, const char *value)
{
    int n, last = -1;

    for (n = 0; n < s_entryCount; n++) {
        if (strcmp(s_entries[n].section, section))
            continue;
        last = n;
        if (s_entries[n].key && !strcmp(s_entries[n].key, key)) {
            char *v = dup_text(value, strlen(value));

            if (v) {
                free(s_entries[n].value);
                s_entries[n].value = v;
            }
            return;
        }
    }
    if (last < 0) {
        entry_insert(-1, section, NULL, 0, NULL, 0);  /* a new section, at the end */
        last = s_entryCount - 1;
    }
    entry_insert(last + 1, section, key, strlen(key), value, strlen(value));
}

void __cdecl port_CfgSave(void)
{
    save();
}

int __cdecl port_CfgHasFile(void)
{
    return s_path != NULL;
}

/* ---- the settings ---- */

void __cdecl port_SettingsLoad(const char *path)
{
    char section[64] = "";
    char line[1024];
    FILE *f;
    int i;

    if (!s_game)
        return;
    for (i = 0; i < s_count; i++)
        strcpy(s_saved[i], default_word(i));
    if (!path)
        return;
    s_path = malloc(strlen(path) + 1);
    if (!s_path)
        return;
    strcpy(s_path, path);
    f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        const char *v, *e;
        char word[WORD_MAX];
        char name[64];

        if (parse_header(line, name)) {  /* the game's sections from here on */
            strcpy(section, name);
            entry_insert(-1, section, NULL, 0, NULL, 0);
            continue;
        }
        if (section[0]) {
            section_line(section, line);
            continue;
        }
        add_line(line);
        i = parse_line(line, &v, &e);
        if (i == -2) {
            printf("port: %s: \"%.*s\" isn't a setting; kept as it is\n", path,
                   (int)strcspn(line, "\r\n"), line);
        } else if (i >= 0) {
            if ((size_t)(e - v) < WORD_MAX) {
                memcpy(word, v, e - v);
                word[e - v] = 0;
                if (word_normalise(i, word, s_saved[i])) {
                    if (s_game->loaded)
                        s_game->loaded(i, s_saved[i]);
                    continue;
                }
            }
            strcpy(s_saved[i], default_word(i));
            printf("port: %s: %s = %.*s isn't one of its values; %s\n", path, s_game->defs[i].key,
                   (int)(e - v), v, s_saved[i]);
        }
    }
    fclose(f);
    printf("port: settings from %s\n", path);
}

int __cdecl port_SettingArg(int setting, const char *word)
{
    if (!valid(setting))
        return 0;
    return word_normalise(setting, word, s_arg[setting]);
}

int __cdecl port_SettingArgKey(const char *key, const char *word)
{
    int i;

    for (i = 0; s_game && i < s_count; i++) {
        if (!strcmp(s_game->defs[i].key, key))
            return port_SettingArg(i, word);
    }
    return -1;
}

const char *__cdecl port_SettingArgWord(int setting)
{
    return valid(setting) ? s_arg[setting] : "";
}

void __cdecl port_SettingsApply(void)
{
    int i;

    for (i = 0; i < s_count; i++) {
        strcpy(s_running[i], s_arg[i][0] ? s_arg[i] : s_saved[i]);
        s_game->apply(i, s_running[i], 0);
    }
}

int __cdecl port_SettingAvailable(int setting)
{
    if (!valid(setting))
        return 1;
    return s_game->available ? s_game->available(setting) : 1;
}

const char *__cdecl port_SettingText(int setting)
{
    static char text[WORD_MAX + 2];
    const PortSettingDef *s;
    const char *word;
    int k, names = 0;

    if (!valid(setting))
        return "";
    s = &s_game->defs[setting];
    if (!port_SettingAvailable(setting))
        return "NOT FOUND";
    word = s->live ? running(setting) : s_saved[setting];
    k = word_index(setting, word);
    while (s->names && s->names[names])
        names++;
    if (k >= 0 && k < names) {
        strcpy(text, s->names[k]);
    } else {
        for (k = 0; word[k] && k < WORD_MAX - 1; k++)
            text[k] = (char)toupper((unsigned char)word[k]);
        text[k] = 0;
        /* a listed setting's value with no name of its own (an audio device): ".." where it's
           longer than a menu's items hold (32 characters) */
        if (s->words && k > 32)
            strcpy(text + 30, "..");
    }
    if (port_SettingPending(setting))
        strcat(text, "*");
    return text;
}

int __cdecl port_SettingPending(int setting)
{
    int p;

    if (!valid(setting))
        return 0;
    if (s_game->pending && (p = s_game->pending(setting)) >= 0)
        return p;
    if (s_game->defs[setting].live || !port_SettingAvailable(setting))
        return 0;
    return strcmp(s_saved[setting], s_running[setting]) != 0;
}

const char *__cdecl port_SettingPendingNote(int setting)
{
    const char *note = s_game->pendingNote ? s_game->pendingNote(setting) : NULL;

    return note ? note : "at the next start";
}

void __cdecl port_SettingStep(int setting, int dir)
{
    const PortSettingDef *s;
    const char *const *words;
    int k, count;

    if (!valid(setting) || !s_game->defs[setting].words)
        return;
    s = &s_game->defs[setting];
    words = word_list(setting);
    for (count = 0; words[count]; count++)
        ;
    k = word_index(setting, s->live ? running(setting) : s_saved[setting]);
    if (dir == 0)
        k = k + 1 < count ? k + 1 : 0;  /* from a value not on the list (-1): the first */
    else if (k < 0)
        k = 0;
    else if (k + dir >= 0 && k + dir < count)
        k += dir;
    else
        return;
    if (!strcmp(words[k], "on") && !port_SettingAvailable(setting))
        return;  /* not on without its data (off still is) */
    strcpy(s_saved[setting], words[k]);
    if (s->live) {
        strcpy(s_running[setting], words[k]);
        s_game->apply(setting, s_running[setting], 1);
    }
    printf("port: setting %s = %s%s%s%s\n", s->key, s_saved[setting], port_SettingPending(setting) ? " (" : "",
           port_SettingPending(setting) ? port_SettingPendingNote(setting) : "",
           port_SettingPending(setting) ? ")" : "");
    save();
}

int __cdecl port_SettingInt(int setting)
{
    if (!valid(setting))
        return 0;
    return atoi(s_running[setting]);
}

int __cdecl port_SettingSetText(int setting, const char *text)
{
    char norm[WORD_MAX];

    if (!valid(setting) || s_game->defs[setting].words || !word_normalise(setting, text, norm))
        return 0;
    strcpy(s_saved[setting], norm);
    strcpy(s_running[setting], norm);
    s_game->apply(setting, norm, 1);
    printf("port: setting %s = %s\n", s_game->defs[setting].key, norm);
    save();
    return 1;
}

const char *__cdecl port_SettingRunning(int setting)
{
    return valid(setting) ? s_running[setting] : "";
}

const char *__cdecl port_SettingSaved(int setting)
{
    return valid(setting) ? s_saved[setting] : "";
}

void __cdecl port_SettingSetInt(int setting, int value)
{
    char word[WORD_MAX], norm[WORD_MAX];

    if (!valid(setting) || s_game->defs[setting].words)
        return;
    snprintf(word, sizeof(word), "%d", value);
    if (!strcmp(word, s_running[setting]))  /* unchanged (a command line's value stays unsaved) */
        return;
    if (!word_normalise(setting, word, norm))
        return;
    strcpy(s_saved[setting], norm);
    strcpy(s_running[setting], norm);
    s_game->apply(setting, norm, 1);
    printf("port: setting %s = %s\n", s_game->defs[setting].key, norm);
    save();
}

/* ---- the typed settings' forms, the same in every game ---- */

/* player-name's value: up to 15 of the menu font's letters, digits, spaces, '.' and '-' (the
   lobby's names, HTNET_NAME_LEN); "" none */
int __cdecl port_SettingIsName(const char *word)
{
    const char *p;

    if (strlen(word) > 15)
        return 0;
    for (p = word; *p; p++) {
        if (!isalnum((unsigned char)*p) && *p != ' ' && *p != '.' && *p != '-')
            return 0;
    }
    return 1;
}

/* connect's and lobby-server's value: a host name or IPv4 address, then :PORT if any; "" none */
int __cdecl port_SettingIsAddress(const char *word)
{
    const char *colon = strchr(word, ':');
    const char *p;
    long port;

    if (!word[0])
        return 1;
    if (colon == word || strlen(word) > 63)
        return 0;
    for (p = word; *p && p != colon; p++) {
        if (!isalnum((unsigned char)*p) && *p != '.' && *p != '-')
            return 0;
    }
    if (colon) {
        if (!colon[1])
            return 0;
        for (p = colon + 1; *p; p++) {
            if (!isdigit((unsigned char)*p))
                return 0;
        }
        port = atol(colon + 1);
        if (port < 1 || port > 65535)
            return 0;
    }
    return 1;
}
