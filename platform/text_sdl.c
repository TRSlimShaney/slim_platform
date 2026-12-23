/* text_sdl.c - typing a line in a menu (port_text.h): an address, a name or a password, from
 * SDL's text input, with Backspace, Enter (kept), Esc (cancelled) and Ctrl+V. Moved from Port
 * Hydro's win_sdl.c (its MULTIPLAYER and LOBBY pages) for the platform's menu too.
 *
 * Normal C conventions.
 */
#include <string.h>

#include <SDL.h>

#include "port_sdl.h"
#include "port_text.h"

static int s_textOn;  /* 0 off, 1 typing, 2 Enter, -1 Esc */
static int s_textMax;
static char s_text[64];
static int s_textName;  /* port_TextBeginName: 1 a name (spaces, no ':') rather than an address;
                           port_TextBeginSecret: 2 a password (any printable character, its case
                           kept) */

static void text_Add(const char *in)
{
    size_t n = strlen(s_text);

    for (; *in && n < (size_t)s_textMax; in++) {
        char c = *in;

        if (s_textName == 2) {
            if (c >= ' ' && c <= '~') {
                s_text[n++] = c;  /* as typed: the menu shows stars */
                s_text[n] = 0;
            }
        } else if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.'
            || c == '-' || (c == ':' && !s_textName) || (c == ' ' && s_textName && n > 0)) {
            s_text[n++] = c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;  /* the menu font's case */
            s_text[n] = 0;
        }
    }
}

void __cdecl port_TextBegin(const char *text, int max)
{
    s_textName = 0;
    s_textMax = max < 1 ? 1 : max > (int)sizeof(s_text) - 1 ? (int)sizeof(s_text) - 1 : max;
    s_text[0] = 0;
    text_Add(text ? text : "");
    s_textOn = 1;
    SDL_StartTextInput();
}

/* the same for a name (PLAYER NAME): spaces too (not first), and no ':' */
void __cdecl port_TextBeginName(const char *text, int max)
{
    port_TextBegin(NULL, max);
    s_textName = 1;
    text_Add(text ? text : "");
}

/* the same for a password (the LOBBY page's PASSWORD): any printable character, its case kept;
   starts empty */
void __cdecl port_TextBeginSecret(int max)
{
    port_TextBegin(NULL, max);
    s_textName = 2;
}

int __cdecl port_TextPoll(char *out, int size)
{
    int r = s_textOn == 2 ? 1 : s_textOn == -1 ? -1 : 0;

    if (size > 0)
        SDL_strlcpy(out, s_text, (size_t)size);
    if (r)
        port_TextEnd();
    return r;
}

void __cdecl port_TextEnd(void)
{
    if (s_textOn)
        SDL_StopTextInput();
    s_textOn = 0;
}

/* an event while typing: 1 if it was the typing's */
int port_TextEvent(const SDL_Event *e)
{
    if (s_textOn != 1)
        return 0;
    if (e->type == SDL_TEXTINPUT) {
        text_Add(e->text.text);
        return 1;
    }
    if (e->type != SDL_KEYDOWN)
        return 0;
    switch (e->key.keysym.scancode) {
    case SDL_SCANCODE_BACKSPACE:
        if (s_text[0])
            s_text[strlen(s_text) - 1] = 0;
        return 1;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
        if (e->key.keysym.mod & KMOD_ALT)
            return 0;  /* Alt+Enter: the full screen's */
        s_textOn = 2;
        return 1;
    case SDL_SCANCODE_ESCAPE:
        s_textOn = -1;
        return 1;
    case SDL_SCANCODE_V:
        if ((e->key.keysym.mod & KMOD_CTRL) && SDL_HasClipboardText()) {
            char *clip = SDL_GetClipboardText();

            if (clip) {
                text_Add(clip);
                SDL_free(clip);
            }
        }
        return 1;
    default:
        return 0;
    }
}

/* what's typed so far, the typing left as it is */
void __cdecl port_TextPeek(char *out, int size)
{
    if (size > 0)
        SDL_strlcpy(out, s_text, (size_t)size);
}

int __cdecl port_TextActive(void)
{
    return s_textOn == 1;
}

