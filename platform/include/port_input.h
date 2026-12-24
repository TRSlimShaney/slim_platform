/* port_input.h - the SDL input layer (platform/input_sdl.c) as each game's input glue sees it (Hydro's
 * port_hydro/glue/dinput_port.c, Offroad's framework_port.cpp and controls_port.cpp). Shared by both
 * sides, so every function carries its convention: Hydro's glue is compiled with the fastcall default,
 * Offroad's and platform/ with the normal one. */
#ifndef PORT_INPUT_H
#define PORT_INPUT_H

#define PORT_MAX_JOYS 32  /* dinput.c's MAX_JOYS: joystick slots the config and menu can name */

/* GetAsyncKeyState for a Windows virtual-key code: 0x8000 while down, 0x0001 if it went down
   since the last call for this key. */
unsigned short __cdecl port_GetAsyncKeyState(int vk);

/* --key-log FILE (input_sdl.c): the keyboard as SDL saw it and as the game read it, to find
   dropped keys. port_KeyLogNote writes a line (dinput_port.c: key_Reset); port_KeyLogKeys gives
   the race's bound keys (up to 7) and whether key_Poll's latch holds each as already down, so
   that it reads as up until let go (dinput_port.c). */
void __cdecl port_KeyLogNote(const char *what);
int __cdecl port_KeyLogKeys(int *vk, int *latched);

/* Joystick slots. A slot keeps its number while the device is unplugged, and a device plugged
   back in gets its old slot, as DirectInput's enumeration kept a device's GUID. */
void __cdecl port_JoyInit(void);
void __cdecl port_JoyShutdown(void);
int __cdecl port_JoyCount(void);              /* slots used so far */
int __cdecl port_JoyIsAttached(int slot);
int __cdecl port_JoyHasRumble(int slot);
int __cdecl port_JoyOpen(int slot);           /* 1 if opened */
void __cdecl port_JoyClose(void);

/* Any slot as DirectInput's joystick state (DIJOYSTATE2) showed it, for a game that reads its
   controllers that way, several at once (Offroad's xbox_pad.cpp), apart from the open joystick
   above. Axes in -32768..32767 (y down), the first POV hat in hundredths of a degree clockwise
   from up (0xFFFFFFFF centred), up to 32 buttons. A game controller (pad 1) as SDL names its
   parts, for the game to lay out: x, y the left stick, rx, ry the right, z and rz the left and
   right triggers (0..32767), the d-pad the hat, the buttons SDL's (1 << SDL_CONTROLLER_BUTTON_A
   and on). Any other joystick (pad 0) as SDL has it: its axes in order (x, y, z, rx, ry, rz, the
   two sliders), hat 0, its buttons. port_JoyState returns 0 if the slot's device is unplugged
   (the state then zero and centred); port_JoyName gives its name ("" if none); port_JoyGuid its
   16-byte GUID. */
typedef struct PortJoyState {
    int pad;
    int x, y, z, rx, ry, rz;
    int slider[2];
    unsigned int pov;
    unsigned int buttons;
} PortJoyState;
int __cdecl port_JoyState(int slot, PortJoyState *state);
int __cdecl port_JoyStateRaw(int slot, PortJoyState *state);  /* as it is, while the menu holds it too (binding) */
const char *__cdecl port_JoyName(int slot);
void __cdecl port_JoyGuid(int slot, unsigned char guid[16]);

/* The open joystick as DirectInput's joystick format showed it after joy_Setup: x, y and z in
   -100..100 (y down, as DirectInput's), and up to 32 buttons. Returns 0 if it has gone. */
int __cdecl port_JoyRead(int *x, int *y, int *z, unsigned int *buttons);

/* Force feedback, levels 0-100 (0 stops). The rumble loops until changed; the jolt plays once
   for ms milliseconds over it. */
void __cdecl port_JoySetRumble(int freq, int level);
void __cdecl port_JoyJolt(int level, int ms);
void __cdecl port_JoyUpdateRumble(void);      /* once a frame */

/* The arcade's force feedback (the ffb setting; docs/force_feedback.md). phys.c says when a boat
   is attached to the wheel and gives its force each step, -1..1, positive to the right
   (dinput_port.c); port_JoyWheel plays it as the arcade's DAC value, -128..127, negative to the
   right (input_sdl.c: nothing unless the open joystick is playing arcade force feedback). */
void __cdecl port_WheelAttach(int on);
void __cdecl port_WheelForce(float force);
void __cdecl port_JoyWheel(int dac);
int __cdecl port_JoyWheelOn(void);              /* 1 while that plays on the open joystick */
int __cdecl port_JoyIsWheel(void);              /* 1 if it is steered as a wheel (controller) */
int __cdecl port_JoySlotIsWheel(int slot);      /* the same of any slot: 1, 0, or -1: the setting says a gamepad */

/* The track and boat screens' pits (wpr_select.c, dinput_port.c). On a wheel (port_JoyIsWheel)
   they are chosen by its position: port_SelectWheel, once a select tick, gives the place
   the cursor goes to (locked: a bit for each locked place), or -1 to step as the PC does.
   port_SelectWheelReset: a screen starts, so the wheel follows the cursor to begin with.
   port_SelectWheelHold: picked, so no force, as the arcade. */
int __cdecl port_SelectWheel(int pos, unsigned int locked);
void __cdecl port_SelectWheelReset(void);
void __cdecl port_SelectWheelHold(void);

/* High-score entry (wpr_hiscore.c, dinput_port.c). While the arcade's force plays the letter is
   chosen by the wheel's position (port_JoyIsWheel), as the arcade's: port_InitialsWheel, once an entry tick, gives
   the place in the row of 41 the cursor goes to, or -1 to step as the PC does. */
int __cdecl port_InitialsWheel(int pos);

/* Game controllers for the menu (platform/menu.c), whichever is plugged in, apart from
   the one the game drives with: the D-pad or left stick (PORT_PAD_UP..RIGHT), A and B, held now;
   and Start, pressed this frame (port_PadStart: once per press). port_JoyIsPad: the joystick the
   game has open is a game controller, so its buttons aren't the original's "any button
   selects". */
#define PORT_PAD_UP 1
#define PORT_PAD_DOWN 2
#define PORT_PAD_LEFT 4
#define PORT_PAD_RIGHT 8
#define PORT_PAD_A 0x10
#define PORT_PAD_B 0x20
#define PORT_PAD_BACK 0x40   /* Back (View) and Start (Menu): the platform's menu (menu.c) */
#define PORT_PAD_START 0x80
#define PORT_PAD_GUIDE 0x100  /* the Xbox (Guide, PS) button */
unsigned int __cdecl port_PadMenuState(int dpad);  /* dpad 0: not the open pad's (binding) */
int __cdecl port_PadStart(void);
int __cdecl port_JoyIsPad(void);

/* A plain joystick's POV hats, which port_JoyRead gives as the buttons after the device's own
   (each hat's up, right, down, left, while they fit in 32), so they can be bound as buttons.
   port_JoyHatBits: those bits, for the open joystick. port_JoyHatDirs: hat 0 now, as
   PORT_PAD_UP..RIGHT (the menus). port_JoyButtonName: a hat button's name ("POV UP", "P2 LT",
   at most 7 characters) into out, 1 if it is one. */
unsigned int __cdecl port_JoyHatBits(void);

/* Outside a race (dinput_port.c): the open joystick's THROTTLE FRWD or BOOST button is down
   (accept; any button but THROTTLE BACK when neither is bound), or its THROTTLE BACK (back). */
int __cdecl port_JoyAccept(void);
int __cdecl port_JoyBack(void);
unsigned int __cdecl port_JoyButtonsRaw(void);  /* port_JoyRead's buttons, while the menu holds them too */
int __cdecl port_JoyBackPressed(void);  /* THROTTLE BACK went down this frame (the front end's back) */
void __cdecl port_JoyResumeRace(void);  /* the menu closes into a race: held buttons and axes count */
unsigned int __cdecl port_JoyHatDirs(void);
int __cdecl port_JoyButtonName(int button, char *out);

#endif
