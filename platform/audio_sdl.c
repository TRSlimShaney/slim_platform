/* audio_sdl.c - the SDL output device, and the software mixer backend that plays through it.
 *
 * The output: an SDL audio device at the device's rate, stereo float (or, for OpenAL's loopback with
 * --speakers, that layout, which SDL converts to the device's). Its callback zeroes the block, asks
 * the user's fill function for it, clips the sum and, with --wav FILE (port_AudioRecord), writes it
 * to FILE as 16-bit PCM in the same channels. The OpenAL backend uses the same output
 * when recording, rendering through OpenAL Soft's loopback device, so both backends can be
 * measured the same way.
 *
 * --audio-device NAME opens that output (port_AudioPickDevice), or the default if it isn't there.
 * When the output is removed (SDL_AUDIODEVICEREMOVED), it is reopened at once: the chosen device
 * if it is back, else the default, at the same rate, so a mixer or a loopback context set up for
 * that rate carries on. The --wav recording runs on across it.
 *
 * The mixer (port_audioSdl): each playing voice (a sample, mono, at its pitch and gain, the same on
 * both sides) and each playing DirectSound buffer (music.c's, at its frequency, volume and pan),
 * resampled with a windowed sinc (resample.c) and added. A one-shot voice stops at its end; the front frees
 * it (voiceDone). The original's primary buffer was 11025 Hz
 * stereo, so DirectSound mixed everything down to 11025 Hz; this mixer keeps the device's rate.
 * Its lock is the SDL device lock: the callback runs with it held.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port_sdl.h"
#include "port_audio.h"
#include "resample.h"

static SDL_AudioDeviceID s_device;
static int s_outRate;
static int s_outChannels = 2;  /* 2, or OpenAL's loopback layout with --wav and --speakers */
static int s_started;
static void (*s_fill)(float *out, int frames);
static const char *s_wavPath;
static FILE *s_wav;
static Uint32 s_wavBytes;

void port_AudioRecord(const char *path)
{
    s_wavPath = path;
}

int port_AudioRecording(void)
{
    return s_wavPath != NULL;
}

/* 16-bit PCM; more than two channels as WAVE_FORMAT_EXTENSIBLE with the speaker mask (SDL's and
   OpenAL Soft's order: quad FL FR BL BR, 5.1 FL FR FC LFE + a side or back pair, 7.1 FL FR FC LFE BL
   BR SL SR) */
static void wav_header(void)
{
    static const Uint32 masks[9] = {0, 0, 0x3, 0, 0x33, 0, 0x60F, 0, 0x63F};
    Uint32 h[17];
    Uint32 block = 2 * (Uint32)s_outChannels;
    int ext = s_outChannels > 2, k = 0;

    h[k++] = 0x46464952;  /* RIFF */
    h[k++] = (ext ? 60 : 36) + s_wavBytes;
    h[k++] = 0x45564157;  /* WAVE */
    h[k++] = 0x20746D66;  /* fmt  */
    h[k++] = ext ? 40 : 16;
    h[k++] = (ext ? 0xFFFE : 1) | ((Uint32)s_outChannels << 16);
    h[k++] = (Uint32)s_outRate;
    h[k++] = (Uint32)s_outRate * block;
    h[k++] = block | (16 << 16);
    if (ext) {
        h[k++] = 22 | (16 << 16);  /* extension size, valid bits */
        h[k++] = masks[s_outChannels];
        h[k++] = 1;  /* KSDATAFORMAT_SUBTYPE_PCM */
        h[k++] = 0x00100000;
        h[k++] = 0xAA000080;
        h[k++] = 0x719B3800;
    }
    h[k++] = 0x61746164;  /* data */
    h[k++] = s_wavBytes;
    fseek(s_wav, 0, SEEK_SET);
    fwrite(h, sizeof(Uint32), k, s_wav);
    fseek(s_wav, 0, SEEK_END);
}

static void wav_write(const float *out, int samples)
{
    Sint16 pcm[2048];
    int n, k;

    while (samples > 0) {
        k = samples < 2048 ? samples : 2048;
        for (n = 0; n < k; n++)
            pcm[n] = (Sint16)(out[n] * 32767.0f);
        fwrite(pcm, sizeof(Sint16), k, s_wav);
        s_wavBytes += k * sizeof(Sint16);
        out += k;
        samples -= k;
    }
}

static void SDLCALL out_callback(void *user, Uint8 *stream, int len)
{
    float *out = (float *)stream;
    int count = len / (int)(s_outChannels * sizeof(float));
    int n;
    float gain;

    (void)user;
    memset(stream, 0, len);
    s_fill(out, count);
    gain = port_AudioOutputGain();  /* port_audio.h: muted or scaled after the mix */
    if (gain <= 0.0f)
        memset(stream, 0, len);
    else if (gain != 1.0f) {
        for (n = 0; n < s_outChannels * count; n++)
            out[n] *= gain;
    }
    for (n = 0; n < s_outChannels * count; n++) {
        if (out[n] > 1.0f)
            out[n] = 1.0f;
        else if (out[n] < -1.0f)
            out[n] = -1.0f;
    }
    if (s_wav)
        wav_write(out, s_outChannels * count);
}

static int out_initAudio(void)
{
    if (!SDL_WasInit(SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "port: SDL audio: %s\n", SDL_GetError());
        return 0;
    }
    return 1;
}

/* The chosen output's name as SDL lists it, or NULL for the default. */
static const char *out_pickDevice(void)
{
    static char name[256];
    const char *names[65];
    const char *pick;
    int n = SDL_GetNumAudioDevices(0), i;

    if (!port_audioDevice)
        return NULL;
    if (n > 64)
        n = 64;
    for (i = 0; i < n; i++)
        names[i] = SDL_GetAudioDeviceName(i, 0);
    names[n] = NULL;
    pick = port_AudioPickDevice(names, "SDL");
    if (!pick)
        return NULL;
    SDL_strlcpy(name, pick, sizeof(name));
    return name;
}

/* rate 0: the device's own; otherwise exactly that (SDL converts). */
static int out_openDevice(const char *name, int rate)
{
    SDL_AudioSpec want, have;

    memset(&want, 0, sizeof(want));
    want.freq = rate ? rate : 44100;
    want.format = AUDIO_F32SYS;
    want.channels = (Uint8)s_outChannels;  /* exactly: SDL converts to the device's */
    want.samples = 512;
    want.callback = out_callback;
    s_device = SDL_OpenAudioDevice(name, 0, &want, &have, rate ? 0 : SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
    if (!s_device) {
        fprintf(stderr, "port: SDL_OpenAudioDevice(%s): %s\n", name ? name : "default", SDL_GetError());
        return 0;
    }
    s_outRate = have.freq;
    printf("port: SDL audio output %s, %d Hz, %d channels, %d-frame blocks (%s)\n", name ? name : "(default)",
           have.freq, have.channels, have.samples, SDL_GetCurrentAudioDriver());
    return 1;
}

int port_SdlOutputOpen(void (*fill)(float *out, int frames), int *rate, int channels)
{
    if (!out_initAudio())
        return 0;
    s_fill = fill;
    s_started = 0;
    s_outChannels = channels;
    if (!out_openDevice(out_pickDevice(), 0)) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return 0;
    }
    if (rate)
        *rate = s_outRate;
    if (s_wavPath) {
        s_wavBytes = 0;
        s_wav = fopen(s_wavPath, "wb");
        if (s_wav)
            wav_header();
        else
            fprintf(stderr, "port: can't write %s\n", s_wavPath);
    }
    return 1;
}

void port_SdlOutputStart(void)
{
    s_started = 1;
    if (s_device)
        SDL_PauseAudioDevice(s_device, 0);
}

void port_SdlOutputRemoved(Uint32 which)
{
    int rate = s_outRate;

    if (!s_device || which != s_device)
        return;
    printf("port: SDL audio output removed\n");
    SDL_CloseAudioDevice(s_device);
    s_device = 0;
    if (out_openDevice(out_pickDevice(), rate) || (port_audioDevice && out_openDevice(NULL, rate))) {
        if (s_started)
            SDL_PauseAudioDevice(s_device, 0);
    } else {
        fprintf(stderr, "port: no audio output to reopen; sound stays off\n");
    }
}

static void out_listDevices(void)
{
    int n, i;

    if (!out_initAudio())
        return;
    n = SDL_GetNumAudioDevices(0);
    printf("SDL (%s), %d output device%s:\n", SDL_GetCurrentAudioDriver(), n, n == 1 ? "" : "s");
    for (i = 0; i < n; i++)
        printf("  %s\n", SDL_GetAudioDeviceName(i, 0));
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

static int out_devices(const char **names, int max)
{
    int n = SDL_GetNumAudioDevices(0), i;

    if (n < 0)
        n = 0;
    if (n > max - 1)
        n = max - 1;
    for (i = 0; i < n; i++)
        names[i] = SDL_GetAudioDeviceName(i, 0);
    names[n] = NULL;
    return n;
}

void port_SdlOutputClose(void)
{
    if (s_device || s_fill) {
        if (s_device)
            SDL_CloseAudioDevice(s_device);
        s_device = 0;
        s_fill = NULL;
        s_started = 0;
        if (s_wav) {
            wav_header();
            fclose(s_wav);
            s_wav = NULL;
            printf("port: wrote %s (%.1f s, %d channels)\n", s_wavPath,
                   s_wavBytes / (2.0 * s_outChannels * s_outRate), s_outChannels);
        }
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
}

void port_SdlOutputLock(void)
{
    if (s_device) {
        Uint64 t0 = SDL_GetPerformanceCounter();

        SDL_LockAudioDevice(s_device);
        port_SndWaited(t0);
    }
}

void port_SdlOutputUnlock(void)
{
    if (s_device)
        SDL_UnlockAudioDevice(s_device);
}

/* ---- the mixer ---- */

#define MIX_CHUNK 512  /* output frames resampled at a time */

static void mix_buffer(PortSndBuffer *b, float *out, int count)
{
    float x[2 * MIX_CHUNK];
    double step = (double)b->freq / s_outRate;
    float gainL = b->gain * b->panL, gainR = b->gain * b->panR;

    while (count > 0 && b->playing) {
        int got, n;

        if (!b->histValid)
            port_HarmonicsReset(&b->harm);  /* started or moved: silence before it */
        got = port_ResampleBuffer(b, step, x, count < MIX_CHUNK ? count : MIX_CHUNK);
        if (!got)
            break;
        /* --harmonics: at the output's rate, the edge where the frequency puts it */
        port_HarmonicsSetup(&b->harm, b->freq, s_outRate,
                            b->freq < 44100 ? port_audioHarmonics : 0);
        port_HarmonicsRun(&b->harm, x, x, got, 2);
        for (n = 0; n < got; n++) {
            out[2 * n] += x[2 * n] * gainL;
            out[2 * n + 1] += x[2 * n + 1] * gainR;
        }
        out += 2 * got;
        count -= got;
    }
}

/* A sample's voice: from its PCM, or with --harmonics from hq, its enhanced copy at up times its
   rate (v->pos counts hq's frames then). */
static void mix_voice(PortVoice *v, float *out, int count)
{
    float x[MIX_CHUNK];
    const PortSample *s = v->s;
    unsigned int frames = s->hq ? s->frames * (unsigned int)s->up : s->frames;
    double step = (double)s->rate * (s->hq ? s->up : 1) * v->pitch / s_outRate;
    float gain = v->gain;

    while (count > 0) {
        int chunk = count < MIX_CHUNK ? count : MIX_CHUNK;
        int toEnd = 0, got;

        if (v->loop && s->loopFrom) {  /* up to its end, then on from its loop's start */
            double left = ceil((frames - v->pos) / step);

            toEnd = left <= chunk;
            if (toEnd)
                chunk = left < 1.0 ? 1 : (int)left;
        }
        got = s->hq ? port_ResampleSampleF(s->hq, frames, v->loop, &v->wrapped, &v->pos, step, x, chunk)
                        : port_ResampleSample(s->pcm, frames, v->loop, &v->wrapped, &v->pos, step, x, chunk);
        int n;

        if (toEnd && got == chunk) {
            v->pos += (double)s->loopFrom * (s->hq ? s->up : 1);
            v->wrapped = 0;
        }
        for (n = 0; n < got; n++) {
            out[2 * n] += x[n] * gain;
            out[2 * n + 1] += x[n] * gain;
        }
        if (!v->loop && v->pos >= frames) {
            v->playing = 0;
            break;
        }
        if (!got)
            break;
        out += 2 * got;
        count -= got;
    }
}

static void mix_fill(float *out, int count)
{
    PortSndBuffer *b;
    PortVoice *v;

    for (v = port_sndVoices; v; v = v->next) {
        if (v->playing)
            mix_voice(v, out, count);
    }
    for (b = port_sndBuffers; b; b = b->next) {
        if (b->playing)
            mix_buffer(b, out, count);
    }
}

static int mix_open(void)
{
    port_ResampleInit();
    if (!port_SdlOutputOpen(mix_fill, NULL, 2))
        return 0;
    port_SdlOutputStart();
    return 1;
}

/* The mixer reads the buffers' fields directly; nothing to do on a change. */
static void mix_nothing(PortSndBuffer *b)
{
    (void)b;
}

/* The mixer plays straight from the sample's PCM: nothing to hold. With --harmonics, a sample
   below 44.1 kHz is held as hq: its PCM at up times its rate (port_HarmonicsUp), enhanced. If there
   is no memory for it, it plays as it is. */
static int mix_sampleLoad(PortSample *s)
{
    int up = port_HarmonicsUp(s->rate);

    s->hq = NULL;
    s->up = 1;
    s->harm = 0;
    if (up > 1) {
        unsigned int frames = s->frames * (unsigned int)up;
        float *hq = (float *)malloc((size_t)frames * sizeof(float));

        if (hq) {
            double pos = 0.0;
            int whole = s->loop && !s->loopFrom;
            int wrapped = whole;  /* a loop's first frame follows its last */

            port_ResampleInit();
            port_ResampleSample(s->pcm, s->frames, whole, &wrapped, &pos, 1.0 / up, hq, (int)frames);
            port_HarmonicsSample(hq, frames, whole, s->rate, (double)s->rate * up, port_audioHarmonics);
            s->up = up;
            s->harm = port_audioHarmonics;
            s->hq = hq;
        }
    }
    return 1;
}

/* Called with no voice playing it, or (a switch) with the output closed. */
static void mix_sampleFree(PortSample *s)
{
    free(s->hq);
    s->hq = NULL;
}

static int mix_voicePlay(PortVoice *v)
{
    port_SdlOutputLock();
    v->pos = (double)v->start * (v->s->hq ? v->s->up : 1);
    v->wrapped = 0;
    v->playing = 1;
    port_SdlOutputUnlock();
    return 1;
}

static void mix_voiceStop(PortVoice *v)
{
    port_SdlOutputLock();
    v->playing = 0;
    port_SdlOutputUnlock();
}

/* gain and pitch are read by the mixer as they are */
static void mix_voiceChanged(PortVoice *v)
{
    (void)v;
}

static int mix_voiceDone(PortVoice *v)
{
    int done;

    port_SdlOutputLock();
    done = !v->playing;
    port_SdlOutputUnlock();
    return done;
}

/* A removed device comes as an event (port_SdlOutputRemoved); nothing to poll. */
static void mix_poll(void)
{
}

const PortAudioBackend port_audioSdl = {
    "SDL",
    mix_open, port_SdlOutputClose, port_SdlOutputLock, port_SdlOutputUnlock,
    mix_nothing, mix_nothing, mix_nothing, mix_nothing,
    mix_sampleLoad, mix_sampleFree, mix_voicePlay, mix_voiceStop, mix_voiceChanged, mix_voiceDone,
    NULL,  /* faithful only: no voice is placed */
    NULL,  /* and no reverb */
    mix_poll, out_listDevices,
    NULL,  /* nothing to reconfigure */
    out_devices,
};
