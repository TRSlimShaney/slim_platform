/* port_sdl.h - shared between the port's SDL-facing files (platform/). */
#ifndef PORT_SDL_H
#define PORT_SDL_H

#include <SDL.h>

/* gl_sdl.c: the overlay (menu.c's), drawn on the window after the frame is presented, in window
   pixels (y down). port_GpuSetOverlay: fn draws it each present (NULL none), given the picture's
   rectangle in the window; while it is set a --shot is the window's picture, overlay and all.
   port_GpuOverlayTexture: an RGBA texture made (tex 0) or replaced; port_GpuOverlayDraw: n
   vertices as triangles, with that texture (0: none, the colour alone). */
typedef void (*PortOverlayFn)(int x, int y, int w, int h);
typedef struct PortOverlayVertex {
    float x, y, u, v;
    float r, g, b, a;
} PortOverlayVertex;
void port_GpuSetOverlay(PortOverlayFn fn);
int port_GpuOverlayTexture(int tex, int w, int h, const unsigned char *rgba);
void port_GpuOverlayFreeTexture(int tex);
void port_GpuOverlayDraw(int tex, const PortOverlayVertex *v, int n);

/* crash_win.c: report a crash to stderr (the function, the callers, the registers), with the
   game's frame from *frame; first thing in main */
void port_CrashInstall(const long *frame);
void port_Backtrace(void *frame);  /* the callers above a frame, to stderr (Win_FatalError's) */

/* window_sdl.c: the game's window. port_WindowOpen makes it (640x480, resizable, --tile's place:
   port_WindowSetTile before; NULL if it can't), port_WindowHwnd its HWND, port_WindowClose ends
   it. The player's full-screen choice (1 full screen, 0 window, -1 as the display mode says,
   port_SetFullscreen in port_gpu.h), applied at once (--fullscreen, --window, a settings menu);
   port_WindowEvent takes Alt+Enter (1 if it was); port_WindowHidePointer once a pump, as the
   original's hidden pointer in full screen. */
SDL_Window *port_WindowOpen(const char *title);
void *port_WindowHwnd(void);
void port_WindowClose(void);
void port_WindowSetTile(int index, int count);
int port_WindowEvent(const SDL_Event *e);
void port_WindowHidePointer(void);
/* a linked game keeps running through Windows' modal loops (a drag, a resize, the system menu):
   while active() says it's linked, frame() runs from a timer inside them; the host's pump skips
   its poll while port_WindowInModalFrame; port_WindowWaitPump in the link's waits inside a frame */
void port_WindowModalHook(int(__cdecl *active)(void), void(__cdecl *frame)(void));
int port_WindowInModalFrame(void);
void port_WindowWaitPump(void);
SDL_Window *port_GetWindow(void);
int port_WinScreen(void);
void port_WinSetScreen(int choice);

/* win_sdl.c (Hydro's host) */
/* the arcade and mat3 settings: their data from the game folder at start-up, where the command
   line names no other (--arcade-r2, --mat3-dir) */
void port_WinSetArcade(int on);
void port_WinSetMat3(int on);
int port_WinArcadeFound(void);  /* HT.R2 in the game folder */
int port_WinMat3Found(void);    /* MAT3's DATA.GDF (or gdf.py's music) in the game folder */

/* the LAN link (--net, --net-unit 1-8, --net-port, --net-peer, --net-bind, --net-log): platform/net_comm_port.c
   holds the unit and whether the link is on (port_NetActive: the game then runs without
   focus), net_udp.c the rest */
int __cdecl port_NetSetUnit(int unit);
int __cdecl port_NetActive(void);
int __cdecl port_NetUnit(void);
void __cdecl port_NetSetLan(int on);
/* texcache.c: the tex-cache's folder, texcache\ in the game folder (at start-up) */
/* src/statemgr.c: --track and --boat, the select screens' picks for scripted runs (-1: the choice) */
extern int g_portTestTrack;
extern int g_portTestBoat;
int __cdecl port_NetSetBind(const char *addr);
void __cdecl port_NetSetBasePort(int port);
int __cdecl port_NetAddPeer(const char *spec);
void __cdecl port_NetSetLog(const char *path);
void __cdecl port_NetSetBundle(int n);
void __cdecl port_NetSetLoss(int pct);
void __cdecl port_NetSetLose(int type, int count);
void __cdecl port_NetSetResend(int ms);
void __cdecl port_NetSetDelay(int frames);      /* src/net_link.c: the input delay, 1-6 frames */
void __cdecl port_NetSetDelayAuto(int frames);  /* src/net_link.c: as the round trips need, at least this */
void __cdecl port_NetSetRollback(int frames);   /* src/net_link.c: the rollback setting, 0 off */
void __cdecl port_NetSetRollbackArg(int frames);  /* --rollback N, which the setting doesn't change */
int __cdecl port_NetRollback(void);
void __cdecl port_LobbySetDelay(int frames);    /* net_lobby.c: the one a lobby created here asks for */
/* internet lobbies (--lobby-server, --lobby-create, --lobby-join, --lobby-password, --lobby-size,
   --player-name, --lobby-list): net_lobby.c */
int __cdecl port_LobbySetServer(const char *spec);
void __cdecl port_LobbySetCreate(const char *name);
void __cdecl port_LobbySetJoin(const char *lobby);
void __cdecl port_LobbySetPassword(const char *password);
int __cdecl port_LobbySetSize(int size);
void __cdecl port_LobbySetPlayerName(const char *name);
int __cdecl port_LobbyList(void);
void __cdecl port_LobbySetHost(const char *name);
void __cdecl port_LobbySetHostPort(int port);
void __cdecl port_LobbySetServerName(const char *spec);  /* the lobby-server setting */
void __cdecl port_LobbySetDirect(int on);  /* the connections setting: lobbies made here allow direct */
void __cdecl port_LobbySetDirectAnswer(int preset);  /* --lobby-direct: 0 ask, 1 accept, 2 decline */
void __cdecl port_NetSetPunchFail(int secs);  /* net_udp.c: --net-punch-fail SECS (testing) */
void __cdecl port_UpnpSetEnabled(int on);  /* net_upnp.c: the upnp setting */
int __cdecl port_UpnpState(char *external, int cap, int *code);
void __cdecl port_UpnpSetRoot(const char *url);  /* --upnp-root */

/* input_sdl.c: key, mouse-button and joystick device events from the message pump */
void port_InputEvent(const SDL_Event *e);
void port_JoyDeviceEvent(const SDL_Event *e);
/* input_sdl.c: the ffb setting, and the window's focus (without it the wheel gets no force) */
#define PORT_FFB_PC 0
#define PORT_FFB_ARCADE 1
#define PORT_FFB_INVERTED 2
void port_JoySetFfb(int mode);
void port_JoySetFfbGain(int percent);  /* ffb-gain: the arcade force times percent / 100 */
#define PORT_CONTROLLER_AUTO 0
#define PORT_CONTROLLER_WHEEL 1
#define PORT_CONTROLLER_GAMEPAD 2
void port_JoySetController(int kind);  /* controller: port_JoyIsWheel's answer */
void port_JoySetFocus(int on);
/* input_sdl.c: a wheel the port reads itself (Port Hydro's cabinet board), as one more joystick,
   which SDL sees as a wheel. Set before the game looks for joysticks. read: once a frame, the axes
   as SDL's (-32768..32767) and the buttons. force: the arcade's DAC value (port_JoyWheel), 0 with
   the ffb setting at pc or the window without the focus; ffb-gain, which is for weak wheels, isn't
   applied. port_JoyOwnWheelOpen: it is the joystick the game has open. */
#define PORT_OWN_WHEEL_AXES 8
typedef struct PortOwnWheel {
    const char *name;
    int naxes, nbuttons;  /* up to PORT_OWN_WHEEL_AXES and 32 */
    void (*read)(Sint16 *axes, Uint32 *buttons);
    void (*force)(int dac);
} PortOwnWheel;
void port_JoySetOwnWheel(const PortOwnWheel *wheel);
int port_JoyOwnWheelOpen(void);
/* input_sdl.c: --background-input, several copies on one PC (the joystick read without the focus,
   the menus only the copy's own pad) */
void port_InputSetBackground(int on);
void port_AudioSetMuted(int muted);  /* audio_front.c (port_audio.h) */
extern volatile float port_audioOutputGain;  /* audio_front.c: --output-volume (port_audio.h) */
int port_InputScriptKey(long frame, int vk, long len);
int port_InputSetKeyLog(const char *path);  /* --key-log FILE */
int __cdecl port_PadScript(long frame, const char *button, long len);  /* --pad */
void port_InputFrame(long frame);
/* The platform's menu (menu.c). port_InputHold(1): the game reads no keys and centred joysticks
   while it is open; (0): closed, but each key pressed in it stays up for the game until let go,
   and the joysticks centred until the game controllers' A, B, Back, Start and Guide are.
   port_InputMenuKey: the key (a virtual-key code) went down or repeated since last asked, the
   key script's too; port_InputMenuClear forgets those. */
void port_InputHold(int on);
int port_InputHeld(void);
int port_InputMenuKey(int vk);
int port_InputMenuAnyKey(int after);  /* the next key past after that went down, 0 none */
unsigned int port_PadMenuRaw(int dpad);  /* port_PadMenuState, while it is held too */
void port_InputMenuClear(void);
/* menu.c: the mouse in the platform's menu; 1 if the event was the menu's (it is open) */
int port_MenuEvent(const SDL_Event *e);
/* text_sdl.c: an event while a line is typed (port_text.h); 1 if it was the typing's */
int port_TextEvent(const SDL_Event *e);

/* gl_sdl.c: --resolution WxH | Nx | native, what the Direct3D mode draws at (640x480 by
   default); 0 if spec is none of those. This and --aa can change while the game runs (the Esc
   menu): the next present applies them. */
int port_GpuSetResolution(const char *spec);

/* gl_sdl.c: --aa off | smaa | smaa-low | smaa-medium | smaa-high | smaa-ultra, the Direct3D
   mode's anti-aliasing (off by default); 0 if spec is none of those */
int port_GpuSetAA(const char *spec);

/* gl_sdl.c: --aspect 4:3 | 16:9 | 16:10 | 21:9 | 32:9 | auto | W:H, the Direct3D mode's picture
   shape (4:3 by default; auto follows the window); 0 if spec is none of those. Live: d3d_port.c's
   port_WideSync picks it up at the next frame. */
int port_GpuSetAspect(const char *spec);
void __cdecl port_WideSync(void);  /* d3d_port.c (port_gpu.h), once a frame from Win_PumpMessages */

/* gl_sdl.c: --fps vsync, each present waits for the display (off by default) */
void port_GpuSetVsync(int on);

/* gl_sdl.c: save the next frame presented, at the resolution drawn at, as a BMP (--shot) */
void port_GpuShot(const char *path);

/* audio_sdl.c: --wav, record the mix */
void port_AudioRecord(const char *path);

/* dsound_sdl.c: --audio auto|openal|sdl (0 for another name), --audio-device NAME,
   --audio-lib PATH, --audio-devices (print the outputs both backends see); port_AudioEvent and
   port_AudioPoll from the message loop (device removal, and the backend's once-a-frame work) */
int port_AudioBackend(const char *name);
/* --audio-mode faithful|enhanced, --hrtf auto|on|off (0 for another word) */
int port_AudioMode(const char *name);
int port_AudioHrtf(const char *name);
int port_AudioSpeakers(const char *name);
int port_AudioReverb(const char *name);
/* --harmonics off|low|medium|high (harmonics.h, port_AudioHarmonics); after it changed with the
   output open (the Esc menu), port_AudioReload makes the samples' copies again with it */
void port_AudioReload(void);
/* after one of the four above changed with the output open (the Esc menu): applies it now */
void port_AudioReconfigure(void);
/* after port_AudioBackend changed the choice with the output open (the Esc menu): plays through
   the backend it now chooses, keeping the samples, voices and music */
void port_AudioSwitch(void);
/* --audio-device NAME (NULL: the default); the Esc menu's DEVICE lists the open backend's outputs
   (port_AudioDevices, NULL-ended) and, after port_AudioSetDevice, reopens the output on the one
   chosen (port_AudioSwitchDevice) */
void port_AudioSetDevice(const char *name);
const char *const *port_AudioDevices(void);
void port_AudioSwitchDevice(void);
void port_AudioSetLib(const char *path);
void port_AudioListDevices(void);
void port_AudioEvent(const SDL_Event *e);
void port_AudioPoll(void);

/* port_hydro/glue/sound_port.c (through port_sound.h): --sound-log FILE */
void port_SoundLog(const char *path);
void port_RoomLog(const char *path);

#endif
