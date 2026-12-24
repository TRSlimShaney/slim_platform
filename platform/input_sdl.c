/* input_sdl.c - the SDL side of the port's input (port_hydro/glue/dinput_port.c, port_input.h):
 * the keyboard by Windows virtual-key code, and joysticks and game controllers in DirectInput's
 * shape.
 *
 * Keys: the game names keys by Windows virtual-key code (its bindings in Hydro.cfg, the key
 * names in pcmenu.cpp's g_keyNames). Each code is mapped to the physical key that has it on a
 * US layout (SDL scancodes); a key with no code (or a code with no key here) is never down.
 * The OEM punctuation keys are positional, so on other layouts the menu may name a key by its
 * US position.
 *
 * Joysticks: each SDL joystick gets a slot, in the order they are found. A game controller
 * (anything in SDL's controller database, such as an Xbox or PlayStation pad) reads as the
 * Xbox pad read through DirectInput on the original: x and y are the left stick, z is the two
 * triggers on one axis (left trigger down to -100 in the game's view, which negates z, right
 * trigger up to 100, so "throttle on Z" accelerates with the right trigger and brakes with the
 * left), and the buttons are A, B, X, Y, LB, RB, Back, Start, left stick, right stick. Any other
 * device (a wheel, a flight stick) gives its first three axes and its first 32 buttons; with the
 * pedals setting on, y is the brake less the gas (port_PedalsY).
 *
 * Force feedback is SDL's rumble: the game's looping triangle-wave rumble and its 100 ms jolt
 * become motor levels, the jolt on top of the rumble while it plays. With the ffb setting at
 * arcade, a wheel or stick that can play a constant force gets the arcade's steering force in
 * their place (SDL haptics; docs/force_feedback.md).
 */

#include <SDL.h>
#include <stdio.h>
#include <string.h>

#include "port_sdl.h"
#include "port_input.h"

/* -- keyboard --------------------------------------------------------------------------------- */

typedef struct VkKey {
    unsigned char vk;
    SDL_Scancode sc;
} VkKey;

/* Virtual-key code to physical key (US positions). A code can have several keys
   (VK_SHIFT: either shift; VK_RETURN: both Enter keys). */
static const VkKey s_vkKeys[] = {
    { 0x08, SDL_SCANCODE_BACKSPACE }, { 0x09, SDL_SCANCODE_TAB },
    { 0x0C, SDL_SCANCODE_CLEAR }, { 0x0D, SDL_SCANCODE_RETURN }, { 0x0D, SDL_SCANCODE_KP_ENTER },
    { 0x10, SDL_SCANCODE_LSHIFT }, { 0x10, SDL_SCANCODE_RSHIFT },
    { 0x11, SDL_SCANCODE_LCTRL }, { 0x11, SDL_SCANCODE_RCTRL },
    { 0x12, SDL_SCANCODE_LALT }, { 0x12, SDL_SCANCODE_RALT },
    { 0x13, SDL_SCANCODE_PAUSE }, { 0x14, SDL_SCANCODE_CAPSLOCK }, { 0x1B, SDL_SCANCODE_ESCAPE },
    { 0x20, SDL_SCANCODE_SPACE }, { 0x21, SDL_SCANCODE_PAGEUP }, { 0x22, SDL_SCANCODE_PAGEDOWN },
    { 0x23, SDL_SCANCODE_END }, { 0x24, SDL_SCANCODE_HOME },
    { 0x25, SDL_SCANCODE_LEFT }, { 0x26, SDL_SCANCODE_UP }, { 0x27, SDL_SCANCODE_RIGHT },
    { 0x28, SDL_SCANCODE_DOWN }, { 0x2C, SDL_SCANCODE_PRINTSCREEN },
    { 0x2D, SDL_SCANCODE_INSERT }, { 0x2E, SDL_SCANCODE_DELETE },
    { '0', SDL_SCANCODE_0 }, { '1', SDL_SCANCODE_1 }, { '2', SDL_SCANCODE_2 },
    { '3', SDL_SCANCODE_3 }, { '4', SDL_SCANCODE_4 }, { '5', SDL_SCANCODE_5 },
    { '6', SDL_SCANCODE_6 }, { '7', SDL_SCANCODE_7 }, { '8', SDL_SCANCODE_8 },
    { '9', SDL_SCANCODE_9 },
    { 'A', SDL_SCANCODE_A }, { 'B', SDL_SCANCODE_B }, { 'C', SDL_SCANCODE_C },
    { 'D', SDL_SCANCODE_D }, { 'E', SDL_SCANCODE_E }, { 'F', SDL_SCANCODE_F },
    { 'G', SDL_SCANCODE_G }, { 'H', SDL_SCANCODE_H }, { 'I', SDL_SCANCODE_I },
    { 'J', SDL_SCANCODE_J }, { 'K', SDL_SCANCODE_K }, { 'L', SDL_SCANCODE_L },
    { 'M', SDL_SCANCODE_M }, { 'N', SDL_SCANCODE_N }, { 'O', SDL_SCANCODE_O },
    { 'P', SDL_SCANCODE_P }, { 'Q', SDL_SCANCODE_Q }, { 'R', SDL_SCANCODE_R },
    { 'S', SDL_SCANCODE_S }, { 'T', SDL_SCANCODE_T }, { 'U', SDL_SCANCODE_U },
    { 'V', SDL_SCANCODE_V }, { 'W', SDL_SCANCODE_W }, { 'X', SDL_SCANCODE_X },
    { 'Y', SDL_SCANCODE_Y }, { 'Z', SDL_SCANCODE_Z },
    { 0x60, SDL_SCANCODE_KP_0 }, { 0x61, SDL_SCANCODE_KP_1 }, { 0x62, SDL_SCANCODE_KP_2 },
    { 0x63, SDL_SCANCODE_KP_3 }, { 0x64, SDL_SCANCODE_KP_4 }, { 0x65, SDL_SCANCODE_KP_5 },
    { 0x66, SDL_SCANCODE_KP_6 }, { 0x67, SDL_SCANCODE_KP_7 }, { 0x68, SDL_SCANCODE_KP_8 },
    { 0x69, SDL_SCANCODE_KP_9 }, { 0x6A, SDL_SCANCODE_KP_MULTIPLY },
    { 0x6B, SDL_SCANCODE_KP_PLUS }, { 0x6D, SDL_SCANCODE_KP_MINUS },
    { 0x6E, SDL_SCANCODE_KP_PERIOD }, { 0x6F, SDL_SCANCODE_KP_DIVIDE },
    { 0x70, SDL_SCANCODE_F1 }, { 0x71, SDL_SCANCODE_F2 }, { 0x72, SDL_SCANCODE_F3 },
    { 0x73, SDL_SCANCODE_F4 }, { 0x74, SDL_SCANCODE_F5 }, { 0x75, SDL_SCANCODE_F6 },
    { 0x76, SDL_SCANCODE_F7 }, { 0x77, SDL_SCANCODE_F8 }, { 0x78, SDL_SCANCODE_F9 },
    { 0x79, SDL_SCANCODE_F10 }, { 0x7A, SDL_SCANCODE_F11 }, { 0x7B, SDL_SCANCODE_F12 },
    { 0x90, SDL_SCANCODE_NUMLOCKCLEAR }, { 0x91, SDL_SCANCODE_SCROLLLOCK },
    { 0xA0, SDL_SCANCODE_LSHIFT }, { 0xA1, SDL_SCANCODE_RSHIFT },
    { 0xA2, SDL_SCANCODE_LCTRL }, { 0xA3, SDL_SCANCODE_RCTRL },
    { 0xA4, SDL_SCANCODE_LALT }, { 0xA5, SDL_SCANCODE_RALT },
    { 0xBA, SDL_SCANCODE_SEMICOLON }, { 0xBB, SDL_SCANCODE_EQUALS },
    { 0xBC, SDL_SCANCODE_COMMA }, { 0xBD, SDL_SCANCODE_MINUS }, { 0xBE, SDL_SCANCODE_PERIOD },
    { 0xBF, SDL_SCANCODE_SLASH }, { 0xC0, SDL_SCANCODE_GRAVE },
    { 0xDB, SDL_SCANCODE_LEFTBRACKET }, { 0xDC, SDL_SCANCODE_BACKSLASH },
    { 0xDC, SDL_SCANCODE_NONUSHASH }, { 0xDD, SDL_SCANCODE_RIGHTBRACKET },
    { 0xDE, SDL_SCANCODE_APOSTROPHE }, { 0xE2, SDL_SCANCODE_NONUSBACKSLASH },
};

#define VK_LBUTTON_ 0x01
#define VK_RBUTTON_ 0x02
#define VK_MBUTTON_ 0x04
#define VK_RETURN_ 0x0D

static unsigned char s_vkPressed[256];  /* went down since the last port_GetAsyncKeyState */
static unsigned char s_vkMenu[256];     /* went down (or repeated) since port_InputMenuKey asked */
static int s_hold;  /* the platform's menu (menu.c): 1 open, the game reads nothing; 2 closed,
                       but what was pressed in it is still down (s_touched, s_padBlock) */
static unsigned char s_touched[256];  /* keys pressed while it was open: not the game's until let go */
static int s_padBlock;  /* closed with a game controller's button down: no joystick until let go */
static int port_InputStillHeld(void);
static int s_altEnter;  /* Enter went down with Alt (win_sdl.c's full-screen toggle): the game
                           doesn't see it until it comes up */

/* Scripted keys (win_sdl.c's --key FRAME:VK[:LEN]), for runs nobody watches: each holds its key
   down from the start of frame FRAME for LEN frames. */
typedef struct ScriptKey {
    long frame;
    long len;
    unsigned char vk;
} ScriptKey;

/* --key-log FILE: each key's press and release as SDL delivered it, the window's focus, the
   game's key_Reset, and each change of a race key's state as the game reads it (up, down, or
   down but held by key_Poll's latch, which reads as up until the key is let go). A key that
   didn't work shows as no press at all (the keyboard or Windows never sent it) or as LATCHED
   (the game ignored it). */
static FILE *s_keyLog;
static long s_keyLogFrame;
static int s_keyLogState[7];
static const char *const s_keyLogNames[7] = { "LEFT", "RIGHT", "ACCEL", "BRAKE", "BUTTON1 (boost)",
                                              "BUTTON2", "JUMP" };

int port_InputSetKeyLog(const char *path)
{
    s_keyLog = fopen(path, "w");
    if (!s_keyLog)
        return 0;
    fprintf(s_keyLog, "frame ms event\n");
    fflush(s_keyLog);
    return 1;
}

void __cdecl port_KeyLogNote(const char *what)
{
    if (!s_keyLog)
        return;
    fprintf(s_keyLog, "%ld %u %s\n", s_keyLogFrame, (unsigned)SDL_GetTicks(), what);
    fflush(s_keyLog);
}

static int port_VkHeld(int vk);

/* once a frame: the race keys' states as the game would read them */
static void port_KeyLogFrame(long frame)
{
    static const char *const states[3] = { "up", "down", "LATCHED (held, but the game reads it as up)" };
    int vk[7], latched[7], n, i, st;
    char line[128];

    s_keyLogFrame = frame;
    if (!s_keyLog)
        return;
    n = port_KeyLogKeys(vk, latched);
    for (i = 0; i < n; i++) {
        st = !vk[i] || !port_VkHeld(vk[i]) ? 0 : latched[i] ? 2 : 1;
        if (st != s_keyLogState[i]) {
            s_keyLogState[i] = st;
            SDL_snprintf(line, sizeof(line), "game: %s (vk %02X) %s", s_keyLogNames[i], vk[i], states[st]);
            port_KeyLogNote(line);
        }
    }
}

static ScriptKey s_script[4096];  /* lancheck.py --wiggle gives hundreds */
static int s_scriptCount;
static unsigned char s_vkScripted[256];

int port_InputScriptKey(long frame, int vk, long len)
{
    if (s_scriptCount >= (int)SDL_arraysize(s_script) || vk <= 0 || vk > 255 || len < 1)
        return 0;
    s_script[s_scriptCount].frame = frame;
    s_script[s_scriptCount].len = len;
    s_script[s_scriptCount].vk = (unsigned char)vk;
    s_scriptCount++;
    return 1;
}

/* At the start of each frame's message pass. */
static void port_PadFrame(void);
static void port_PadScriptFrame(long frame);
static void port_PadScriptAttach(void);
static void port_OwnWheelFrame(void);

void port_InputFrame(long frame)
{
    int i;

    port_KeyLogFrame(frame);
    port_PadScriptFrame(frame);
    port_OwnWheelFrame();
    port_PadFrame();
    memset(s_vkScripted, 0, sizeof(s_vkScripted));
    for (i = 0; i < s_scriptCount; i++) {
        if (frame >= s_script[i].frame && frame < s_script[i].frame + s_script[i].len) {
            if (frame == s_script[i].frame) {
                s_vkPressed[s_script[i].vk] = 1;
                s_vkMenu[s_script[i].vk] = 1;
                if (s_hold == 1)
                    s_touched[s_script[i].vk] = 1;
                SDL_Log("port: frame %ld: key %02X down", frame, s_script[i].vk);
            }
            s_vkScripted[s_script[i].vk] = 1;
        }
    }
    if (s_hold == 2 && !port_InputStillHeld())
        s_hold = 0;
}

#define PAD_MENU_BUTTONS (PORT_PAD_A | PORT_PAD_B | PORT_PAD_BACK | PORT_PAD_START | PORT_PAD_GUIDE)

/* after the menu closed: forgets each key pressed in it once it is let go, and the joystick's
   block once its buttons are; 1 while any of that is still down */
static int port_InputStillHeld(void)
{
    int i, any = 0;

    for (i = 0; i < 256; i++) {
        if (s_touched[i] && !s_vkScripted[i] && !port_VkHeld(i) &&
            !((i == VK_LBUTTON_ || i == VK_RBUTTON_ || i == VK_MBUTTON_) && SDL_GetMouseState(NULL, NULL)))
            s_touched[i] = 0;
        any |= s_touched[i];
    }
    if (s_padBlock && !(port_PadMenuRaw(1) & PAD_MENU_BUTTONS))
        s_padBlock = 0;
    return any || s_padBlock;
}

void port_InputHold(int on)
{
    if (on) {
        s_hold = 1;
        memset(s_touched, 0, sizeof(s_touched));
    } else if (s_hold) {
        s_padBlock = (port_PadMenuRaw(1) & PAD_MENU_BUTTONS) != 0;
        s_hold = port_InputStillHeld() ? 2 : 0;
    }
    memset(s_vkPressed, 0, sizeof(s_vkPressed));
}

int port_InputHeld(void)
{
    return s_hold != 0;
}

int port_InputMenuKey(int vk)
{
    int down = s_vkMenu[vk & 0xFF];

    s_vkMenu[vk & 0xFF] = 0;
    return down;
}

int port_InputMenuAnyKey(int after)
{
    int vk;

    for (vk = after + 1; vk < 256; vk++) {
        if (s_vkMenu[vk])
            return vk;
    }
    return 0;
}

void port_InputMenuClear(void)
{
    memset(s_vkMenu, 0, sizeof(s_vkMenu));
}

/* SDL key and mouse-button presses, for GetAsyncKeyState's "pressed since last asked" bit. */
void port_InputEvent(const SDL_Event *e)
{
    size_t i;

    if (s_keyLog) {
        char line[128];

        line[0] = 0;
        if ((e->type == SDL_KEYDOWN && !e->key.repeat) || e->type == SDL_KEYUP)
            SDL_snprintf(line, sizeof(line), "sdl: %s %s (scancode %d)", SDL_GetScancodeName(e->key.keysym.scancode),
                         e->type == SDL_KEYDOWN ? "pressed" : "released", (int)e->key.keysym.scancode);
        else if (e->type == SDL_WINDOWEVENT && e->window.event == SDL_WINDOWEVENT_FOCUS_LOST)
            SDL_snprintf(line, sizeof(line), "window: focus lost");
        else if (e->type == SDL_WINDOWEVENT && e->window.event == SDL_WINDOWEVENT_FOCUS_GAINED)
            SDL_snprintf(line, sizeof(line), "window: focus gained");
        else if (e->type == SDL_WINDOWEVENT && e->window.event == SDL_WINDOWEVENT_MINIMIZED)
            SDL_snprintf(line, sizeof(line), "window: minimized");
        if (line[0])
            port_KeyLogNote(line);
    }
    switch (e->type) {
    case SDL_KEYDOWN:
        for (i = 0; i < SDL_arraysize(s_vkKeys); i++) {
            if (s_vkKeys[i].sc == e->key.keysym.scancode) {
                s_vkMenu[s_vkKeys[i].vk] = 1;  /* the menu's: repeats too */
                if (s_hold == 1)
                    s_touched[s_vkKeys[i].vk] = 1;
            }
        }
        if (e->key.repeat)
            break;
        if ((e->key.keysym.scancode == SDL_SCANCODE_RETURN ||
             e->key.keysym.scancode == SDL_SCANCODE_KP_ENTER) && (e->key.keysym.mod & KMOD_ALT)) {
            s_altEnter = 1;
            break;
        }
        for (i = 0; i < SDL_arraysize(s_vkKeys); i++) {
            if (s_vkKeys[i].sc == e->key.keysym.scancode)
                s_vkPressed[s_vkKeys[i].vk] = 1;
        }
        break;
    case SDL_KEYUP:
        if (e->key.keysym.scancode == SDL_SCANCODE_RETURN ||
            e->key.keysym.scancode == SDL_SCANCODE_KP_ENTER)
            s_altEnter = 0;
        break;
    case SDL_MOUSEBUTTONDOWN:
        if (s_hold == 1)
            s_touched[e->button.button == SDL_BUTTON_LEFT ? VK_LBUTTON_ : e->button.button == SDL_BUTTON_RIGHT
                      ? VK_RBUTTON_ : VK_MBUTTON_] = 1;
        if (e->button.button == SDL_BUTTON_LEFT)
            s_vkPressed[VK_LBUTTON_] = 1;
        else if (e->button.button == SDL_BUTTON_RIGHT)
            s_vkPressed[VK_RBUTTON_] = 1;
        else if (e->button.button == SDL_BUTTON_MIDDLE)
            s_vkPressed[VK_MBUTTON_] = 1;
        break;
    case SDL_JOYDEVICEADDED:
    case SDL_JOYDEVICEREMOVED:
        port_JoyDeviceEvent(e);
        break;
    }
}

/* the key is down now, as SDL has it (without port_GetAsyncKeyState's pressed bit) */
static int port_VkHeld(int vk)
{
    const Uint8 *keys = SDL_GetKeyboardState(NULL);
    size_t i;

    for (i = 0; i < SDL_arraysize(s_vkKeys); i++) {
        if (s_vkKeys[i].vk == vk && keys[s_vkKeys[i].sc])
            return 1;
    }
    return 0;
}

unsigned short __cdecl port_GetAsyncKeyState(int vk)
{
    const Uint8 *keys = SDL_GetKeyboardState(NULL);
    unsigned short state = 0;
    Uint32 mouse;
    size_t i;

    vk &= 0xFF;
    if (s_hold == 1 || (s_hold == 2 && s_touched[vk])) {
        s_vkPressed[vk] = 0;
        return 0;
    }
    if (vk == VK_LBUTTON_ || vk == VK_RBUTTON_ || vk == VK_MBUTTON_) {
        mouse = SDL_GetMouseState(NULL, NULL);
        if ((vk == VK_LBUTTON_ && (mouse & SDL_BUTTON_LMASK)) ||
            (vk == VK_RBUTTON_ && (mouse & SDL_BUTTON_RMASK)) ||
            (vk == VK_MBUTTON_ && (mouse & SDL_BUTTON_MMASK)))
            state = 0x8000;
    } else if (s_vkScripted[vk]) {
        state = 0x8000;
    } else if (vk == VK_RETURN_ && s_altEnter) {
        /* the full-screen toggle's Enter */
    } else {
        for (i = 0; i < SDL_arraysize(s_vkKeys); i++) {
            if (s_vkKeys[i].vk == vk && keys[s_vkKeys[i].sc]) {
                state = 0x8000;
                break;
            }
        }
    }
    if (s_vkPressed[vk]) {
        s_vkPressed[vk] = 0;
        state |= 1;
    }
    return state;
}

/* -- joysticks -------------------------------------------------------------------------------- */

typedef struct JoySlot {
    SDL_JoystickGUID guid;
    SDL_JoystickID id;  /* -1 while unplugged */
} JoySlot;

static JoySlot s_slots[PORT_MAX_JOYS];
static int s_slotCount;

/* port_JoyState's own handles, a slot's while its device is plugged in */
static SDL_Joystick *s_rawJoy[PORT_MAX_JOYS];
static SDL_GameController *s_rawPad[PORT_MAX_JOYS];

static void port_RawClose(int slot)
{
    if (s_rawPad[slot])
        SDL_GameControllerClose(s_rawPad[slot]);
    else if (s_rawJoy[slot])
        SDL_JoystickClose(s_rawJoy[slot]);
    s_rawPad[slot] = NULL;
    s_rawJoy[slot] = NULL;
}
static int s_ready;

static int s_open = -1;  /* open slot */
static SDL_Joystick *s_joy;
static SDL_GameController *s_pad;

static int s_rumbleFreq;
static int s_rumbleLevel;
static int s_joltLevel;
static Uint32 s_joltEnd;
static Uint32 s_rumbleSent;  /* when the motors were last set, 0 = never */
static Uint16 s_sentLow, s_sentHigh;

/* the arcade's force feedback */
#define WHEEL_LENGTH 500   /* ms the effect plays: if the game stalls or hangs, so long at most */
#define WHEEL_REFRESH 200  /* ms between its restarts */

static int s_ffbMode;      /* PORT_FFB_* */
static int s_ffbGain = 100; /* ffb-gain, percent */
static int s_ffbFocus = 1;
static SDL_Haptic *s_haptic;
static SDL_HapticEffect s_wheel;
static int s_wheelId = -1;
static int s_wheelDac;     /* as asked for */
static Uint32 s_wheelRun;  /* when the effect was last started, or failed to */
static int s_wheelFailed;

/* a wheel the port reads itself (port_JoySetOwnWheel): SDL's virtual joystick, so its slot, its
   bindings and the rest are any joystick's */
static const PortOwnWheel *s_own;
static SDL_Joystick *s_ownJoy;

static void port_WheelOpen(void);
static void port_WheelClose(void);
static void port_JoySendRumble(int force);

/* separate pedals */
#define PEDAL_MOVED 2000   /* an axis this far from 0 has really been reported */
#define DF_VENDOR 0x046D   /* Logitech */
#define DF_PRODUCT 0xC294  /* the Driving Force, and newer wheels posing as one */
#define DF_REPORT 7        /* bytes: 3 the pedals combined (Y), 5 the gas, 6 the brake */

extern int g_portPedals;   /* dinput_port.c */
static int s_gasSeen, s_brakeSeen;
static SDL_hid_device *s_df;
static int s_dfTried;
static int s_dfKnown;      /* a report has had the layout above */
static int s_dfGas, s_dfBrake;

static void port_PedalsClose(void);

/* The slot for SDL device index i: its old slot if it was seen before (same GUID, unplugged),
   else a new one. */
static void port_JoyAdd(int index)
{
    SDL_JoystickGUID guid = SDL_JoystickGetDeviceGUID(index);
    SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(index);
    int i;

    for (i = 0; i < s_slotCount; i++) {
        if (s_slots[i].id == id)
            return;
    }
    for (i = 0; i < s_slotCount; i++) {
        if (s_slots[i].id == -1 && !memcmp(&s_slots[i].guid, &guid, sizeof(guid))) {
            s_slots[i].id = id;
            return;
        }
    }
    if (s_slotCount >= PORT_MAX_JOYS)
        return;
    s_slots[s_slotCount].guid = guid;
    s_slots[s_slotCount].id = id;
    SDL_Log("port: joystick %d: %s%s", s_slotCount, SDL_JoystickNameForIndex(index),
            SDL_IsGameController(index) ? " (game controller)" : "");
    s_slotCount++;
}

void port_JoySetOwnWheel(const PortOwnWheel *wheel)
{
    s_own = wheel;
}

int port_JoyOwnWheelOpen(void)
{
    return s_ownJoy && s_joy == s_ownJoy;
}

static void port_OwnWheelAttach(void)
{
    SDL_VirtualJoystickDesc desc;
    int index;

    if (!s_own || s_ownJoy)
        return;
    SDL_zero(desc);
    desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type = SDL_JOYSTICK_TYPE_WHEEL;
    desc.naxes = (Uint16)s_own->naxes;
    desc.nbuttons = (Uint16)s_own->nbuttons;
    desc.name = s_own->name;
    index = SDL_JoystickAttachVirtualEx(&desc);
    if (index < 0 || (s_ownJoy = SDL_JoystickOpen(index)) == NULL)
        SDL_Log("port: %s: no virtual joystick: %s", s_own->name, SDL_GetError());
}

/* once a frame: what the port has read, to SDL */
static void port_OwnWheelFrame(void)
{
    Sint16 axes[PORT_OWN_WHEEL_AXES];
    Uint32 buttons;
    int i;

    if (!s_ownJoy)
        return;
    s_own->read(axes, &buttons);
    for (i = 0; i < s_own->naxes; i++)
        SDL_JoystickSetVirtualAxis(s_ownJoy, i, axes[i]);
    for (i = 0; i < s_own->nbuttons; i++)
        SDL_JoystickSetVirtualButton(s_ownJoy, i, buttons >> i & 1);
    SDL_JoystickUpdate();
}

void port_JoyDeviceEvent(const SDL_Event *e)
{
    int i;

    if (!s_ready)
        return;
    if (e->type == SDL_JOYDEVICEADDED) {
        port_JoyAdd(e->jdevice.which);
        return;
    }
    for (i = 0; i < s_slotCount; i++) {
        if (s_slots[i].id == e->jdevice.which) {
            s_slots[i].id = -1;
            port_RawClose(i);
        }
    }
}

void __cdecl port_JoyInit(void)
{
    int i;

    if (SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) != 0) {
        SDL_Log("port: no joysticks: %s", SDL_GetError());
        return;
    }
    s_ready = 1;
    port_PadScriptAttach();
    port_OwnWheelAttach();
    for (i = 0; i < SDL_NumJoysticks(); i++)
        port_JoyAdd(i);
}

void __cdecl port_JoyShutdown(void)
{
    int i;

    port_JoyClose();
    for (i = 0; i < s_slotCount; i++)
        port_RawClose(i);
    if (s_ownJoy)
        SDL_JoystickClose(s_ownJoy);
    s_ownJoy = NULL;
    if (SDL_WasInit(SDL_INIT_HAPTIC))
        SDL_QuitSubSystem(SDL_INIT_HAPTIC);
    if (s_ready)
        SDL_QuitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER);
    s_ready = 0;
    s_slotCount = 0;
}

int __cdecl port_JoyCount(void)
{
    return s_slotCount;
}

static int port_JoyDeviceIndex(int slot)
{
    int i;

    if (slot < 0 || slot >= s_slotCount || s_slots[slot].id == -1)
        return -1;
    for (i = 0; i < SDL_NumJoysticks(); i++) {
        if (SDL_JoystickGetDeviceInstanceID(i) == s_slots[slot].id)
            return i;
    }
    return -1;
}

int __cdecl port_JoyIsAttached(int slot)
{
    return port_JoyDeviceIndex(slot) >= 0;
}

int __cdecl port_JoyHasRumble(int slot)
{
    SDL_Joystick *joy;
    int index;
    int rumble;

    if (slot == s_open && s_joy)
        return SDL_JoystickHasRumble(s_joy);
    index = port_JoyDeviceIndex(slot);
    if (index < 0)
        return 0;
    joy = SDL_JoystickOpen(index);  /* reference counted: cheap if it is open already */
    if (!joy)
        return 0;
    rumble = SDL_JoystickHasRumble(joy);
    SDL_JoystickClose(joy);
    return rumble;
}

/* SDL's hat as DirectInput's POV: hundredths of a degree clockwise from up */
static unsigned int port_HatPov(Uint8 hat)
{
    switch (hat) {
    case SDL_HAT_UP: return 0;
    case SDL_HAT_RIGHTUP: return 4500;
    case SDL_HAT_RIGHT: return 9000;
    case SDL_HAT_RIGHTDOWN: return 13500;
    case SDL_HAT_DOWN: return 18000;
    case SDL_HAT_LEFTDOWN: return 22500;
    case SDL_HAT_LEFT: return 27000;
    case SDL_HAT_LEFTUP: return 31500;
    }
    return 0xFFFFFFFFu;
}


/* while the platform's menu holds the input (port_InputHold), centred with nothing pressed */
int __cdecl port_JoyState(int slot, PortJoyState *st)
{
    int ok = port_JoyStateRaw(slot, st);

    if ((s_hold == 1 || s_padBlock) && ok) {
        int pad = st->pad;

        memset(st, 0, sizeof(*st));
        st->pad = pad;
        st->pov = 0xFFFFFFFFu;
    }
    return ok;
}

int __cdecl port_JoyStateRaw(int slot, PortJoyState *st)
{
    int index, i, n;
    SDL_Joystick *joy;
    SDL_GameController *pad;

    memset(st, 0, sizeof(*st));
    st->pov = 0xFFFFFFFFu;
    index = port_JoyDeviceIndex(slot);
    if (index < 0)
        return 0;
    if (!s_rawJoy[slot]) {
        if (SDL_IsGameController(index)) {
            s_rawPad[slot] = SDL_GameControllerOpen(index);
            if (s_rawPad[slot])
                s_rawJoy[slot] = SDL_GameControllerGetJoystick(s_rawPad[slot]);
        } else {
            s_rawJoy[slot] = SDL_JoystickOpen(index);
        }
        if (!s_rawJoy[slot]) {
            s_rawPad[slot] = NULL;
            return 0;
        }
    }
    joy = s_rawJoy[slot];
    pad = s_rawPad[slot];
    if (pad) {
        Uint8 hat = 0;

        st->pad = 1;
        st->x = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
        st->y = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
        st->rx = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX);
        st->ry = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTY);
        st->z = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
        st->rz = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
        for (i = 0; i < SDL_CONTROLLER_BUTTON_MAX && i < 32; i++) {
            if (SDL_GameControllerGetButton(pad, (SDL_GameControllerButton)i))
                st->buttons |= 1u << i;
        }
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP))
            hat |= SDL_HAT_UP;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT))
            hat |= SDL_HAT_RIGHT;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN))
            hat |= SDL_HAT_DOWN;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT))
            hat |= SDL_HAT_LEFT;
        st->pov = port_HatPov(hat);
    } else {
        int *axes[8] = { &st->x, &st->y, &st->z, &st->rx, &st->ry, &st->rz, &st->slider[0], &st->slider[1] };

        n = SDL_JoystickNumAxes(joy);
        for (i = 0; i < n && i < 8; i++)
            *axes[i] = SDL_JoystickGetAxis(joy, i);
        n = SDL_JoystickNumButtons(joy);
        for (i = 0; i < n && i < 32; i++) {
            if (SDL_JoystickGetButton(joy, i))
                st->buttons |= 1u << i;
        }
        if (SDL_JoystickNumHats(joy) > 0)
            st->pov = port_HatPov(SDL_JoystickGetHat(joy, 0));
    }
    return 1;
}

const char *__cdecl port_JoyName(int slot)
{
    int index = port_JoyDeviceIndex(slot);
    const char *name = index >= 0 ? SDL_JoystickNameForIndex(index) : NULL;

    return name ? name : "";
}

void __cdecl port_JoyGuid(int slot, unsigned char guid[16])
{
    memset(guid, 0, 16);
    if (slot >= 0 && slot < s_slotCount)
        memcpy(guid, s_slots[slot].guid.data, 16);
}

int __cdecl port_JoyOpen(int slot)
{
    int index;

    port_JoyClose();
    index = port_JoyDeviceIndex(slot);
    if (index < 0)
        return 0;
    if (SDL_IsGameController(index)) {
        s_pad = SDL_GameControllerOpen(index);
        if (s_pad)
            s_joy = SDL_GameControllerGetJoystick(s_pad);
    } else {
        s_joy = SDL_JoystickOpen(index);
    }
    if (!s_joy) {
        s_pad = NULL;
        return 0;
    }
    s_open = slot;
    s_rumbleFreq = s_rumbleLevel = s_joltLevel = 0;
    s_rumbleSent = 0;
    port_WheelOpen();
    return 1;
}

void __cdecl port_JoyClose(void)
{
    port_PedalsClose();
    port_WheelClose();
    if (port_JoyOwnWheelOpen())
        s_own->force(0);
    if (s_joy)
        SDL_JoystickRumble(s_joy, 0, 0, 0);
    if (s_pad)
        SDL_GameControllerClose(s_pad);
    else if (s_joy)
        SDL_JoystickClose(s_joy);
    s_pad = NULL;
    s_joy = NULL;
    s_open = -1;
}

/* -- game controllers for the menu ------------------------------------------------------------ */

/* Every game controller plugged in, opened for the menu (SDL counts the opens, so the one the
   game drives with can be open twice), and Start's press this frame. */
static SDL_GameController *s_menuPads[PORT_MAX_JOYS];
static int s_menuPadCount;
static int s_startDown, s_startPressed;

/* --background-input (several copies on one PC, each a player's): the copy reads its own joystick
   while another window has the focus (SDL's background joystick events), and its menus and Start
   answer only that one, not every pad plugged in, so one player's Start doesn't open every copy's
   menu. Its force feedback stays on without the focus. */
static int s_background;

void port_InputSetBackground(int on)
{
    s_background = on;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, on ? "1" : "0");
}

/* the pads the menus read: every game controller, or with --background-input the copy's own */
static int port_MenuPads(SDL_GameController **pads)
{
    int i;

    if (s_background) {
        pads[0] = s_pad;
        return s_pad != NULL;
    }
    for (i = 0; i < s_menuPadCount; i++)
        pads[i] = s_menuPads[i];
    return s_menuPadCount;
}

static void port_PadRefresh(void)
{
    int i, k, n = 0;
    SDL_JoystickID id;

    for (i = 0; i < s_menuPadCount; i++) {
        if (SDL_GameControllerGetAttached(s_menuPads[i]))
            s_menuPads[n++] = s_menuPads[i];
        else
            SDL_GameControllerClose(s_menuPads[i]);
    }
    s_menuPadCount = n;
    for (i = 0; i < SDL_NumJoysticks() && s_menuPadCount < PORT_MAX_JOYS; i++) {
        if (!SDL_IsGameController(i))
            continue;
        id = SDL_JoystickGetDeviceInstanceID(i);
        for (k = 0; k < s_menuPadCount; k++) {
            if (SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(s_menuPads[k])) == id)
                break;
        }
        if (k == s_menuPadCount && (s_menuPads[k] = SDL_GameControllerOpen(i)) != NULL)
            s_menuPadCount++;
    }
}

/* once a frame (port_InputFrame): the pads plugged in, and Start's press */
static void port_PadFrame(void)
{
    static int count = -1;
    SDL_GameController *pads[PORT_MAX_JOYS];
    int i, n, down = 0;

    if (!s_ready)
        return;
    if (SDL_NumJoysticks() != count) {
        count = SDL_NumJoysticks();
        port_PadRefresh();
    }
    n = port_MenuPads(pads);
    for (i = 0; i < n; i++)
        down |= SDL_GameControllerGetButton(pads[i], SDL_CONTROLLER_BUTTON_START);
    s_startPressed = down && !s_startDown;
    s_startDown = down;
}

/* dpad 0: not the d-pad of the pad the game has open (the Joystick page's binding items, where it
   binds as buttons 11-14, port_JoyRead), only its left stick */
/* the game's read, nothing while the platform's menu has the input */
unsigned int __cdecl port_PadMenuState(int dpad)
{
    return s_hold == 1 || s_padBlock ? 0 : port_PadMenuRaw(dpad);
}

unsigned int port_PadMenuRaw(int dpad)
{
    unsigned int b = 0;
    int i, n, x, y, d;
    SDL_GameController *p, *pads[PORT_MAX_JOYS];

    n = port_MenuPads(pads);
    for (i = 0; i < n; i++) {
        p = pads[i];
        d = dpad || s_pad == NULL || SDL_GameControllerGetJoystick(p) != s_joy;
        x = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTX);
        y = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTY);
        if ((d && SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_UP)) || y < -16000)
            b |= PORT_PAD_UP;
        if ((d && SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) || y > 16000)
            b |= PORT_PAD_DOWN;
        if ((d && SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) || x < -16000)
            b |= PORT_PAD_LEFT;
        if ((d && SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) || x > 16000)
            b |= PORT_PAD_RIGHT;
        if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_A))
            b |= PORT_PAD_A;
        if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_B))
            b |= PORT_PAD_B;
        if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_BACK))
            b |= PORT_PAD_BACK;
        if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_START))
            b |= PORT_PAD_START;
        if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_GUIDE))
            b |= PORT_PAD_GUIDE;
    }
    return b;
}

int __cdecl port_PadStart(void)
{
    return s_startPressed && s_hold != 1 && !s_padBlock;
}

int __cdecl port_JoyIsPad(void)
{
    return s_pad != NULL;
}

/* The open joystick's POV hats as buttons (the port's own). DirectInput showed the hats apart from
   the buttons, and the original read only the buttons, so a hat couldn't be bound. Each hat's up,
   right, down and left (SDL's hat bits, in that order) take the next four button bits after the
   device's own buttons, while they fit in the 32. A game controller's d-pad is its one hat in the
   same way, after its 10 buttons (PAD_BUTTONS: buttons 11-14, DP UP, DP RT, DP DN, DP LT), 2026-11-28:
   before, it only moved the menus' cursor and couldn't be bound. */
#define PAD_BUTTONS 10  /* port_JoyRead's order[] */

static int port_HatFirst(void)  /* the bit hat 0's up takes */
{
    int n;

    if (s_pad)
        return PAD_BUTTONS;
    n = SDL_JoystickNumButtons(s_joy);

    return n < 0 ? 0 : n > 32 ? 32 : n;
}

static int port_HatCount(void)
{
    int n = s_pad ? 1 : SDL_JoystickNumHats(s_joy);
    int room = (32 - port_HatFirst()) / 4;

    return n < 0 ? 0 : n > room ? room : n;
}

static unsigned int port_HatButtons(void)
{
    unsigned int b = 0;
    int first = port_HatFirst();
    int h;

    for (h = 0; h < port_HatCount(); h++)
        b |= (unsigned int)(SDL_JoystickGetHat(s_joy, h) & 0xF) << (first + 4 * h);
    return b;
}

/* the d-pad as SDL's hat bits (up 1, right 2, down 4, left 8) */
static Uint8 port_PadDpad(void)
{
    return (SDL_GameControllerGetButton(s_pad, SDL_CONTROLLER_BUTTON_DPAD_UP) ? SDL_HAT_UP : 0) |
           (SDL_GameControllerGetButton(s_pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) ? SDL_HAT_RIGHT : 0) |
           (SDL_GameControllerGetButton(s_pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN) ? SDL_HAT_DOWN : 0) |
           (SDL_GameControllerGetButton(s_pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT) ? SDL_HAT_LEFT : 0);
}

unsigned int __cdecl port_JoyHatBits(void)
{
    int n;

    if (!s_joy)
        return 0;
    n = port_HatCount() * 4;
    return n ? (n >= 32 ? 0xFFFFFFFFu : (1u << n) - 1) << port_HatFirst() : 0;
}

unsigned int __cdecl port_JoyHatDirs(void)
{
    Uint8 v;

    if (s_hold == 1 || s_padBlock || !s_joy || port_HatCount() < 1 || !SDL_JoystickGetAttached(s_joy))
        return 0;
    v = s_pad ? port_PadDpad() : SDL_JoystickGetHat(s_joy, 0);
    return (v & SDL_HAT_UP ? PORT_PAD_UP : 0) | (v & SDL_HAT_DOWN ? PORT_PAD_DOWN : 0) |
           (v & SDL_HAT_LEFT ? PORT_PAD_LEFT : 0) | (v & SDL_HAT_RIGHT ? PORT_PAD_RIGHT : 0);
}

int __cdecl port_JoyButtonName(int button, char *out)
{
    static const char *const dirs[4] = { "UP", "RT", "DN", "LT" };
    int k;

    if (!s_joy)
        return 0;
    k = button - 1 - port_HatFirst();
    if (k < 0 || k >= port_HatCount() * 4)
        return 0;
    if (s_pad)
        SDL_snprintf(out, 8, "DP %s", dirs[k]);  /* the value column holds 6 */
    else if (k < 4)
        SDL_snprintf(out, 8, "POV %s", dirs[k]);
    else
        SDL_snprintf(out, 8, "P%d %s", k / 4 + 1, dirs[k & 3]);
    return 1;
}

/* --pad F:BUTTON[:LEN]: a scripted press on a virtual game controller (SDL's), so runs nobody
   watches can drive the menus as a pad does: BUTTON is SDL's name (a, b, x, y, back, start,
   dpup, dpdown, dpleft, dpright, leftshoulder, ...), held from frame F for LEN frames. The virtual
   controller is plugged in at start-up when there is a script. hatup, hatdown, hatleft and
   hatright press the POV hat of a second virtual device, a plain joystick (2 axes, 4 buttons, 1
   hat: its hat is buttons 5-8 to the game), plugged in when the script has one. An axis's name
   (SDL's: leftx, lefty, rightx, righty, lefttrigger, righttrigger) pushes it all the way, the
   negative way with a - after it (leftx-); @ and a percentage after that, only so far (leftx-@40,
   righttrigger@60). */
#define PAD_SCRIPT_MAX 256
static struct {
    long frame, len;
    int button, percent;
} s_padScript[PAD_SCRIPT_MAX];
static int s_padScriptCount;
static SDL_Joystick *s_virtualPad;
static SDL_Joystick *s_virtualStick;  /* the hat's */
#define PAD_HAT_BASE 0x100  /* s_padScript's button for the hat: this plus SDL_HAT_UP etc. */
#define PAD_AXIS_BASE 0x200 /* for an axis: this plus SDL_GameControllerAxis, PAD_AXIS_NEG the - way */
#define PAD_AXIS_NEG 0x80

int __cdecl port_PadScript(long frame, const char *button, long len)
{
    int b = SDL_GameControllerGetButtonFromString(button);
    char axis[32];
    const char *part = strchr(button, '@');
    int percent = part ? SDL_atoi(part + 1) : 100;
    size_t n = part ? (size_t)(part - button) : strlen(button);
    int neg = n > 0 && button[n - 1] == '-';

    SDL_snprintf(axis, sizeof(axis), "%.*s", (int)(n - neg), button);
    if (b == SDL_CONTROLLER_BUTTON_INVALID && SDL_GameControllerGetAxisFromString(axis) != SDL_CONTROLLER_AXIS_INVALID)
        b = PAD_AXIS_BASE + SDL_GameControllerGetAxisFromString(axis) + (neg ? PAD_AXIS_NEG : 0);

    if (!strcmp(button, "hatup"))
        b = PAD_HAT_BASE + SDL_HAT_UP;
    else if (!strcmp(button, "hatdown"))
        b = PAD_HAT_BASE + SDL_HAT_DOWN;
    else if (!strcmp(button, "hatleft"))
        b = PAD_HAT_BASE + SDL_HAT_LEFT;
    else if (!strcmp(button, "hatright"))
        b = PAD_HAT_BASE + SDL_HAT_RIGHT;
    if (b == SDL_CONTROLLER_BUTTON_INVALID || s_padScriptCount >= PAD_SCRIPT_MAX || len < 1 || percent < 0 || percent > 100)
        return 0;
    s_padScript[s_padScriptCount].frame = frame;
    s_padScript[s_padScriptCount].len = len;
    s_padScript[s_padScriptCount].button = b;
    s_padScript[s_padScriptCount].percent = percent;
    s_padScriptCount++;
    return 1;
}

static void port_PadScriptAttach(void)
{
    SDL_VirtualJoystickDesc desc;
    int index, i, pad = 0, hat = 0;

    for (i = 0; i < s_padScriptCount; i++) {
        if (s_padScript[i].button >= PAD_HAT_BASE && s_padScript[i].button < PAD_AXIS_BASE)
            hat = 1;
        else
            pad = 1;
    }
    if (s_padScriptCount)  /* scripted runs have no one at the window, which may never get the focus */
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (hat && !s_virtualStick) {
        SDL_zero(desc);
        desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
        desc.type = SDL_JOYSTICK_TYPE_ARCADE_STICK;
        desc.naxes = 2;
        desc.nbuttons = 4;
        desc.nhats = 1;
        desc.name = "port --pad hat";
        index = SDL_JoystickAttachVirtualEx(&desc);
        if (index < 0 || (s_virtualStick = SDL_JoystickOpen(index)) == NULL)
            SDL_Log("port: --pad: no virtual joystick: %s", SDL_GetError());
        else
            SDL_Log("port: --pad: virtual joystick with a hat plugged in");
    }
    if (!pad || s_virtualPad)
        return;
    SDL_zero(desc);
    desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
    desc.naxes = SDL_CONTROLLER_AXIS_MAX;
    desc.nbuttons = SDL_CONTROLLER_BUTTON_MAX;
    desc.button_mask = (1u << (SDL_CONTROLLER_BUTTON_DPAD_RIGHT + 1)) - 1;  /* A..D-pad right */
    desc.axis_mask = (1u << SDL_CONTROLLER_AXIS_MAX) - 1;
    desc.name = "port --pad";
    index = SDL_JoystickAttachVirtualEx(&desc);
    if (index < 0 || (s_virtualPad = SDL_JoystickOpen(index)) == NULL) {
        SDL_Log("port: --pad: no virtual controller: %s", SDL_GetError());
        return;
    }
    SDL_Log("port: --pad: virtual controller plugged in");
}

static void port_PadScriptFrame(long frame)
{
    Uint8 down[SDL_CONTROLLER_BUTTON_MAX];
    Sint16 axes[SDL_CONTROLLER_AXIS_MAX];
    Uint8 hat = SDL_HAT_CENTERED;
    int i;

    if (!s_virtualPad && !s_virtualStick)
        return;
    memset(down, 0, sizeof(down));
    memset(axes, 0, sizeof(axes));
    /* a trigger's axis goes from end to end: its middle would be half pressed */
    axes[SDL_CONTROLLER_AXIS_TRIGGERLEFT] = axes[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = -32768;
    for (i = 0; i < s_padScriptCount; i++) {
        if (frame >= s_padScript[i].frame && frame < s_padScript[i].frame + s_padScript[i].len) {
            if (s_padScript[i].button >= PAD_AXIS_BASE) {
                int a = (s_padScript[i].button - PAD_AXIS_BASE) & ~PAD_AXIS_NEG;

                if (a == SDL_CONTROLLER_AXIS_TRIGGERLEFT || a == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)
                    axes[a] = (Sint16)(-32768 + 65535 * s_padScript[i].percent / 100);
                else
                    axes[a] = (Sint16)((s_padScript[i].button & PAD_AXIS_NEG ? -32768 : 32767) * s_padScript[i].percent / 100);
                if (frame == s_padScript[i].frame)
                    SDL_Log("port: frame %ld: pad %s%s", frame, SDL_GameControllerGetStringForAxis(a),
                            s_padScript[i].button & PAD_AXIS_NEG ? "-" : "");
                continue;
            }
            if (s_padScript[i].button >= PAD_HAT_BASE) {
                hat |= (Uint8)(s_padScript[i].button - PAD_HAT_BASE);
                if (frame == s_padScript[i].frame)
                    SDL_Log("port: frame %ld: hat %d down", frame, s_padScript[i].button - PAD_HAT_BASE);
                continue;
            }
            down[s_padScript[i].button] = 1;
            if (frame == s_padScript[i].frame)
                SDL_Log("port: frame %ld: pad %s down", frame,
                        SDL_GameControllerGetStringForButton(s_padScript[i].button));
        }
    }
    if (s_virtualPad) {
        for (i = 0; i < SDL_CONTROLLER_BUTTON_MAX; i++)
            SDL_JoystickSetVirtualButton(s_virtualPad, i, down[i]);
        for (i = 0; i < SDL_CONTROLLER_AXIS_MAX; i++)
            SDL_JoystickSetVirtualAxis(s_virtualPad, i, axes[i]);
    }
    if (s_virtualStick)
        SDL_JoystickSetVirtualHat(s_virtualStick, 0, hat);
    SDL_JoystickUpdate();
}

/* SDL's -32768..32767 to DirectInput's -100..100 range (joy_Setup's DIPROP_RANGE). */
static int port_Axis(int v)
{
    return ((v + 32768) * 200 + 32767) / 65535 - 100;
}

/* -- separate pedals -------------------------------------------------------------------------- */

static void port_PedalsClose(void)
{
    if (s_df)
        SDL_hid_close(s_df);
    s_df = NULL;
    s_dfTried = s_dfKnown = 0;
    s_gasSeen = s_brakeSeen = 0;
}

/* The original Driving Force's HID descriptor shows DirectInput the two pedals only combined, as
   Y, and keeps each one's byte in a vendor usage page (the layout is in Linux's hid-lg.c, which
   rewrites the descriptor for it). So its reports are read beside DirectInput. They're believed
   once one has the pedals' resting look, both bytes high and the combined one centred, in case a
   driver has rearranged them. */
static void port_DfPoll(void)
{
    SDL_hid_device_info *list;
    unsigned char r[64];
    int i, n, gas, brake, releaseOnly;

    if (!s_dfTried) {
        s_dfTried = 1;
        if (SDL_JoystickGetVendor(s_joy) != DF_VENDOR || SDL_JoystickGetProduct(s_joy) != DF_PRODUCT)
            return;
        list = SDL_hid_enumerate(DF_VENDOR, DF_PRODUCT);
        if (list)
            s_df = SDL_hid_open_path(list->path, 0);
        SDL_hid_free_enumeration(list);
        if (!s_df) {
            SDL_Log("port: pedals: can't read the Driving Force's reports; using its axes");
            return;
        }
        SDL_hid_set_nonblocking(s_df, 1);
    }
    if (!s_df)
        return;
    /* SDL takes only a joystick's return to rest while the window hasn't the keyboard's focus
       (SDL_PrivateJoystickAxis), and a linked game runs on without it: the same for these */
    releaseOnly = !SDL_GetKeyboardFocus() &&
                  !SDL_GetHintBoolean(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, SDL_FALSE);
    for (i = 0; i < 128; i++) { /* all that have queued: the last is now */
        n = SDL_hid_read(s_df, r, sizeof(r));
        if (n < 0) {
            SDL_Log("port: pedals: lost the Driving Force's reports; using its axes");
            SDL_hid_close(s_df);
            s_df = NULL;
            s_dfKnown = 0;
            return;
        }
        if (n == 0)
            return;
        if (n < DF_REPORT)
            continue;
        if (!s_dfKnown) {
            if (r[5] < 0xE0 || r[6] < 0xE0 || r[3] < 0x70 || r[3] > 0x8F)
                continue;
            s_dfKnown = 1;
            SDL_Log("port: pedals: the Driving Force's separate gas and brake");
        }
        gas = (255 - r[5]) * 100 / 255;
        brake = (255 - r[6]) * 100 / 255;
        if (!releaseOnly || gas < s_dfGas)
            s_dfGas = gas;
        if (!releaseOnly || brake < s_dfBrake)
            s_dfBrake = brake;
    }
}

/* One pedal's axis, high when released, as 0..100 pressed. Some wheels report the middle until a
   pedal is first touched, so until the axis has left it the pedal counts as released. */
static int port_Pedal(int v, int *seen)
{
    if (v > PEDAL_MOVED || v < -PEDAL_MOVED)
        *seen = 1;
    return *seen ? (32767 - v) * 100 / 65535 : 0;
}

/* The Y axis with the pedals setting on: brake less gas, so up (negative) is forward and both
   released is 0, as the game and its menus expect of a centred axis. A game controller's are its
   triggers. A wheel with only two axes has the pedals combined on Y already. */
static int port_PedalsY(int y, int z)
{
    if (s_pad)
        return z;
    port_DfPoll();
    if (s_dfKnown)
        return s_dfBrake - s_dfGas;
    if (SDL_JoystickNumAxes(s_joy) < 3)
        return y;
    return port_Pedal(SDL_JoystickGetAxis(s_joy, 2), &s_brakeSeen) -
           port_Pedal(SDL_JoystickGetAxis(s_joy, 1), &s_gasSeen);
}

static int port_JoyReadNow(int *x, int *y, int *z, unsigned int *buttons);

int __cdecl port_JoyRead(int *x, int *y, int *z, unsigned int *buttons)
{
    int ok = port_JoyReadNow(x, y, z, buttons);

    if (s_hold == 1 || s_padBlock)
        *x = *y = *z = 0, *buttons = 0;  /* the platform's menu has the input: centred, nothing */
    return ok;
}

/* the open joystick's buttons as port_JoyRead gives them, while the menu holds the input too (its
   binding items) */
unsigned int __cdecl port_JoyButtonsRaw(void)
{
    int x, y, z;
    unsigned int b;

    return port_JoyReadNow(&x, &y, &z, &b) ? b : 0;
}

static int port_JoyReadNow(int *x, int *y, int *z, unsigned int *buttons)
{
    unsigned int b = 0;
    int n, i;

    *x = *y = *z = 0;
    *buttons = 0;
    if (!s_joy || !SDL_JoystickGetAttached(s_joy))
        return 0;
    if (s_pad) {
        static const SDL_GameControllerButton order[] = {
            SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X,
            SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_LEFTSHOULDER,
            SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_CONTROLLER_BUTTON_BACK,
            SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_LEFTSTICK,
            SDL_CONTROLLER_BUTTON_RIGHTSTICK,
        };
        *x = port_Axis(SDL_GameControllerGetAxis(s_pad, SDL_CONTROLLER_AXIS_LEFTX));
        *y = port_Axis(SDL_GameControllerGetAxis(s_pad, SDL_CONTROLLER_AXIS_LEFTY));
        /* the triggers on one axis, as DirectInput shows an Xbox pad: left trigger +, right - */
        *z = port_Axis(SDL_GameControllerGetAxis(s_pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) -
                       SDL_GameControllerGetAxis(s_pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT));
        for (i = 0; i < (int)SDL_arraysize(order); i++) {
            if (SDL_GameControllerGetButton(s_pad, order[i]))
                b |= 1u << i;
        }
        b |= (unsigned int)port_PadDpad() << PAD_BUTTONS;  /* buttons 11-14 (port_HatFirst) */
    } else {
        n = SDL_JoystickNumAxes(s_joy);
        if (n > 0)
            *x = port_Axis(SDL_JoystickGetAxis(s_joy, 0));
        if (n > 1)
            *y = port_Axis(SDL_JoystickGetAxis(s_joy, 1));
        if (n > 2)
            *z = port_Axis(SDL_JoystickGetAxis(s_joy, 2));
        n = SDL_JoystickNumButtons(s_joy);
        if (n > 32)
            n = 32;
        for (i = 0; i < n; i++) {
            if (SDL_JoystickGetButton(s_joy, i))
                b |= 1u << i;
        }
        b |= port_HatButtons();
    }
    if (g_portPedals)
        *y = port_PedalsY(*y, *z);
    else if (s_dfTried)
        port_PedalsClose();
    *buttons = b;
    return 1;
}

/* Set the motors from the rumble and the jolt. The rumble's frequency (1-100 Hz) leans it
   towards the high-frequency motor. SDL limits one rumble's length, so a looping one is sent
   again every second. */
static void port_JoySendRumble(int force)
{
    Uint32 now = SDL_GetTicks();
    int low, high, jolt;
    Uint16 l, h;

    if (!s_joy || s_haptic) /* the arcade's force plays in place of both */
        return;
    low = s_rumbleLevel * (100 - s_rumbleFreq / 2) / 100;
    high = s_rumbleLevel * s_rumbleFreq / 100;
    jolt = (s_joltLevel && (Sint32)(s_joltEnd - now) > 0) ? s_joltLevel : 0;
    if (!jolt)
        s_joltLevel = 0;
    if (jolt > low)
        low = jolt;
    if (jolt > high)
        high = jolt;
    l = (Uint16)(low * 0xFFFF / 100);
    h = (Uint16)(high * 0xFFFF / 100);
    if (!force && l == s_sentLow && h == s_sentHigh && (!(l | h) || now - s_rumbleSent < 1000))
        return;
    SDL_JoystickRumble(s_joy, l, h, (l | h) ? 2000 : 0);
    s_sentLow = l;
    s_sentHigh = h;
    s_rumbleSent = now;
}

void __cdecl port_JoySetRumble(int freq, int level)
{
    s_rumbleFreq = freq < 1 ? 1 : freq > 100 ? 100 : freq;
    s_rumbleLevel = level < 0 ? 0 : level > 100 ? 100 : level;
    port_JoySendRumble(1);
}

void __cdecl port_JoyJolt(int level, int ms)
{
    s_joltLevel = level < 0 ? 0 : level > 100 ? 100 : level;
    s_joltEnd = SDL_GetTicks() + ms;
    port_JoySendRumble(1);
}

void __cdecl port_JoyUpdateRumble(void)
{
    port_JoySendRumble(0);
}

/* -- the arcade's force feedback ---------------------------------------------------------------- */

/* Play s_wheelDac: a constant force along X, changed when the value changes and started again
   before it runs out. It comes from the east (+X), so a positive level pushes left, as a positive
   DAC value does. */
static void port_WheelSend(void)
{
    Uint32 now = SDL_GetTicks();
    int level, restart;

    if (port_JoyOwnWheelOpen()) {
        level = s_ffbMode != PORT_FFB_PC && s_ffbFocus ? s_wheelDac : 0;
        if (s_ffbMode == PORT_FFB_INVERTED)
            level = level == -128 ? 127 : -level;
        s_own->force(level);
        return;
    }
    if (!s_haptic)
        return;
    /* ffb-gain: a weak wheel (the original Driving Force) made stronger, held at full force */
    level = s_ffbFocus ? s_wheelDac * 32767 / 128 * s_ffbGain / 100 : 0;
    if (level > 32767)
        level = 32767;
    else if (level < -32767)
        level = -32767;
    if (s_ffbMode == PORT_FFB_INVERTED)
        level = -level;
    restart = level && now - s_wheelRun >= WHEEL_REFRESH;
    if (!restart && !s_wheelFailed && level == s_wheel.constant.level)
        return;
    s_wheel.constant.level = (Sint16)level;
    /* update before starting: the update is what gets a lost device back (SDL re-acquires it) */
    if (SDL_HapticUpdateEffect(s_haptic, s_wheelId, &s_wheel) < 0 ||
        (restart && SDL_HapticRunEffect(s_haptic, s_wheelId, 1) < 0)) {
        if (!s_wheelFailed) {
            SDL_Log("port: arcade force feedback: %s", SDL_GetError());
            SDL_HapticStopAll(s_haptic);
        }
        s_wheelFailed = 1;
        s_wheelRun = now - WHEEL_REFRESH; /* start it as soon as it works again */
        return;
    }
    s_wheelFailed = 0;
    if (restart)
        s_wheelRun = now;
}

/* SDL opens a DirectInput force-feedback joystick with the driver's auto-centre on, as dinput.c
   did. The arcade's force does the centring, so it goes off here and on again at the close. */
static void port_WheelOpen(void)
{
    SDL_Haptic *haptic;

    if (!s_joy || s_haptic || s_ffbMode == PORT_FFB_PC || port_JoyOwnWheelOpen())
        return;
    if (s_pad && SDL_JoystickGetType(s_joy) != SDL_JOYSTICK_TYPE_WHEEL) {
        SDL_Log("port: arcade force feedback: a game controller, so it keeps the PC's rumble");
        return;
    }
    if (!SDL_WasInit(SDL_INIT_HAPTIC) && SDL_InitSubSystem(SDL_INIT_HAPTIC) != 0) {
        SDL_Log("port: arcade force feedback: no haptics: %s", SDL_GetError());
        return;
    }
    if (SDL_JoystickIsHaptic(s_joy) != SDL_TRUE) {
        SDL_Log("port: arcade force feedback: %s has none, so it keeps the PC's",
                SDL_JoystickName(s_joy));
        return;
    }
    SDL_JoystickRumble(s_joy, 0, 0, 0); /* or SDL would send it again over the force */
    SDL_JoystickUpdate(); /* acquires the device, which the haptic open needs */
    haptic = SDL_HapticOpenFromJoystick(s_joy);
    if (!haptic) {
        SDL_Log("port: arcade force feedback: %s", SDL_GetError());
        return;
    }
    s_wheelId = -1;
    if (SDL_HapticQuery(haptic) & SDL_HAPTIC_CONSTANT) {
        SDL_zero(s_wheel);
        s_wheel.constant.type = SDL_HAPTIC_CONSTANT;
        s_wheel.constant.direction.type = SDL_HAPTIC_CARTESIAN;
        s_wheel.constant.direction.dir[0] = 1;
        s_wheel.constant.length = WHEEL_LENGTH;
        s_wheelId = SDL_HapticNewEffect(haptic, &s_wheel);
    }
    if (s_wheelId < 0) {
        SDL_Log("port: arcade force feedback: %s can't play a constant force, so it keeps the PC's",
                SDL_JoystickName(s_joy));
        SDL_HapticSetAutocenter(haptic, 100); /* opening it turned it off */
        SDL_HapticClose(haptic);
        SDL_JoystickUpdate();
        return;
    }
    if (SDL_HapticSetAutocenter(haptic, 0) < 0)
        SDL_Log("port: arcade force feedback: the driver's auto-centre may still be on: %s",
                SDL_GetError());
    s_haptic = haptic;
    s_wheelDac = 0;
    s_wheelFailed = 0;
    s_wheelRun = SDL_GetTicks() - WHEEL_REFRESH;
    SDL_Log("port: arcade force feedback on %s", SDL_JoystickName(s_joy));
}

static void port_WheelClose(void)
{
    if (!s_haptic)
        return;
    SDL_HapticStopEffect(s_haptic, s_wheelId);
    SDL_HapticDestroyEffect(s_haptic, s_wheelId);
    SDL_HapticSetAutocenter(s_haptic, 100);
    SDL_HapticClose(s_haptic); /* leaves the joystick's device unacquired until its next update */
    s_haptic = NULL;
    s_wheelId = -1;
}

void port_JoySetFfb(int mode)
{
    int hadWheel = s_haptic != NULL;

    s_ffbMode = mode;
    if (!s_joy)
        return; /* at start-up, before SDL is up: port_JoyOpen applies it */
    if (mode != PORT_FFB_PC) {
        port_WheelOpen();
        port_WheelSend();
    } else if (hadWheel) {
        port_WheelClose();
        SDL_JoystickUpdate();
        port_JoySendRumble(1);
    } else {
        port_WheelSend();  /* the port's own wheel: let go */
    }
}

void port_JoySetFfbGain(int percent)
{
    s_ffbGain = percent < 100 ? 100 : percent > 300 ? 300 : percent;
    port_WheelSend();
}

void port_JoySetFocus(int on)
{
    s_ffbFocus = on || s_background;
    port_WheelSend();
}

void __cdecl port_JoyWheel(int dac)
{
    s_wheelDac = dac;
    port_WheelSend();
}

int __cdecl port_JoyWheelOn(void)
{
    return s_haptic != NULL || (port_JoyOwnWheelOpen() && s_ffbMode != PORT_FFB_PC);
}

static int s_controller; /* controller: PORT_CONTROLLER_* */

void port_JoySetController(int kind)
{
    s_controller = kind;
}

/* The open joystick is steered as a wheel (dinput_port.c: the select screens and high-score entry
   by its position). auto: SDL knows it for a wheel (its list of wheels by vendor and product), or
   it plays the arcade's force, which only a wheel or stick gets (port_WheelOpen). */
int __cdecl port_JoyIsWheel(void)
{
    if (!s_joy || s_controller == PORT_CONTROLLER_GAMEPAD)
        return 0;
    if (s_controller == PORT_CONTROLLER_WHEEL || s_haptic)
        return 1;
    return SDL_JoystickGetType(s_joy) == SDL_JOYSTICK_TYPE_WHEEL;
}

int __cdecl port_JoySlotIsWheel(int slot)
{
    int index = port_JoyDeviceIndex(slot);

    if (index < 0)
        return 0;
    if (s_controller == PORT_CONTROLLER_GAMEPAD)
        return -1;
    if (s_controller == PORT_CONTROLLER_WHEEL || (s_haptic && slot == s_open))
        return 1;
    return SDL_JoystickGetDeviceType(index) == SDL_JOYSTICK_TYPE_WHEEL;
}
