/* port_audio.h - the DirectSound the game sees (dsound_sdl.c) and the outputs behind it.
 *
 * Two things are heard: the sound layer's samples and voices (port_sound.h, through audio_front.c),
 * and music.c's DirectSound buffer (dsound_sdl.c), played as a stream that reads its memory at its
 * play cursor. dsound_sdl.c keeps every buffer's state as DirectSound defines it: its memory, play
 * cursor, playing and looping flags, volume, pan and frequency. A backend makes them heard:
 *   audio_sdl.c   the software mixer in SDL's audio callback
 *   audio_al.c    OpenAL Soft, loaded at run time; each playing buffer is an AL source
 * The front calls the backend after each change; the backend reads the buffer's fields under its
 * own lock (lock/unlock), which the front also takes around every change the mixer reads.
 */
#ifndef PORT_AUDIO_H
#define PORT_AUDIO_H

#include <windows.h>
#include <SDL.h>

#include "port_sound.h"
#include "harmonics.h"

#define PORT_AUDIO_HISTORY 128       /* frames: as far back as resample.c reads */

typedef struct PortSndData {
    int refs;         /* buffers sharing it (DuplicateSoundBuffer) */
    DWORD size;       /* bytes */
    unsigned char bytes[1];
} PortSndData;

typedef struct PortSndBuffer {
    void *lpVtbl;                    /* first: the object is an IDirectSoundBuffer */
    LONG refs;
    DWORD flags;                     /* DSBCAPS_* */
    PortSndData *data;               /* NULL for the primary buffer */
    int bits;
    int channels;
    DWORD rate;                      /* the format's rate */
    DWORD block;                     /* bytes per frame */
    DWORD frames;
    /* read by the mixer; changed under the backend's lock */
    int playing;
    int looping;
    double pos;                      /* play position in frames */
    DWORD freq;                      /* playback rate in Hz */
    LONG volume;                     /* hundredths of a dB, -10000..0 */
    LONG pan;                        /* -10000..10000 */
    float gain;                      /* the volume as an amplitude factor */
    float panL, panR;                /* the pan's attenuation of each side (1 at centre) */
    /* resample.c's: the frames played before histPos (music.c overwrites them in the buffer) */
    float hist[2][PORT_AUDIO_HISTORY];
    DWORD histPos;
    int histValid;
    PortHarmonics harm;              /* the enhancer's state (--harmonics) as it is played */
    void *voice;                     /* the backend's (audio_al.c: the AL source playing it) */
    struct PortSndBuffer *prev, *next;
} PortSndBuffer;

/* A sample (port_sound.h): mono 16-bit PCM, and the backend's copy (audio_al.c: an AL buffer). */
struct PortSample {
    short *pcm;
    unsigned int frames;
    int rate;
    int loop;                        /* played looping: its ends are each other's neighbours */
    unsigned int loopFrom;           /* the frame a loop goes back to (port_SndLoopFrom) */
    int up;                          /* the backend's: frames it holds per frame of pcm (audio_al.c 1, 2
                                        or, with --harmonics, port_HarmonicsUp; audio_sdl.c hq's) */
    int harm;                        /* the --harmonics level its copies were made with (0 none) */
    float *hq;                       /* audio_sdl.c with --harmonics: pcm at rate * up, enhanced */
    unsigned int handle;
    unsigned int handle3d;           /* audio_al.c in enhanced mode: a mono AL buffer, for placed voices */
    struct PortSample *prev, *next;  /* every sample (audio_front.c), handed to a new backend on a switch */
};

/* One play of a sample. The front links it into port_sndVoices under the backend's lock; the SDL
   mixer reads it there. */
struct PortVoice {
    PortSample *s;
    int loop;
    unsigned int start;              /* first frame */
    float gain, pitch;
    int released;                    /* the sound layer is done with it: free it when done */
    /* enhanced audio (port_SndPlace): a placed voice is held until it is first placed */
    int spatial;                     /* placed, on an output that places (voicePlace) */
    int placed;                      /* place is where it is; 0: heard straight */
    int world;                       /* sent to the room's reverb (PORT_SND_WORLD, enhanced) */
    float place[3];                  /* relative to the listener, OpenAL's axes */
    /* the SDL mixer's, under its lock */
    int playing;
    double pos;
    int wrapped;                     /* it has looped */
    /* audio_al.c's: the source playing it */
    void *slot;
    struct PortVoice *prev, *next;
};

typedef struct PortAudioBackend {
    const char *name;
    int (*open)(void);               /* 0 if no output could be opened */
    void (*close)(void);
    void (*lock)(void);
    void (*unlock)(void);
    void (*play)(PortSndBuffer *b);    /* b->playing has just been set */
    void (*stop)(PortSndBuffer *b);    /* b->playing has just been cleared */
    void (*changed)(PortSndBuffer *b); /* volume, pan or frequency changed */
    void (*remove)(PortSndBuffer *b);  /* b is about to be freed */
    /* samples and voices (port_sound.h, the sound layer) */
    int (*sampleLoad)(PortSample *s);  /* 0 if it can't be held */
    void (*sampleFree)(PortSample *s); /* no voice plays it any more */
    int (*voicePlay)(PortVoice *v);    /* start v (linked already); 0 if there is no voice for it */
    void (*voiceStop)(PortVoice *v);   /* stop at once and give back what v holds */
    void (*voiceChanged)(PortVoice *v);  /* gain or pitch changed */
    int (*voiceDone)(PortVoice *v);    /* a one-shot that has finished playing by itself */
    /* enhanced audio: v->spatial voices start held (voicePlay); this starts a held one, placed at
       v->place or (v->placed 0) straight, and moves a playing one. NULL: the backend doesn't place */
    void (*voicePlace)(PortVoice *v);
    /* enhanced audio: the listener's surroundings (port_SndRoom), once a tick; NULL: no reverb */
    void (*room)(float enclosure, float distance);
    void (*poll)(void);              /* once a frame, from the game thread */
    void (*listDevices)(void);       /* print the output devices (--audio-devices) */
    /* the audio mode, HRTF, speakers or reverb changed while open (the Esc menu): apply them now.
       NULL: nothing to apply (the SDL mixer plays faithful whatever they say) */
    void (*reconfigure)(void);
    /* the output devices it can open now, into names[] (at most max - 1, then NULL); the strings
       stay good until the next call (the Esc menu's DEVICE) */
    int (*devices)(const char **names, int max);
} PortAudioBackend;

extern const PortAudioBackend port_audioSdl;
extern const PortAudioBackend port_audioOpenAL;

/* dsound_sdl.c: every non-primary buffer (for the SDL mixer); the IDirectSound */
extern PortSndBuffer *port_sndBuffers;
void *port_DsCreate(void);

/* audio_front.c: the backend in use (NULL while the output is closed); every voice */
extern const PortAudioBackend *port_audioBackend;
extern PortVoice *port_sndVoices;

/* audio_front.c: held by port_AudioSwitch while it changes port_audioBackend, and by dsound_sdl.c
   around every use of it, as music.c calls its buffer from its own thread. Recursive; taken before
   the backend's lock, never inside it. */
void port_AudioSwitchLock(void);
void port_AudioSwitchUnlock(void);

/* audio_front.c, for --frame-times (frame_port.c): the game thread's time spent waiting for the
   audio locks and loading samples, added up until frame_port.c reads and clears them.
   port_SndWaited(t0) adds the wait since t0 (SDL_GetPerformanceCounter) when on the game thread. */
extern double port_sndLockMs, port_sndLockMaxMs, port_sndLoadMs;
void port_SndWaited(unsigned long long t0);

/* dsound_sdl.c: the player's choices. port_audioDevice is NULL for the system's default output;
   port_audioLib is NULL to look for OpenAL32.dll next to the exe, then where Windows finds it. */
extern const char *port_audioDevice;
extern const char *port_audioLib;

/* audio_front.c: the output silenced, as a whole, after everything is mixed (--mute-unfocused,
   several copies on one PC: only the window with the focus is heard). The game's sound layer is
   untouched: its voices play on as ever, so nothing the game reads changes. The SDL mixer scales
   its output, OpenAL Soft its listener's gain (al_poll). */
extern volatile int port_audioMuted;
void port_AudioSetMuted(int muted);
/* audio_front.c: --output-volume P, the whole output scaled to P% after the mix, the same way
   (several copies on one PC: Windows adds their outputs, so each plays at 1/N not to clip) */
extern volatile float port_audioOutputGain;
float port_AudioOutputGain(void);  /* 0 muted, else port_audioOutputGain */

/* audio_front.c: --audio-mode enhanced (1) or faithful (0), and --hrtf on (1), off (0) or auto (-1,
   OpenAL Soft's own choice: on for headphones it recognises). Read by the backend when it opens,
   and again by reconfigure when the Esc menu changes them (as are the two below). */
extern int port_audioEnhanced;
extern int port_audioHrtf;

/* audio_front.c: --speakers, the output's channels: 0 (auto: OpenAL Soft's choice, the device's
   layout), 2 (stereo), 4 (quad), 6 (5.1) or 8 (7.1). OpenAL only; read when it opens. */
extern int port_audioSpeakers;

/* audio_front.c: --reverb on (1, the default) or off (0): enhanced audio's reverb (port_SndRoom) */
extern int port_audioReverb;

/* The device among names (a list ending with NULL) that port_audioDevice asks for: the exact name,
   or else the first containing it, ignoring case. NULL (the default device) if it asks for none,
   or for one that isn't there, which is reported, naming the backend as `what`. */
const char *port_AudioPickDevice(const char *const *names, const char *what);

/* One frame of a buffer as float, channel 0 or 1 (a mono buffer gives the same for both). */
static inline float port_SndFrame(const PortSndBuffer *b, DWORD i, int channel)
{
    const unsigned char *p = b->data->bytes + i * b->block;

    if (b->channels == 2)
        p += channel * (b->bits >> 3);
    if (b->bits == 8)
        return (p[0] - 128) * (1.0f / 128.0f);
    return (short)(p[0] | (p[1] << 8)) * (1.0f / 32768.0f);
}

/* audio_sdl.c: an SDL output device in float, `channels` interleaved (2; OpenAL's loopback can ask
   for 4, 6 or 8). fill() adds frames into out (zeroed); the sum is clipped and, with --wav, recorded.
   The device starts paused: call port_SdlOutputStart. */
int port_SdlOutputOpen(void (*fill)(float *out, int frames), int *rate, int channels);
void port_SdlOutputStart(void);
void port_SdlOutputClose(void);
void port_SdlOutputLock(void);
void port_SdlOutputUnlock(void);
void port_SdlOutputRemoved(Uint32 which);  /* SDL_AUDIODEVICEREMOVED: reopen a device */
int port_AudioRecording(void);       /* --wav was given */

#endif
