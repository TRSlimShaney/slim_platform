/* port_sound.h - between a game's sound layer (Hydro's sound_port.c, which replaces its src/sound.c;
 * Offroad's xsound_port.c, for xbox.cpp's) and the audio output (platform/audio_front.c, over the
 * OpenAL Soft or SDL backend).
 *
 * The sound layer keeps the game's rules and its state, and decides when a sound starts, stops and
 * ends; the output only makes it heard. Every call is from the game thread. __cdecl on both sides:
 * this header is compiled with the fastcall default in port_hydro/glue/ and without it elsewhere.
 */
#ifndef PORT_SOUND_H
#define PORT_SOUND_H

typedef struct PortSample PortSample;  /* a decoded sample: mono 16-bit PCM */
typedef struct PortVoice PortVoice;    /* one play of a sample */

/* Open the output (the backend --audio chose, or the fallback); 0 if there is none. */
int __cdecl port_SndOpen(void);
void __cdecl port_SndClose(void);

/* The DirectSound object music.c's streaming buffer is created on (platform/dsound_sdl.c), once
   the output is open; NULL if it isn't. */
void *__cdecl port_SndDirectSound(void);

/* A sample from the game's PCM: mono, 8-bit unsigned or 16-bit signed, at rate Hz; loop if it is
   played looping, as resampling it needs to know what follows its last frame. */
PortSample *__cdecl port_SndLoadSample(const void *data, unsigned int bytes, int bits, int rate, int loop);
/* A looping play of s goes back to `frame` at its end, not to its start: what is before it is heard once.
   Before any play of it. 0: the whole of it loops, as loaded. */
void __cdecl port_SndLoopFrom(PortSample *s, unsigned int frame);
/* Stops whatever still plays it, then frees it. */
void __cdecl port_SndFreeSample(PortSample *s);

/* Play s from frame start, at gain (amplitude, 0..1) and pitch (playback rate over the sample's).
   NULL if the output has no voice for it (the sound isn't heard; the sound layer's state carries
   on regardless). flags (enhanced audio; faithful ignores them):
     PORT_SND_PLACED  one of audio_spkr.c's channels: held until its first port_SndPlace
     PORT_SND_WORLD   heard in the listener's surroundings (port_SndRoom's reverb): the engines,
                      terrain, the boats' and the world's sounds; not music, speech or the HUD */
#define PORT_SND_PLACED 1
#define PORT_SND_WORLD 2
PortVoice *__cdecl port_SndPlay(PortSample *s, int loop, unsigned int start, float gain, float pitch,
                                int flags);
/* Enhanced audio: the camera's surroundings (engine/room.c), once a tick. enclosure 0 (open water)
   to 1 (a tunnel); distance: how far its surfaces are, in the game's units (0 if none). The
   output's reverb follows them for PORT_SND_WORLD voices. */
void __cdecl port_SndRoom(float enclosure, float distance);
/* Where a placed voice is, relative to the listener in OpenAL's axes (x right, y up, -z ahead; the
   length doesn't matter, as the game fades with distance itself), or NULL for nowhere (heard
   straight, as every voice is in faithful mode). A held voice starts here. Nothing for others. */
void __cdecl port_SndPlace(PortVoice *v, const float *rel);
/* --audio-mode enhanced, on an output that has it (OpenAL): placed voices are heard from where they
   are. 0 in faithful mode, so the sound layer can skip working out where. */
int __cdecl port_SndEnhanced(void);
void __cdecl port_SndSetGain(PortVoice *v, float gain);
void __cdecl port_SndSetPitch(PortVoice *v, float pitch);
/* Stop at once; v is gone. */
void __cdecl port_SndStop(PortVoice *v);
/* The sound layer is done with v, a one-shot that has reached its end by the game's clock: let
   what is still to be heard play out, then free it. v is gone for the caller. */
void __cdecl port_SndRelease(PortVoice *v);

/* sound_port.c: --sound-log FILE, the voices each tick */
void __cdecl port_SoundLog(const char *path);
/* engine/room.c: --room-log FILE, the camera's sector and surroundings each tick (enhanced audio) */
void __cdecl port_RoomLog(const char *path);
/* each game's room_port.c, once a tick in enhanced audio (Hydro's sound_Update, Offroad's
   port_Sound3DStep): gives engine/room.c its world, which measures the camera's surroundings and
   passes them to port_SndRoom */
void __cdecl port_RoomUpdate(void);

#endif
