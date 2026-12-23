/* audio_front.c - the audio output: which backend plays, the player's choices, and the samples and
 * voices of the port's sound layer (port_sound.h, called by port_hydro/glue/sound_port.c).
 *
 * Backends (port_audio.h): OpenAL Soft (audio_al.c) or the software mixer on SDL audio
 * (audio_sdl.c). --audio auto|openal|sdl chooses; auto, the default, tries OpenAL Soft and falls
 * back to SDL if the library is missing or no device opens. --audio-device NAME, --audio-lib PATH
 * and --audio-devices are the other choices (port_sdl.h). --audio-mode faithful|enhanced: faithful,
 * the default, plays every voice straight to both sides, as the original did; enhanced (OpenAL only)
 * places the sounds of audio_spkr.c's speakers where they are (port_SndPlace), with --hrtf
 * auto|on|off for headphones, and lets OpenAL Soft's output limiter keep the mix from clipping. On
 * the SDL mixer enhanced is faithful. --speakers auto|stereo|quad|5.1|7.1 (OpenAL only) asks for an
 * output layout; placed voices spread over surround speakers, the rest plays on the front pair.
 * --reverb on|off (enhanced, OpenAL; on by default): the world's sounds reverberate as the
 * camera's surroundings call for (engine/room.c). --harmonics off|low|medium|high (either backend;
 * off by default): the harmonic enhancer (harmonics.c) adds an octave above the edge of the
 * samples and music recorded below 44.1 kHz.
 *
 * Samples are decoded once to mono 16-bit PCM and handed to the backend. With no output (none
 * opened, or the backend can't hold a sample) the calls still succeed, and the voices are just
 * not heard, so the sound layer's state, which the game's logic reads, is the same either way. A voice is one play of a
 * sample: the front keeps every voice in port_sndVoices (linked under the backend's lock, so the
 * SDL mixer can walk the list) and frees it when the sound layer stops it, or, once released, when
 * the backend says it has finished (port_AudioPoll, once a frame). Freeing a sample stops whatever
 * still plays it first. All of this is on the game thread.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port_sdl.h"
#include "port_audio.h"

const PortAudioBackend *port_audioBackend;
PortVoice *port_sndVoices;
const char *port_audioDevice;
const char *port_audioLib;
int port_audioEnhanced;
int port_audioHrtf = -1;
int port_audioSpeakers;
int port_audioReverb = 1;
static const char *s_backendChoice = "auto";
double port_sndLockMs, port_sndLockMaxMs, port_sndLoadMs;
static SDL_threadID s_gameThread;  /* the first to load a sample: the game's */

void port_SndWaited(unsigned long long t0)
{
    double ms;

    if (!s_gameThread || SDL_ThreadID() != s_gameThread)
        return;
    ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency();
    port_sndLockMs += ms;
    if (ms > port_sndLockMaxMs)
        port_sndLockMaxMs = ms;
}

/* ---- choices ---- */

/* --audio: "auto", "openal" or "sdl" */
int port_AudioBackend(const char *name)
{
    if (strcmp(name, "auto") && strcmp(name, "openal") && strcmp(name, "sdl"))
        return 0;
    s_backendChoice = name;
    return 1;
}

/* --audio-mode: "faithful" or "enhanced" */
int port_AudioMode(const char *name)
{
    if (!strcmp(name, "faithful"))
        port_audioEnhanced = 0;
    else if (!strcmp(name, "enhanced"))
        port_audioEnhanced = 1;
    else
        return 0;
    return 1;
}

/* --hrtf: "auto", "on" or "off" */
int port_AudioHrtf(const char *name)
{
    if (!strcmp(name, "auto"))
        port_audioHrtf = -1;
    else if (!strcmp(name, "on"))
        port_audioHrtf = 1;
    else if (!strcmp(name, "off"))
        port_audioHrtf = 0;
    else
        return 0;
    return 1;
}

/* --reverb: "on" or "off" */
int port_AudioReverb(const char *name)
{
    if (!strcmp(name, "on"))
        port_audioReverb = 1;
    else if (!strcmp(name, "off"))
        port_audioReverb = 0;
    else
        return 0;
    return 1;
}

/* --speakers: "auto", "stereo", "quad", "5.1" or "7.1" */
int port_AudioSpeakers(const char *name)
{
    if (!strcmp(name, "auto"))
        port_audioSpeakers = 0;
    else if (!strcmp(name, "stereo"))
        port_audioSpeakers = 2;
    else if (!strcmp(name, "quad"))
        port_audioSpeakers = 4;
    else if (!strcmp(name, "5.1"))
        port_audioSpeakers = 6;
    else if (!strcmp(name, "7.1"))
        port_audioSpeakers = 8;
    else
        return 0;
    return 1;
}

/* The Esc menu changed the audio mode, HRTF, the speakers or the reverb: the backend applies them
   to the open output (OpenAL Soft: the device reset with the new attributes, the reverb slot made
   or removed). The menu pauses the game's sounds (win.cpp: sound_Pause while a menu screen is up),
   so the voices it stopped play again on resume under the new mode; what still sounds across the
   change is music and one-shots playing out (released), of which placed ones go on straight in
   faithful mode. Before the output opens (the settings applied at start-up) there is nothing to
   do. */
void port_AudioReconfigure(void)
{
    if (port_audioBackend && port_audioBackend->reconfigure)
        port_audioBackend->reconfigure();
}

void port_AudioSetDevice(const char *name)
{
    port_audioDevice = name && *name ? name : NULL;
}

void port_AudioSetLib(const char *path)
{
    port_audioLib = path && *path ? path : NULL;
}

const char *port_AudioPickDevice(const char *const *names, const char *what)
{
    const char *want = port_audioDevice;
    size_t len;
    int i;

    if (!want)
        return NULL;
    for (i = 0; names[i]; i++) {
        if (!strcmp(names[i], want))
            return names[i];
    }
    len = strlen(want);
    for (i = 0; names[i]; i++) {
        const char *p;

        for (p = names[i]; *p; p++) {
            if (!SDL_strncasecmp(p, want, len))
                return names[i];
        }
    }
    printf("port: %s: no output device \"%s\", using the default\n", what, want);
    return NULL;
}

/* The Esc menu's DEVICE: the open backend's outputs, by the names --audio-device takes, NULL-ended
   (none while no output is open). OpenAL Soft's "OpenAL Soft on " goes: the rest is the system's
   name for the device, which SDL lists too, so the choice holds on either backend
   (port_AudioPickDevice finds it in OpenAL's longer name). */
const char *const *port_AudioDevices(void)
{
    static char text[64][128];
    static const char *list[65];
    const char *names[65];
    static const char prefix[] = "OpenAL Soft on ";
    int n = 0, i;

    if (port_audioBackend && port_audioBackend->devices) {
        port_audioBackend->devices(names, 65);
        for (i = 0; names[i] && n < 64; i++) {
            const char *p = names[i];

            if (!strncmp(p, prefix, sizeof(prefix) - 1))
                p += sizeof(prefix) - 1;
            SDL_strlcpy(text[n], p, sizeof(text[n]));
            list[n] = text[n];
            n++;
        }
    }
    list[n] = NULL;
    return list;
}

void port_AudioListDevices(void)
{
    port_audioOpenAL.listDevices();
    port_audioSdl.listDevices();
}

void port_AudioEvent(const SDL_Event *e)
{
    if (e->type == SDL_AUDIODEVICEREMOVED && !e->adevice.iscapture)
        port_SdlOutputRemoved(e->adevice.which);
}

/* ---- voices ---- */

/* The voice helpers allow for no backend: a switch that opened none (port_AudioSwitch) leaves the
   sound layer's voices in the list, unheard, until it stops or releases them. */
static void voice_link(PortVoice *v)
{
    if (port_audioBackend)
        port_audioBackend->lock();
    v->prev = NULL;
    v->next = port_sndVoices;
    if (port_sndVoices)
        port_sndVoices->prev = v;
    port_sndVoices = v;
    if (port_audioBackend)
        port_audioBackend->unlock();
}

static void voice_unlink(PortVoice *v)
{
    if (port_audioBackend)
        port_audioBackend->lock();
    if (v->prev)
        v->prev->next = v->next;
    else
        port_sndVoices = v->next;
    if (v->next)
        v->next->prev = v->prev;
    if (port_audioBackend)
        port_audioBackend->unlock();
}

static void voice_free(PortVoice *v)
{
    if (port_audioBackend)
        port_audioBackend->voiceStop(v);
    voice_unlink(v);
    free(v);
}

/* every sample, so a switch can hand them to the new backend (game thread only) */
static PortSample *s_samples;

static void sample_link(PortSample *s)
{
    s->prev = NULL;
    s->next = s_samples;
    if (s_samples)
        s_samples->prev = s;
    s_samples = s;
}

static void sample_unlink(PortSample *s)
{
    if (s->prev)
        s->prev->next = s->next;
    else
        s_samples = s->next;
    if (s->next)
        s->next->prev = s->prev;
}

/* Once a frame: the backend's own work, then released voices that have finished are freed. */
volatile int port_audioMuted;
volatile float port_audioOutputGain = 1.0f;

void port_AudioSetMuted(int muted)
{
    port_audioMuted = muted != 0;
}

float port_AudioOutputGain(void)
{
    return port_audioMuted ? 0.0f : port_audioOutputGain;
}

void port_AudioPoll(void)
{
    PortVoice *v, *next;

    if (!port_audioBackend)
        return;
    port_audioBackend->poll();
    for (v = port_sndVoices; v; v = next) {
        next = v->next;
        if (v->released && port_audioBackend->voiceDone(v))
            voice_free(v);
    }
}

/* ---- port_sound.h ---- */

static int s_opened;  /* an output opened at the start: a switch can open one again */
static SDL_mutex *s_switchMutex;  /* made by the first port_SndOpen, before music.c's thread */

void port_AudioSwitchLock(void)
{
    if (s_switchMutex) {
        Uint64 t0 = SDL_GetPerformanceCounter();

        SDL_LockMutex(s_switchMutex);
        port_SndWaited(t0);
    }
}

void port_AudioSwitchUnlock(void)
{
    if (s_switchMutex)
        SDL_UnlockMutex(s_switchMutex);
}

/* The backend --audio chooses, opened: OpenAL Soft unless "sdl", then the SDL mixer unless
   "openal". */
static const PortAudioBackend *backend_open(void)
{
    const char *c = s_backendChoice;

    if (strcmp(c, "sdl") && port_audioOpenAL.open())
        return &port_audioOpenAL;
    if (strcmp(c, "openal") && port_audioSdl.open())
        return &port_audioSdl;
    return NULL;
}

static void backend_report(void)
{
    printf("port: sound through %s, %s\n", port_audioBackend->name, port_SndEnhanced() ? "enhanced" : "faithful");
    if (port_audioEnhanced && !port_audioBackend->voicePlace)
        printf("port: %s has no enhanced audio; faithful\n", port_audioBackend->name);
}

int __cdecl port_SndOpen(void)
{
    if (port_audioBackend)
        return 1;
    if (!s_switchMutex)
        s_switchMutex = SDL_CreateMutex();
    port_audioBackend = backend_open();
    if (!port_audioBackend) {
        fprintf(stderr, "port: no audio output (--audio %s)\n", s_backendChoice);
        return 0;
    }
    s_opened = 1;
    backend_report();
    return 1;
}

/* The Esc menu's OUTPUT, applied at once: if the choice now names another backend than the one
   playing, the samples, voices and music's buffers are taken off it, it is closed, the new one
   opened (or, failing that, the old one again) and they are handed to it. The menu pauses the
   game's sounds, so the voices left are one-shots playing out, which are let go, and any the sound
   layer still holds, which start again from their first frame. Music's buffers carry on from their
   cursors (dsound_sdl.c keeps them). Not with --wav, whose recording is the SDL output OpenAL's
   loopback renders into, nor when no output opened at the start (music.c then has no buffer):
   those wait for the next start. The switch lock is held throughout, so music.c's thread waits
   rather than reach a backend being closed. */
static void audio_switch(int force)
{
    const PortAudioBackend *old = port_audioBackend;
    const char *c = s_backendChoice;
    PortVoice *v, *next;
    PortSample *s;
    PortSndBuffer *b;

    if (!old && !s_opened)
        return;
    if (!force && old && (!strcmp(c, "auto") ? old == &port_audioOpenAL
                : !strcmp(c, "openal") ? old == &port_audioOpenAL : old == &port_audioSdl))
        return;  /* auto on the SDL mixer: OpenAL Soft is tried again */
    if (port_AudioRecording()) {
        printf("port: --wav records one output; the new output at the next start\n");
        return;
    }
    if (old) {
        for (v = port_sndVoices; v; v = next) {
            next = v->next;
            if (v->released)
                voice_free(v);
            else
                old->voiceStop(v);
        }
        for (s = s_samples; s; s = s->next)
            old->sampleFree(s);
        old->close();
        port_audioBackend = NULL;
    }
    port_audioBackend = backend_open();
    if (!port_audioBackend && old && old->open()) {
        printf("port: no %s output; staying on %s\n", c, old->name);
        port_audioBackend = old;
    }
    if (!port_audioBackend) {
        fprintf(stderr, "port: no audio output (--audio %s)\n", c);
        for (s = s_samples; s; s = s->next)
            s->handle = s->handle3d = 0;
        return;
    }
    for (s = s_samples; s; s = s->next) {
        if (!port_audioBackend->sampleLoad(s))
            s->handle = 0;
    }
    for (v = port_sndVoices; v; v = v->next) {
        v->spatial = v->spatial && port_SndEnhanced();
        v->world = v->world && port_SndEnhanced();
        v->placed = 0;
        port_audioBackend->voicePlay(v);  /* none free: it stays in the list, unheard */
    }
    for (b = port_sndBuffers; b; b = b->next) {  /* music.c's thread changes it only under the switch lock */
        if (b->playing && b->data)
            port_audioBackend->play(b);  /* takes the backend's lock itself */
    }
    backend_report();
}

void port_AudioSwitch(void)
{
    port_AudioSwitchLock();
    audio_switch(0);
    port_AudioSwitchUnlock();
}

/* The Esc menu's HARMONICS, applied at once: the samples' copies are made again with the new level
   and music's buffers fed again, by closing the backend and opening it as port_AudioSwitchDevice
   does (the copies are made as samples load; a stream's feed rate is chosen when it starts). */
void port_AudioReload(void)
{
    port_AudioSwitchLock();
    audio_switch(1);
    port_AudioSwitchUnlock();
}

/* The Esc menu's DEVICE, applied at once: the backend playing is closed and opened again on the
   device now chosen (port_audioDevice), as port_AudioSwitch moves to another backend. */
void port_AudioSwitchDevice(void)
{
    port_AudioSwitchLock();
    audio_switch(1);
    port_AudioSwitchUnlock();
}

int __cdecl port_SndEnhanced(void)
{
    return port_audioEnhanced && port_audioBackend && port_audioBackend->voicePlace;
}

void __cdecl port_SndClose(void)
{
    while (port_sndVoices)
        voice_free(port_sndVoices);
    if (!port_audioBackend)
        return;
    port_audioBackend->close();
    port_audioBackend = NULL;
}

void *__cdecl port_SndDirectSound(void)
{
    return port_DsCreate();
}

PortSample *__cdecl port_SndLoadSample(const void *data, unsigned int bytes, int bits, int rate, int loop)
{
    PortSample *s;
    unsigned int n;
    Uint64 t0 = SDL_GetPerformanceCounter();

    if (!s_gameThread)
        s_gameThread = SDL_ThreadID();
    if ((bits != 8 && bits != 16) || rate <= 0)
        return NULL;
    s = (PortSample *)calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->frames = bytes / (unsigned int)(bits >> 3);
    s->rate = rate;
    s->loop = loop;
    s->pcm = (short *)malloc((s->frames ? s->frames : 1) * sizeof(short));
    if (!s->pcm || !s->frames) {
        free(s->pcm);
        free(s);
        return NULL;
    }
    if (bits == 8) {
        const unsigned char *p = (const unsigned char *)data;

        for (n = 0; n < s->frames; n++)
            s->pcm[n] = (short)((p[n] - 128) << 8);
    } else {
        memcpy(s->pcm, data, s->frames * sizeof(short));
    }
    /* A sample the output can't hold (or with no output at all) is still a sample: the sound layer
       plays it by the game's clock, and nobody hears it. */
    if (port_audioBackend && !port_audioBackend->sampleLoad(s))
        s->handle = 0;
    sample_link(s);
    port_sndLoadMs += (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency();
    return s;
}

void __cdecl port_SndLoopFrom(PortSample *s, unsigned int frame)
{
    if (!s || frame >= s->frames || frame == s->loopFrom)
        return;
    /* the backend's copy is made for the loop: made again */
    if (port_audioBackend)
        port_audioBackend->sampleFree(s);
    s->loopFrom = frame;
    if (port_audioBackend && !port_audioBackend->sampleLoad(s))
        s->handle = 0;
}

void __cdecl port_SndFreeSample(PortSample *s)
{
    PortVoice *v, *next;

    if (!s)
        return;
    for (v = port_sndVoices; v; v = next) {
        next = v->next;
        if (v->s == s)
            voice_free(v);
    }
    if (port_audioBackend)
        port_audioBackend->sampleFree(s);
    sample_unlink(s);
    free(s->pcm);
    free(s);
}

PortVoice *__cdecl port_SndPlay(PortSample *s, int loop, unsigned int start, float gain, float pitch,
                                int flags)
{
    PortVoice *v;

    if (!port_audioBackend || !s)
        return NULL;
    v = (PortVoice *)calloc(1, sizeof(*v));
    if (!v)
        return NULL;
    v->s = s;
    v->loop = loop;
    v->start = start < s->frames ? start : 0;
    v->gain = gain;
    v->pitch = pitch;
    v->spatial = (flags & PORT_SND_PLACED) && port_SndEnhanced();
    v->world = (flags & PORT_SND_WORLD) && port_SndEnhanced();
    voice_link(v);
    if (!port_audioBackend->voicePlay(v)) {
        voice_unlink(v);
        free(v);
        return NULL;
    }
    return v;
}

void __cdecl port_SndRoom(float enclosure, float distance)
{
    if (port_SndEnhanced() && port_audioBackend->room)
        port_audioBackend->room(enclosure, distance);
}

void __cdecl port_SndSetGain(PortVoice *v, float gain)
{
    if (!v)
        return;
    v->gain = gain;
    if (port_audioBackend)
        port_audioBackend->voiceChanged(v);
}

void __cdecl port_SndSetPitch(PortVoice *v, float pitch)
{
    if (!v)
        return;
    v->pitch = pitch;
    if (port_audioBackend)
        port_audioBackend->voiceChanged(v);
}

void __cdecl port_SndPlace(PortVoice *v, const float *rel)
{
    if (!v || !v->spatial || !port_audioBackend)
        return;
    v->placed = rel != NULL;
    if (rel) {
        v->place[0] = rel[0];
        v->place[1] = rel[1];
        v->place[2] = rel[2];
    }
    port_audioBackend->voicePlace(v);
}

void __cdecl port_SndStop(PortVoice *v)
{
    if (v)
        voice_free(v);
}

void __cdecl port_SndRelease(PortVoice *v)
{
    if (!v)
        return;
    if (v->loop || !port_audioBackend)
        voice_free(v);
    else
        v->released = 1;
}
