/* port_text.h - typing a line in a menu (platform/text_sdl.c): the platform's menu's text items
 * and Port Hydro's MULTIPLAYER and LOBBY pages.
 *
 * port_TextBegin: an address (letters, digits, '.', '-', ':'), upper case, at most max
 * characters, starting from text. port_TextBeginName: a name (spaces too, not first; no ':').
 * port_TextBeginSecret: a password (any printable character, its case kept), starting empty.
 * port_TextPoll: what is typed so far into out; 0 still typing, 1 Enter (kept), -1 Esc
 * (cancelled), when the typing has ended. port_TextActive: 1 while typing.
 */
#ifndef PORT_TEXT_H
#define PORT_TEXT_H

void __cdecl port_TextBegin(const char *text, int max);
void __cdecl port_TextBeginName(const char *text, int max);
void __cdecl port_TextBeginSecret(int max);
int __cdecl port_TextPoll(char *out, int size);
void __cdecl port_TextEnd(void);
int __cdecl port_TextActive(void);
void __cdecl port_TextPeek(char *out, int size);  /* port_TextPoll's copy, ending nothing */

#endif
