/* audio_al.c - the OpenAL Soft backend behind dsound_sdl.c's DirectSound.
 *
 * OpenAL Soft is LGPL, so it is loaded at run time, never linked: --audio-lib PATH if given, else
 * OpenAL32.dll next to the exe (the build copies OpenAL Soft's soft_oal.dll there under that name),
 * then whatever OpenAL32.dll Windows finds. If it is missing, lacks the extensions below or opens
 * no device, open() fails and --audio auto falls back to the SDL mixer.
 *
 * Samples (port_sound.h) become AL buffers, one per sample whatever its copies; each voice is an AL
 * source from a pool of 64 playing that buffer, from the voice's first frame, looping or not, at
 * its gain (AL_GAIN) and pitch (AL_PITCH). A voice the sound layer has released plays on until the
 * source stops by itself; then the front frees it (voiceDone).
 *
 * music.c's DirectSound buffer gets a source from the same pool while it plays, fed through a
 * callback buffer (AL_SOFT_callback_buffer) that reads the buffer's own memory at its play cursor.
 * So the cursor, looping and music.c writing one half while the other plays keep DirectSound's
 * meaning, exactly as in the SDL mixer; OpenAL resamples (AL_PITCH = frequency / the format's rate),
 * applies the volume (AL_GAIN) and mixes.
 *
 * Resampling: OpenAL Soft's sincs put their stopband at the source's Nyquist, so even the 47th
 * order is 9 dB down at 5 kHz on an 11,025 Hz source (the cubic default: 5 dB down, with images
 * only 9 dB down). So samples and streams at AL_DOUBLE_RATE or less reach OpenAL at twice their
 * rate, doubled by resample.c, flat to 5 kHz; the 47th order sinc (al_resamplerPick) then takes
 * them to the output's rate and pitch with room to spare. A doubled sample is 16-bit, or float if
 * the peaks between its frames pass full scale; a stream is float.
 *
 * Faithful mode (the default): every source plays as stereo straight to the left and right
 * outputs (AL_DIRECT_CHANNELS_SOFT; mono samples are loaded, and mono streams fed, as stereo with
 * both channels the same, since OpenAL would pan a mono source 3 dB down on each side), with no
 * distance model, no HRTF and no output limiter, so a centred sound is at full volume on both sides
 * and the mix clips as DirectSound's did. Pan (which the game never sets) is applied in the callback
 * the way DirectSound applied it, attenuating the far side.
 *
 * Enhanced mode (--audio-mode enhanced): the same, except that a placed voice (audio_spkr.c's
 * speakers, port_SndPlace) plays a mono copy of its sample as an ordinary OpenAL source, relative to
 * the listener, so OpenAL Soft pans it, or with HRTF (--hrtf) places it around the head, or on
 * surround speakers spreads it over them. Still no distance model: the game fades its speakers by
 * distance itself. Its gain is raised by s_placedGain, so that on average around the listener it
 * has the power of the faithful voice it replaces (by the layout, HRTF and rate the device gave,
 * al_outputReport). Such a voice is held (set up but not played) until its first place arrives.
 * The output limiter is on. With --reverb on (the default) and EFX, the world's voices (v->world:
 * engines, terrain, the boats' and the track's sounds, placed or not) send to one reverb slot, whose
 * level and decay follow the camera's surroundings (port_SndRoom from engine/room.c, al_room); music,
 * the announcer and the HUD stay dry.
 *
 * Speakers (--speakers auto|stereo|quad|5.1|7.1, either mode): auto leaves the layout to OpenAL
 * Soft, which takes the device's; otherwise it is asked for (ALC_SOFT_output_mode). Straight voices
 * and music play on the front pair whatever the layout (direct channels, remixing what doesn't
 * match); only placed voices use the other speakers. HRTF is for stereo only.
 *
 * Threads: OpenAL Soft calls the callbacks from its mixer thread. They read the buffers under
 * s_mutex, the backend's lock. Nothing calls into OpenAL while holding it, so the mixer never
 * waits on the game for longer than a field update. alSourceStop waits for a mix in progress to
 * finish, so a source can be given to another buffer as soon as it returns.
 *
 * --wav FILE: OpenAL Soft renders through its loopback device (ALC_SOFT_loopback) into
 * audio_sdl.c's output, which records it, so a run can be measured the same way on both backends.
 * With --speakers quad, 5.1 or 7.1 the loopback renders, and the file records, that layout.
 *
 * A reopened device (below) is asked for the same attributes (s_attrs) as the first: layout,
 * limiter and HRTF.
 *
 * The Esc menu's audio mode, HRTF, speakers and reverb apply at once (al_reconfigure): the device is
 * reset with the attributes they now ask for (alcResetDeviceSOFT, which keeps the context, the
 * sources and what they play), the reverb slot is made or removed, and placed voices go on straight
 * when faithful mode is chosen. A sample loaded in faithful mode gets its mono copy at its first
 * placed play. The loopback (--wav) keeps the layout it opened with.
 *
 * Devices: --audio-device NAME opens that output (port_AudioPickDevice over OpenAL's list), or the
 * default if it isn't there. On the default, OpenAL Soft follows the system's default device by
 * itself. Once a second (al_poll, from the message loop) the device is asked whether it is still
 * connected (ALC_EXT_disconnect); if not, it is reopened in place (ALC_SOFT_reopen_device): the
 * chosen device if it is back, else the default. Sources and buffers survive a reopen, and the
 * sounds playing carry on from where their cursors are.
 */

#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AL_NO_PROTOTYPES
#define ALC_NO_PROTOTYPES
#include <AL/al.h>
#include <AL/alc.h>
#include <AL/alext.h>
#include <AL/efx.h>

#include "port_sdl.h"
#include "port_audio.h"
#include "resample.h"

#define AL_VOICES 64   /* sources: the game's 16 voices and the music, with room to spare */
#define AL_DOUBLE_RATE 22050  /* sources up to this rate are doubled (above) */

/* Enhanced: a placed voice's gain over a straight one's, by output layout. A faithful voice is full
   on both front speakers (power sqrt 2); a placed one at unit gain has, on average around the
   listener, a power of 0.872 on stereo (0.596 a side straight ahead, 1 on one side at 90 degrees),
   0.964 on quad and 0.97 on 5.1 or 7.1. With the built-in HRTF (a 44.1 kHz set) it is 0.725 at
   44.1 kHz and 0.785 at 48 kHz. OpenAL Soft 1.24.3 and 1.25.1 (the same) with their defaults,
   measured through the loopback device by port_hydro/tools/al_pangain.py: tones from 250 Hz to 4 kHz,
   16 directions (docs/port.md). */
#define AL_PLACED_GAIN 1.62f
#define AL_PLACED_GAIN_QUAD 1.47f
#define AL_PLACED_GAIN_SURROUND 1.45f
#define AL_PLACED_GAIN_HRTF_44K 1.95f
#define AL_PLACED_GAIN_HRTF_48K 1.80f

#define AL_FUNCS(X) \
    X(LPALCOPENDEVICE, alcOpenDevice) \
    X(LPALCCLOSEDEVICE, alcCloseDevice) \
    X(LPALCCREATECONTEXT, alcCreateContext) \
    X(LPALCDESTROYCONTEXT, alcDestroyContext) \
    X(LPALCMAKECONTEXTCURRENT, alcMakeContextCurrent) \
    X(LPALCISEXTENSIONPRESENT, alcIsExtensionPresent) \
    X(LPALCGETPROCADDRESS, alcGetProcAddress) \
    X(LPALCGETSTRING, alcGetString) \
    X(LPALCGETINTEGERV, alcGetIntegerv) \
    X(LPALISEXTENSIONPRESENT, alIsExtensionPresent) \
    X(LPALGETPROCADDRESS, alGetProcAddress) \
    X(LPALGETSTRING, alGetString) \
    X(LPALGETINTEGER, alGetInteger) \
    X(LPALGETERROR, alGetError) \
    X(LPALDISTANCEMODEL, alDistanceModel) \
    X(LPALGENSOURCES, alGenSources) \
    X(LPALDELETESOURCES, alDeleteSources) \
    X(LPALGENBUFFERS, alGenBuffers) \
    X(LPALDELETEBUFFERS, alDeleteBuffers) \
    X(LPALBUFFERDATA, alBufferData) \
    X(LPALBUFFERIV, alBufferiv) \
    X(LPALSOURCEI, alSourcei) \
    X(LPALSOURCEF, alSourcef) \
    X(LPALLISTENERF, alListenerf) \
    X(LPALSOURCE3F, alSource3f) \
    X(LPALSOURCE3I, alSource3i) \
    X(LPALGETSOURCEI, alGetSourcei) \
    X(LPALSOURCEPLAY, alSourcePlay) \
    X(LPALSOURCESTOP, alSourceStop)

static struct {
#define X(type, name) type name;
    AL_FUNCS(X)
#undef X
    LPALBUFFERCALLBACKSOFT alBufferCallbackSOFT;
    LPALCLOOPBACKOPENDEVICESOFT alcLoopbackOpenDeviceSOFT;
    LPALCRENDERSAMPLESSOFT alcRenderSamplesSOFT;
    LPALCREOPENDEVICESOFT alcReopenDeviceSOFT;
    LPALGETSTRINGISOFT alGetStringiSOFT;  /* AL_SOFT_source_resampler */
    LPALCRESETDEVICESOFT alcResetDeviceSOFT;  /* ALC_SOFT_HRTF: new attributes, the Esc menu */
    /* EFX (ALC_EXT_EFX), enhanced audio's reverb */
    LPALGENEFFECTS alGenEffects;
    LPALDELETEEFFECTS alDeleteEffects;
    LPALEFFECTI alEffecti;
    LPALEFFECTF alEffectf;
    LPALGENAUXILIARYEFFECTSLOTS alGenAuxiliaryEffectSlots;
    LPALDELETEAUXILIARYEFFECTSLOTS alDeleteAuxiliaryEffectSlots;
    LPALAUXILIARYEFFECTSLOTI alAuxiliaryEffectSloti;
    LPALAUXILIARYEFFECTSLOTF alAuxiliaryEffectSlotf;
} al;

typedef struct AlVoice {
    ALuint src, buf;        /* buf: the callback buffer, for a stream */
    PortVoice *sv;          /* the sample voice playing on it (game thread only) */
    PortSndBuffer *owner;   /* the stream playing on it (under s_mutex) */
    int drained;            /* the callback has ended the stream (under s_mutex) */
    int spatial;            /* plays a placed voice's mono buffer, panned by OpenAL (enhanced) */
    int held;               /* set up for a placed voice, waiting for its first place */
    int up;                 /* a stream: frames fed per frame of the buffer (al_up when attached) */
} AlVoice;

static HMODULE s_lib;
static ALCdevice *s_dev;
static ALCcontext *s_ctx;
static SDL_mutex *s_mutex;
static AlVoice s_voices[AL_VOICES];
static int s_voiceCount;
static ALint s_directChannels;
static int s_loopback;
static volatile int s_rendering;
static int s_disconnectExt;
static DWORD s_lastCheck;
static int s_lost;
static int s_warnedFull;
static float s_placedGain = AL_PLACED_GAIN;  /* enhanced: by the output's layout, HRTF and rate */
static char s_devName[256];   /* the chosen device as OpenAL names it; empty for the default */
static ALCint s_attrs[16];    /* the context's attributes, asked for again when a device is reopened */
static int s_attrBase;        /* where the choices' attributes start in s_attrs (after the loopback's format) */
static int s_heardEnhanced;   /* the mode last reported (al_open, al_reconfigure) */
/* enhanced audio's reverb (al_room): one effect in one slot, which the world's voices send to */
static ALuint s_effect, s_slot;
static int s_eax;             /* the effect is EAX reverb (else standard reverb) */
static float s_slotGain = -1.0f, s_decay = -1.0f;

static void al_lock(void)
{
    if (s_mutex) {
        Uint64 t0 = SDL_GetPerformanceCounter();

        SDL_LockMutex(s_mutex);
        port_SndWaited(t0);
    }
}

static void al_unlock(void)
{
    if (s_mutex)
        SDL_UnlockMutex(s_mutex);
}

static short al_to16(float f)
{
    f *= 32768.0f;
    if (f >= 32767.0f)
        return 32767;
    if (f <= -32768.0f)
        return -32768;
    return (short)lrintf(f);
}

/* What OpenAL is given of a source at this rate: frames per frame of it. With --harmonics, enough
   to reach 44.1 kHz (port_HarmonicsUp), so the octave the enhancer adds fits. */
static int al_up(DWORD rate)
{
    int up = port_HarmonicsUp((int)rate);

    return up > 1 ? up : rate <= AL_DOUBLE_RATE ? 2 : 1;
}

/* The source's stream: the owner's frames from its play cursor, as float stereo, at the format's
   rate or a multiple of it (al_up), enhanced with --harmonics (b->harm). Short of what was asked ends the stream: a one-shot reached its end
   (stopping with its cursor back at the start, as in DirectSound) or the buffer was stopped. */
static ALsizei AL_APIENTRY al_callback(ALvoid *user, ALvoid *data, ALsizei bytes)
{
    AlVoice *v = (AlVoice *)user;
    PortSndBuffer *b;
    float *out = (float *)data;
    ALsizei want = bytes / (ALsizei)(2 * sizeof(float)), n = 0, k;

    SDL_LockMutex(s_mutex);
    b = v->owner;
    if (b && b->playing) {
        if (!b->histValid)
            port_HarmonicsReset(&b->harm);  /* started or moved: silence before it */
        n = port_ResampleBuffer(b, 1.0 / v->up, out, want);
        port_HarmonicsSetup(&b->harm, b->rate, (double)b->rate * v->up, port_audioHarmonics);
        port_HarmonicsRun(&b->harm, out, out, n, 2);
        if (b->panL != 1.0f || b->panR != 1.0f) {
            for (k = 0; k < n; k++) {
                out[2 * k] *= b->panL;
                out[2 * k + 1] *= b->panR;
            }
        }
    }
    if (n < want)
        v->drained = 1;
    SDL_UnlockMutex(s_mutex);
    return n * (ALsizei)(2 * sizeof(float));
}

static void al_params(AlVoice *v, const PortSndBuffer *b)
{
    al.alSourcef(v->src, AL_GAIN, b->gain);
    al.alSourcef(v->src, AL_PITCH, (float)b->freq / (float)b->rate);
}

/* Take the source back: stopped, no owner. */
static void al_detach(AlVoice *v)
{
    al.alSourceStop(v->src);
    al_lock();
    if (v->owner)
        v->owner->voice = NULL;
    v->owner = NULL;
    v->drained = 0;
    al_unlock();
}

/* A free source: one nobody holds, or one whose stream has finished since (a one-shot that
   reached its end). Sample voices are given back by the front. */
static AlVoice *al_slot(void)
{
    AlVoice *v = NULL;
    int k;

    for (k = 0; k < s_voiceCount && !v; k++) {
        if (!s_voices[k].owner && !s_voices[k].sv)
            v = &s_voices[k];
    }
    /* sources whose buffer has finished since (a one-shot that reached its end) */
    for (k = 0; k < s_voiceCount && !v; k++) {
        int ended;

        al_lock();
        ended = s_voices[k].owner && !s_voices[k].owner->playing;
        al_unlock();
        if (ended) {
            al_detach(&s_voices[k]);
            v = &s_voices[k];
        }
    }
    if (!v && !s_warnedFull++)
        fprintf(stderr, "port: OpenAL: all %d sources busy, a sound is dropped\n", s_voiceCount);
    return v;
}

static AlVoice *al_attach(PortSndBuffer *b)
{
    AlVoice *v = al_slot();

    if (!v)
        return NULL;
    al.alSourcei(v->src, AL_BUFFER, 0);
    al.alSourcei(v->src, AL_LOOPING, AL_FALSE);
    al_lock();
    v->owner = b;
    v->drained = 0;
    v->up = al_up(b->rate);
    b->voice = v;
    al_unlock();
    al.alBufferCallbackSOFT(v->buf, AL_FORMAT_STEREO_FLOAT32, (ALsizei)(b->rate * v->up), al_callback, v);
    al.alSourcei(v->src, AL_DIRECT_CHANNELS_SOFT, s_directChannels);
    if (s_slot)
        al.alSource3i(v->src, AL_AUXILIARY_SEND_FILTER, AL_EFFECTSLOT_NULL, 0, AL_FILTER_NULL);  /* music: dry */
    al.alSourcei(v->src, AL_BUFFER, (ALint)v->buf);
    al_params(v, b);
    return v;
}

/* The output devices OpenAL lists (ALC_ENUMERATE_ALL_EXT if it has it), into names[] (ending
   with NULL); the default's name in *def. */
static void al_devices(const char **names, int max, const char **def)
{
    int all = al.alcIsExtensionPresent(NULL, "ALC_ENUMERATE_ALL_EXT");
    const char *p = al.alcGetString(NULL, all ? ALC_ALL_DEVICES_SPECIFIER : ALC_DEVICE_SPECIFIER);
    int n = 0;

    while (p && *p && n < max - 1) {
        names[n++] = p;
        p += strlen(p) + 1;
    }
    names[n] = NULL;
    if (def)
        *def = al.alcGetString(NULL, all ? ALC_DEFAULT_ALL_DEVICES_SPECIFIER : ALC_DEFAULT_DEVICE_SPECIFIER);
}

static const char *al_deviceName(void)
{
    return s_devName[0] ? s_devName : NULL;
}

/* The output OpenAL Soft gave us: its layout, rate and HRTF, printed, and the placed gain for them.
   Returns whether HRTF is on. */
static int al_outputReport(void)
{
    ALCint mode = 0, rate = 0, hrtf = 0;
    const char *layout;

    if (al.alcIsExtensionPresent(s_dev, "ALC_SOFT_output_mode"))
        al.alcGetIntegerv(s_dev, ALC_OUTPUT_MODE_SOFT, 1, &mode);
    al.alcGetIntegerv(s_dev, ALC_FREQUENCY, 1, &rate);
    if (al.alcIsExtensionPresent(s_dev, "ALC_SOFT_HRTF"))
        al.alcGetIntegerv(s_dev, ALC_HRTF_SOFT, 1, &hrtf);
    switch (mode) {
    case ALC_MONO_SOFT: layout = "mono"; break;
    case ALC_STEREO_SOFT: case ALC_STEREO_BASIC_SOFT: layout = "stereo"; break;
    case ALC_STEREO_UHJ_SOFT: layout = "stereo (UHJ)"; break;
    case ALC_STEREO_HRTF_SOFT: layout = "stereo (HRTF)"; break;
    case ALC_QUAD_SOFT: layout = "quad"; break;
    case ALC_SURROUND_5_1_SOFT: layout = "5.1"; break;
    case ALC_SURROUND_6_1_SOFT: layout = "6.1"; break;
    case ALC_SURROUND_7_1_SOFT: layout = "7.1"; break;
    default: layout = "unknown layout"; break;
    }
    if (hrtf)
        s_placedGain = rate < 46050 ? AL_PLACED_GAIN_HRTF_44K : AL_PLACED_GAIN_HRTF_48K;
    else if (mode == ALC_QUAD_SOFT)
        s_placedGain = AL_PLACED_GAIN_QUAD;
    else if (mode == ALC_SURROUND_5_1_SOFT || mode == ALC_SURROUND_6_1_SOFT || mode == ALC_SURROUND_7_1_SOFT)
        s_placedGain = AL_PLACED_GAIN_SURROUND;
    else
        s_placedGain = AL_PLACED_GAIN;  /* stereo; UHJ and mono not measured */
    printf("port: OpenAL: output %s, %d Hz", layout, rate);
    if (hrtf)
        printf(", HRTF %s", al.alcGetString(s_dev, ALC_HRTF_SPECIFIER_SOFT));
    if (port_audioEnhanced)
        printf(", placed gain %.2f", s_placedGain);
    printf("\n");
    if (port_audioSpeakers && !hrtf) {
        static const ALCint want[9] = {0, 0, ALC_STEREO_SOFT, 0, ALC_QUAD_SOFT, 0, ALC_SURROUND_5_1_SOFT, 0,
                                       ALC_SURROUND_7_1_SOFT};
        int match = mode == want[port_audioSpeakers]
                    || (port_audioSpeakers == 2 && (mode == ALC_STEREO_BASIC_SOFT || mode == ALC_STEREO_UHJ_SOFT));

        if (mode && !match)
            printf("port: OpenAL: --speakers asked for another layout; the device gave this one\n");
    }
    return hrtf != 0;
}

static float s_listenerGain = -1.0f;  /* the listener's AL_GAIN as set; -1: not yet in this context */

/* Once a frame: the output's gain (port_AudioOutputGain: muted, --output-volume) as the
   listener's. Once a second: a lost device (unplugged,
   or the driver gone) is reopened in place. */
static void al_poll(void)
{
    ALCint connected = 1;
    DWORD now;
    /* with --wav, OpenAL renders through a loopback into the SDL output, which applies the gain */
    float gain = s_loopback ? 1.0f : port_AudioOutputGain();

    if (s_ctx && gain != s_listenerGain) {
        al.alListenerf(AL_GAIN, gain);
        s_listenerGain = gain;
    }

    if (!s_dev || s_loopback || !s_disconnectExt || !al.alcReopenDeviceSOFT)
        return;
    now = GetTickCount();
    if (now - s_lastCheck < 1000)
        return;
    s_lastCheck = now;
    if (!s_lost) {
        al.alcGetIntegerv(s_dev, ALC_CONNECTED, 1, &connected);
        if (connected)
            return;
        printf("port: OpenAL: output device lost\n");
        s_lost = 1;
    }
    /* the chosen device if it is back (the list is read again), else the default */
    if (port_audioDevice) {
        const char *names[65];
        const char *pick;

        al_devices(names, 65, NULL);
        pick = port_AudioPickDevice(names, "OpenAL");
        if (pick && al.alcReopenDeviceSOFT(s_dev, pick, s_attrs)) {
            s_lost = 0;
            printf("port: OpenAL: reopened %s\n", pick);
            al_outputReport();
            return;
        }
    }
    if (al.alcReopenDeviceSOFT(s_dev, NULL, s_attrs)) {
        s_lost = 0;
        printf("port: OpenAL: reopened the default device, %s\n", al.alcGetString(s_dev, ALC_DEVICE_SPECIFIER));
        al_outputReport();
    }
}

static void al_play(PortSndBuffer *b)
{
    AlVoice *v = (AlVoice *)b->voice;

    if (v) {
        ALint state = 0;
        int drained;

        al_lock();
        drained = v->drained;
        v->drained = 0;
        al_unlock();
        al.alGetSourcei(v->src, AL_SOURCE_STATE, &state);
        if (state == AL_PLAYING && !drained)
            return;  /* already playing: Play only changed the looping flag */
        al.alSourceStop(v->src);
    } else {
        v = al_attach(b);
        if (!v)
            return;
    }
    al.alSourcePlay(v->src);
}

static void al_stop(PortSndBuffer *b)
{
    if (b->voice)
        al_detach((AlVoice *)b->voice);
}

static void al_changed(PortSndBuffer *b)
{
    if (b->voice)
        al_params((AlVoice *)b->voice, b);
}

/* ---- samples and voices ---- */

/* An AL buffer of the sample in `channels` (2: both the same), at s->up times its rate (doubled if
   its rate is low, more with --harmonics, which enhances it: s->harm); 0 if it can't be held. */
static ALuint al_sampleBuffer(const PortSample *s, int channels)
{
    unsigned int frames = s->frames * (unsigned int)s->up, n;
    float *wide = NULL;
    short *pcm = NULL;
    int c, isFloat = 0, size;
    int whole = s->loop && !s->loopFrom;  /* its ends meet */
    ALenum format;
    ALuint buf = 0;

    if (s->up > 1) {
        double pos = 0.0;
        int wrapped = whole;  /* a loop's first frame follows its last */

        wide = (float *)calloc(frames, channels * sizeof(float));
        if (!wide)
            return 0;
        port_ResampleSample(s->pcm, s->frames, whole, &wrapped, &pos, 1.0 / s->up, wide, (int)frames);
        if (s->harm)
            port_HarmonicsSample(wide, frames, whole, s->rate, (double)s->rate * s->up, s->harm);
        for (n = 0; n < frames && !isFloat; n++)
            isFloat = fabsf(wide[n]) > 1.0f;
    }
    if (isFloat) {
        /* spread over the channels from the end, in place */
        for (n = frames; n-- > 0;)
            for (c = channels; c-- > 0;)
                wide[channels * n + c] = wide[n];
        format = channels == 2 ? AL_FORMAT_STEREO_FLOAT32 : AL_FORMAT_MONO_FLOAT32;
        size = sizeof(float);
    } else {
        pcm = (short *)malloc((size_t)frames * channels * sizeof(short));
        if (!pcm) {
            free(wide);
            return 0;
        }
        for (n = 0; n < frames; n++) {
            short x = wide ? al_to16(wide[n]) : s->pcm[n];

            for (c = 0; c < channels; c++)
                pcm[channels * n + c] = x;
        }
        format = channels == 2 ? AL_FORMAT_STEREO16 : AL_FORMAT_MONO16;
        size = sizeof(short);
    }
    al.alGetError();
    al.alGenBuffers(1, &buf);
    if (al.alGetError() == AL_NO_ERROR) {
        al.alBufferData(buf, format, isFloat ? (const void *)wide : (const void *)pcm,
                        (ALsizei)(frames * channels * size), s->rate * s->up);
        if (al.alGetError() != AL_NO_ERROR) {
            al.alDeleteBuffers(1, &buf);
            buf = 0;
        } else if (s->loopFrom && al.alIsExtensionPresent("AL_SOFT_loop_points")) {
            ALint points[2] = { (ALint)(s->loopFrom * (unsigned int)s->up), (ALint)frames };

            al.alBufferiv(buf, AL_LOOP_POINTS_SOFT, points);
        }
    } else {
        buf = 0;
    }
    free(wide);
    free(pcm);
    return buf;
}

/* Enhanced: the mono copy placed voices play (made when the sample loads, or at its first placed
   play if enhanced audio was chosen since); without it they are heard straight. */
static void al_sampleMono(PortSample *s)
{
    s->handle3d = al_sampleBuffer(s, 1);
}

static int al_sampleLoad(PortSample *s)
{
    s->up = al_up((DWORD)s->rate);
    s->harm = port_HarmonicsUp(s->rate) ? port_audioHarmonics : 0;
    s->handle = al_sampleBuffer(s, 2);
    s->handle3d = 0;
    if (!s->handle)
        return 0;
    if (port_audioEnhanced)
        al_sampleMono(s);
    return 1;
}

static void al_sampleFree(PortSample *s)
{
    ALuint buf = s->handle;

    if (buf)
        al.alDeleteBuffers(1, &buf);
    s->handle = 0;
    buf = s->handle3d;
    if (buf)
        al.alDeleteBuffers(1, &buf);
    s->handle3d = 0;
}

static void al_voiceParams(AlVoice *a, const PortVoice *v)
{
    al.alSourcef(a->src, AL_GAIN, a->spatial ? v->gain * s_placedGain : v->gain);
    al.alSourcef(a->src, AL_PITCH, v->pitch);
}

/* The source plays v's sample straight (stereo, direct channels) or, spatial, its mono copy panned
   from v->place; from v's first frame, not yet started. */
static void al_voiceSetup(AlVoice *a, PortVoice *v, int spatial)
{
    a->spatial = spatial;
    al.alSourcei(a->src, AL_BUFFER, 0);
    al.alSourcei(a->src, AL_DIRECT_CHANNELS_SOFT, spatial ? AL_FALSE : s_directChannels);
    al.alSource3f(a->src, AL_POSITION, 0.0f, 0.0f, 0.0f);
    al.alSourcei(a->src, AL_BUFFER, (ALint)(spatial ? v->s->handle3d : v->s->handle));
    al.alSourcei(a->src, AL_LOOPING, v->loop ? AL_TRUE : AL_FALSE);
    if (s_slot)
        al.alSource3i(a->src, AL_AUXILIARY_SEND_FILTER, v->world ? (ALint)s_slot : AL_EFFECTSLOT_NULL, 0,
                      AL_FILTER_NULL);
    al_voiceParams(a, v);
    al.alSourcei(a->src, AL_SAMPLE_OFFSET, (ALint)(v->start * (unsigned int)v->s->up));
}

static int al_voicePlay(PortVoice *v)
{
    AlVoice *a;

    if (!v->s->handle)
        return 0;  /* a sample OpenAL couldn't hold */
    a = al_slot();
    if (!a)
        return 0;
    a->sv = v;
    v->slot = a;
    if (v->spatial && !v->s->handle3d)
        al_sampleMono(v->s);
    if (v->spatial && v->s->handle3d) {
        al_voiceSetup(a, v, 1);
        a->held = 1;  /* until al_voicePlace says where */
        return 1;
    }
    al_voiceSetup(a, v, 0);
    al.alSourcePlay(a->src);
    return 1;
}

/* Enhanced: a held voice starts, placed or (nowhere to place it) straight; a playing one moves. */
static void al_voicePlace(PortVoice *v)
{
    AlVoice *a = (AlVoice *)v->slot;

    if (!a || !a->spatial)
        return;
    if (v->placed)
        al.alSource3f(a->src, AL_POSITION, v->place[0], v->place[1], v->place[2]);
    if (!a->held)
        return;
    a->held = 0;
    if (!v->placed)
        al_voiceSetup(a, v, 0);
    al.alSourcePlay(a->src);
}

static void al_voiceStop(PortVoice *v)
{
    AlVoice *a = (AlVoice *)v->slot;

    if (!a)
        return;
    al.alSourceStop(a->src);
    al.alSourcei(a->src, AL_BUFFER, 0);
    a->sv = NULL;
    a->held = 0;
    v->slot = NULL;
}

static void al_voiceChanged(PortVoice *v)
{
    if (v->slot)
        al_voiceParams((AlVoice *)v->slot, v);
}

static int al_voiceDone(PortVoice *v)
{
    ALint state = AL_STOPPED;

    if (v->slot) {
        if (((AlVoice *)v->slot)->held)
            return 0;  /* not started yet */
        al.alGetSourcei(((AlVoice *)v->slot)->src, AL_SOURCE_STATE, &state);
    }
    return state != AL_PLAYING;
}

/* Enhanced audio: the reverb follows the camera's surroundings (engine/room.c). The wet level is the
   slot's gain: none below an enclosure of ROOM_OPEN (open water with banks), rising to ROOM_WET in
   a cave. The decay and the delays grow with how far the surfaces are (a jungle channel's hits
   average 200-400 units, the lava cave's 700): decay 0.6 s plus 1 s per 400 units, up to 3 s.
   The values are our own, not a preset. */
#define ROOM_OPEN 0.15f
#define ROOM_WET 0.7f

static void al_reverbParams(float decay, float distance)
{
    float refl = distance / 12000.0f, late = distance / 30000.0f;

    if (refl < 0.005f)
        refl = 0.005f;
    else if (refl > 0.08f)
        refl = 0.08f;
    if (late < 0.005f)
        late = 0.005f;
    else if (late > 0.05f)
        late = 0.05f;
    if (s_eax) {
        al.alEffectf(s_effect, AL_EAXREVERB_DENSITY, 1.0f);
        al.alEffectf(s_effect, AL_EAXREVERB_DIFFUSION, 0.9f);
        al.alEffectf(s_effect, AL_EAXREVERB_GAIN, 0.5f);
        al.alEffectf(s_effect, AL_EAXREVERB_GAINHF, 0.7f);
        al.alEffectf(s_effect, AL_EAXREVERB_DECAY_TIME, decay);
        al.alEffectf(s_effect, AL_EAXREVERB_DECAY_HFRATIO, 0.7f);
        al.alEffectf(s_effect, AL_EAXREVERB_REFLECTIONS_GAIN, 0.4f);
        al.alEffectf(s_effect, AL_EAXREVERB_REFLECTIONS_DELAY, refl);
        al.alEffectf(s_effect, AL_EAXREVERB_LATE_REVERB_GAIN, 1.2f);
        al.alEffectf(s_effect, AL_EAXREVERB_LATE_REVERB_DELAY, late);
    } else {
        al.alEffectf(s_effect, AL_REVERB_DENSITY, 1.0f);
        al.alEffectf(s_effect, AL_REVERB_DIFFUSION, 0.9f);
        al.alEffectf(s_effect, AL_REVERB_GAIN, 0.5f);
        al.alEffectf(s_effect, AL_REVERB_GAINHF, 0.7f);
        al.alEffectf(s_effect, AL_REVERB_DECAY_TIME, decay);
        al.alEffectf(s_effect, AL_REVERB_DECAY_HFRATIO, 0.7f);
        al.alEffectf(s_effect, AL_REVERB_REFLECTIONS_GAIN, 0.4f);
        al.alEffectf(s_effect, AL_REVERB_REFLECTIONS_DELAY, refl);
        al.alEffectf(s_effect, AL_REVERB_LATE_REVERB_GAIN, 1.2f);
        al.alEffectf(s_effect, AL_REVERB_LATE_REVERB_DELAY, late);
    }
    al.alAuxiliaryEffectSloti(s_slot, AL_EFFECTSLOT_EFFECT, (ALint)s_effect);  /* takes the new values */
}

static void al_room(float enclosure, float distance)
{
    float wet, decay;

    if (!s_slot)
        return;
    wet = (enclosure - ROOM_OPEN) / (1.0f - ROOM_OPEN);
    wet = wet < 0.0f ? 0.0f : wet > 1.0f ? ROOM_WET : wet * ROOM_WET;
    if (wet != s_slotGain && (wet == 0.0f || fabsf(wet - s_slotGain) > 0.005f)) {
        al.alAuxiliaryEffectSlotf(s_slot, AL_EFFECTSLOT_GAIN, wet);
        s_slotGain = wet;
    }
    decay = 0.6f + distance / 400.0f;
    if (decay > 3.0f)
        decay = 3.0f;
    if (s_decay < 0.0f || fabsf(decay - s_decay) > s_decay * 0.05f) {
        al_reverbParams(decay, distance);
        s_decay = decay;
    }
}

/* Enhanced audio: one reverb slot, if OpenAL has EFX. */
static void al_reverbOpen(void)
{
    if (!port_audioEnhanced || !port_audioReverb || !al.alcIsExtensionPresent(s_dev, "ALC_EXT_EFX"))
        return;
#define EFX(type, name) al.name = (type)al.alGetProcAddress(#name);
    EFX(LPALGENEFFECTS, alGenEffects)
    EFX(LPALDELETEEFFECTS, alDeleteEffects)
    EFX(LPALEFFECTI, alEffecti)
    EFX(LPALEFFECTF, alEffectf)
    EFX(LPALGENAUXILIARYEFFECTSLOTS, alGenAuxiliaryEffectSlots)
    EFX(LPALDELETEAUXILIARYEFFECTSLOTS, alDeleteAuxiliaryEffectSlots)
    EFX(LPALAUXILIARYEFFECTSLOTI, alAuxiliaryEffectSloti)
    EFX(LPALAUXILIARYEFFECTSLOTF, alAuxiliaryEffectSlotf)
#undef EFX
    if (!al.alGenEffects || !al.alDeleteEffects || !al.alEffecti || !al.alEffectf || !al.alGenAuxiliaryEffectSlots
        || !al.alDeleteAuxiliaryEffectSlots || !al.alAuxiliaryEffectSloti || !al.alAuxiliaryEffectSlotf)
        return;
    al.alGetError();
    al.alGenEffects(1, &s_effect);
    if (al.alGetError() != AL_NO_ERROR) {
        s_effect = 0;
        return;
    }
    al.alEffecti(s_effect, AL_EFFECT_TYPE, AL_EFFECT_EAXREVERB);
    s_eax = al.alGetError() == AL_NO_ERROR;
    if (!s_eax) {
        al.alEffecti(s_effect, AL_EFFECT_TYPE, AL_EFFECT_REVERB);
        if (al.alGetError() != AL_NO_ERROR) {
            al.alDeleteEffects(1, &s_effect);
            s_effect = 0;
            return;
        }
    }
    al.alGenAuxiliaryEffectSlots(1, &s_slot);
    if (al.alGetError() != AL_NO_ERROR) {
        s_slot = 0;
        al.alDeleteEffects(1, &s_effect);
        s_effect = 0;
        return;
    }
    al.alAuxiliaryEffectSlotf(s_slot, AL_EFFECTSLOT_GAIN, 0.0f);
    s_slotGain = 0.0f;
    s_decay = -1.0f;
    al_room(0.0f, 0.0f);
    printf("port: OpenAL: reverb (%s) for the world's sounds\n", s_eax ? "EAX reverb" : "reverb");
}

static void al_reverbClose(void)
{
    if (s_slot)
        al.alDeleteAuxiliaryEffectSlots(1, &s_slot);
    if (s_effect)
        al.alDeleteEffects(1, &s_effect);
    s_slot = s_effect = 0;
    s_slotGain = s_decay = -1.0f;
}

/* --wav: OpenAL Soft renders into audio_sdl.c's output */
static void al_loopFill(float *out, int frames)
{
    if (s_rendering)
        al.alcRenderSamplesSOFT(s_dev, out, frames);
}

static int al_loadLibrary(void)
{
    char path[MAX_PATH];
    DWORD n;
    char *slash;

    if (port_audioLib) {
        s_lib = LoadLibraryA(port_audioLib);
        if (!s_lib) {
            printf("port: OpenAL: can't load %s\n", port_audioLib);
            return 0;
        }
    } else {
        n = GetModuleFileNameA(NULL, path, sizeof(path));
        slash = n && n < sizeof(path) ? strrchr(path, '\\') : NULL;
        if (slash && (size_t)(slash + 1 - path) + sizeof("OpenAL32.dll") <= sizeof(path)) {
            strcpy(slash + 1, "OpenAL32.dll");
            s_lib = LoadLibraryA(path);
        }
        if (!s_lib)
            s_lib = LoadLibraryA("OpenAL32.dll");
        if (!s_lib) {
            printf("port: OpenAL: no OpenAL32.dll\n");
            return 0;
        }
    }
#define X(type, name) \
    if (!(al.name = (type)(void *)GetProcAddress(s_lib, #name))) { \
        printf("port: OpenAL: OpenAL32.dll has no %s\n", #name); \
        return 0; \
    }
    AL_FUNCS(X)
#undef X
    return 1;
}

/* The attributes the player's choices ask of the device, into s_attrs from s_attrBase (after the
   loopback's format), ending the list: the layout (--speakers), the limiter and HRTF. report: say
   what can't be had (at open, and when the menu changes them). */
static void al_deviceAttrs(int report)
{
    ALCint *attrs = s_attrs;
    int a = s_attrBase;
    int surround = port_audioSpeakers > 2;

    if (!s_loopback && port_audioSpeakers) {
        /* a layout asked for; auto leaves it to OpenAL Soft (the device's own). The loopback keeps
           the format it opened with, which the SDL output's channels follow. */
        static const ALCint modes[9] = {0, 0, ALC_STEREO_SOFT, 0, ALC_QUAD_SOFT, 0, ALC_SURROUND_5_1_SOFT, 0,
                                        ALC_SURROUND_7_1_SOFT};

        if (al.alcIsExtensionPresent(s_dev, "ALC_SOFT_output_mode")) {
            attrs[a++] = ALC_OUTPUT_MODE_SOFT;
            attrs[a++] = modes[port_audioSpeakers];
        } else if (report) {
            printf("port: OpenAL: no ALC_SOFT_output_mode; --speakers is left to the device\n");
        }
    }
    if (al.alcIsExtensionPresent(s_dev, "ALC_SOFT_output_limiter")) {
        /* faithful: the mix clips, as DirectSound's did; enhanced: limited (asked for, as OpenAL
           Soft leaves it off by default for float output such as --wav's loopback) */
        attrs[a++] = ALC_OUTPUT_LIMITER_SOFT;
        attrs[a++] = port_audioEnhanced ? ALC_TRUE : ALC_FALSE;
    }
    if (al.alcIsExtensionPresent(s_dev, "ALC_SOFT_HRTF")) {
        /* faithful: never (nothing is placed, but OpenAL Soft may choose it for headphones);
           surround speakers: never (HRTF is for stereo headphones) */
        if (report && surround && port_audioEnhanced && port_audioHrtf > 0)
            printf("port: OpenAL: --hrtf on needs stereo; with --speakers %s, no HRTF\n",
                   port_audioSpeakers == 4 ? "quad" : port_audioSpeakers == 6 ? "5.1" : "7.1");
        attrs[a++] = ALC_HRTF_SOFT;
        attrs[a++] = !port_audioEnhanced || port_audioHrtf == 0 || surround ? ALC_FALSE
                     : port_audioHrtf > 0 ? ALC_TRUE : ALC_DONT_CARE_SOFT;
    }
    attrs[a] = 0;
}

/* Faithful mode chosen while a placed voice plays: it goes on straight from where it is (a held one
   starts straight), since nothing will place it any more. */
static void al_voiceStraighten(PortVoice *v)
{
    AlVoice *a = (AlVoice *)v->slot;
    ALint offset = 0, state = AL_STOPPED;

    v->spatial = 0;
    v->placed = 0;
    if (!a || !a->spatial)
        return;
    if (a->held) {
        a->held = 0;
        al_voiceSetup(a, v, 0);
        al.alSourcePlay(a->src);
        return;
    }
    al.alGetSourcei(a->src, AL_SOURCE_STATE, &state);
    if (state != AL_PLAYING)
        return;  /* a one-shot that has finished: the front frees it */
    al.alGetSourcei(a->src, AL_SAMPLE_OFFSET, &offset);
    al.alSourceStop(a->src);
    al_voiceSetup(a, v, 0);
    al.alSourcei(a->src, AL_SAMPLE_OFFSET, offset);
    al.alSourcePlay(a->src);
}

/* The reverb slot made or removed as enhanced audio and --reverb now ask; voices playing in the
   world send to it from now on. A slot can't be deleted while a source sends to it, so every
   source's send is cleared first. */
static void al_reverbSet(void)
{
    int want = port_audioEnhanced && port_audioReverb;
    PortVoice *v;
    int k;

    if (want && !s_slot) {
        al_reverbOpen();
        for (v = port_sndVoices; v && s_slot; v = v->next) {
            if (v->slot && v->world)
                al.alSource3i(((AlVoice *)v->slot)->src, AL_AUXILIARY_SEND_FILTER, (ALint)s_slot, 0, AL_FILTER_NULL);
        }
    } else if (!want && s_slot) {
        for (k = 0; k < s_voiceCount; k++)
            al.alSource3i(s_voices[k].src, AL_AUXILIARY_SEND_FILTER, AL_EFFECTSLOT_NULL, 0, AL_FILTER_NULL);
        al_reverbClose();
        printf("port: OpenAL: no reverb\n");
    }
}

/* The Esc menu changed the audio mode, HRTF, the speakers or the reverb. The device is reset with the
   attributes they now ask for (alcResetDeviceSOFT keeps the device, the context, the sources and
   what they play; without it, the device is reopened in place with them), then the voices follow:
   the placed gain for the output the device gave, placed voices made straight in faithful mode. */
static void al_reconfigure(void)
{
    ALCint was[16];
    PortVoice *v;
    int ok;

    if (!s_dev)
        return;
    memcpy(was, s_attrs, sizeof(was));
    al_deviceAttrs(0);
    if (memcmp(was, s_attrs, sizeof(was))) {
        al_deviceAttrs(1);
        if (al.alcResetDeviceSOFT)
            ok = al.alcResetDeviceSOFT(s_dev, s_attrs);
        else if (al.alcReopenDeviceSOFT && !s_loopback)
            ok = al.alcReopenDeviceSOFT(s_dev, s_lost ? NULL : al_deviceName(), s_attrs);
        else
            ok = 0;
        if (!ok)
            printf("port: OpenAL: the device didn't take the new settings (at the next start)\n");
        if (!al_outputReport() && port_audioEnhanced && port_audioHrtf > 0 && port_audioSpeakers <= 2)
            printf("port: OpenAL: no HRTF (the device or OpenAL Soft refused it)\n");
    }
    for (v = port_sndVoices; v; v = v->next) {
        if (v->spatial && !port_audioEnhanced)
            al_voiceStraighten(v);
        if (v->slot)
            al_voiceParams((AlVoice *)v->slot, v);
    }
    al_reverbSet();
    if (s_heardEnhanced != port_audioEnhanced)
        printf("port: sound through OpenAL Soft, %s\n", port_audioEnhanced ? "enhanced" : "faithful");
    s_heardEnhanced = port_audioEnhanced;
}

static void al_close(void);

/* The resampler for every source, by name, as the order of OpenAL Soft's list isn't promised:
   the longest sinc it has, else (-1) its default. */
static int al_resamplerPick(void)
{
    static const char *const names[] = {"47th order Sinc", "23rd order Sinc"};
    int count, i, k;

    if (!al.alIsExtensionPresent("AL_SOFT_source_resampler"))
        return -1;
    al.alGetStringiSOFT = (LPALGETSTRINGISOFT)al.alGetProcAddress("alGetStringiSOFT");
    if (!al.alGetStringiSOFT)
        return -1;
    count = al.alGetInteger(AL_NUM_RESAMPLERS_SOFT);
    for (k = 0; k < 2; k++) {
        for (i = 0; i < count; i++) {
            const ALchar *name = al.alGetStringiSOFT(AL_RESAMPLER_NAME_SOFT, i);

            if (name && !strcmp(name, names[k]))
                return i;
        }
    }
    return -1;
}

static int al_open(void)
{
    ALCint *attrs = s_attrs;
    int a = 0, rate = 0, resampler, k;
    int surround = port_audioSpeakers > 2;
    const char *name;

    memset(&al, 0, sizeof(al));
    port_ResampleInit();
    if (!al_loadLibrary())
        goto fail;
    if (port_AudioRecording()) {
        /* --wav records the loopback in the layout --speakers asks for (auto: stereo) */
        static const ALCint layouts[9] = {ALC_STEREO_SOFT, 0, ALC_STEREO_SOFT, 0, ALC_QUAD_SOFT, 0, ALC_5POINT1_SOFT, 0,
                                          ALC_7POINT1_SOFT};
        int channels = port_audioSpeakers ? port_audioSpeakers : 2;

        if (!al.alcIsExtensionPresent(NULL, "ALC_SOFT_loopback")) {
            printf("port: OpenAL: no ALC_SOFT_loopback, which --wav needs\n");
            goto fail;
        }
        al.alcLoopbackOpenDeviceSOFT = (LPALCLOOPBACKOPENDEVICESOFT)al.alcGetProcAddress(NULL, "alcLoopbackOpenDeviceSOFT");
        al.alcRenderSamplesSOFT = (LPALCRENDERSAMPLESSOFT)al.alcGetProcAddress(NULL, "alcRenderSamplesSOFT");
        if (!al.alcLoopbackOpenDeviceSOFT || !al.alcRenderSamplesSOFT
            || !port_SdlOutputOpen(al_loopFill, &rate, channels))
            goto fail;
        s_loopback = 1;
        s_dev = al.alcLoopbackOpenDeviceSOFT(NULL);
        attrs[a++] = ALC_FORMAT_CHANNELS_SOFT;
        attrs[a++] = layouts[port_audioSpeakers];
        attrs[a++] = ALC_FORMAT_TYPE_SOFT;
        attrs[a++] = ALC_FLOAT_SOFT;
        attrs[a++] = ALC_FREQUENCY;
        attrs[a++] = rate;
    } else {
        const char *names[65];
        const char *pick;

        al_devices(names, 65, NULL);
        pick = port_AudioPickDevice(names, "OpenAL");
        s_devName[0] = 0;
        if (pick)
            SDL_strlcpy(s_devName, pick, sizeof(s_devName));
        s_dev = al.alcOpenDevice(al_deviceName());
        if (!s_dev && pick)
            s_dev = al.alcOpenDevice(NULL);
    }
    if (!s_dev) {
        printf("port: OpenAL: no device opened\n");
        goto fail;
    }
    s_attrBase = a;
    al_deviceAttrs(1);
    s_listenerGain = -1.0f;  /* a new context: al_poll sets it */
    s_ctx = al.alcCreateContext(s_dev, attrs);
    if (!s_ctx || !al.alcMakeContextCurrent(s_ctx)) {
        printf("port: OpenAL: no context\n");
        goto fail;
    }
    if (!al.alIsExtensionPresent("AL_SOFT_callback_buffer") || !al.alIsExtensionPresent("AL_SOFT_direct_channels")) {
        printf("port: OpenAL: %s lacks AL_SOFT_callback_buffer or AL_SOFT_direct_channels\n",
               (const char *)al.alGetString(AL_RENDERER));
        goto fail;
    }
    al.alBufferCallbackSOFT = (LPALBUFFERCALLBACKSOFT)al.alGetProcAddress("alBufferCallbackSOFT");
    if (!al.alBufferCallbackSOFT)
        goto fail;
    /* stereo straight to the outputs; on more speakers, to the front pair */
    s_directChannels = al.alIsExtensionPresent("AL_SOFT_direct_channels_remix") ? AL_REMIX_UNMATCHED_SOFT : AL_TRUE;
    s_disconnectExt = al.alcIsExtensionPresent(s_dev, "ALC_EXT_disconnect");
    if (al.alcIsExtensionPresent(s_dev, "ALC_SOFT_reopen_device"))
        al.alcReopenDeviceSOFT = (LPALCREOPENDEVICESOFT)al.alcGetProcAddress(s_dev, "alcReopenDeviceSOFT");
    if (al.alcIsExtensionPresent(s_dev, "ALC_SOFT_HRTF"))
        al.alcResetDeviceSOFT = (LPALCRESETDEVICESOFT)al.alcGetProcAddress(s_dev, "alcResetDeviceSOFT");
    al.alDistanceModel(AL_NONE);

    if (!al.alIsExtensionPresent("AL_EXT_FLOAT32")) {
        printf("port: OpenAL: %s lacks AL_EXT_FLOAT32\n", (const char *)al.alGetString(AL_RENDERER));
        goto fail;
    }
    resampler = al_resamplerPick();
    s_mutex = SDL_CreateMutex();
    if (!s_mutex)
        goto fail;
    al.alGetError();
    for (k = 0; k < AL_VOICES; k++) {
        AlVoice *v = &s_voices[k];

        memset(v, 0, sizeof(*v));
        al.alGenSources(1, &v->src);
        if (al.alGetError() != AL_NO_ERROR)
            break;
        al.alGenBuffers(1, &v->buf);
        if (al.alGetError() != AL_NO_ERROR) {
            al.alDeleteSources(1, &v->src);
            break;
        }
        al.alSourcei(v->src, AL_SOURCE_RELATIVE, AL_TRUE);
        al.alSource3f(v->src, AL_POSITION, 0.0f, 0.0f, 0.0f);
        al.alSourcei(v->src, AL_LOOPING, AL_FALSE);
        al.alSourcei(v->src, AL_DIRECT_CHANNELS_SOFT, s_directChannels);
        if (resampler >= 0)
            al.alSourcei(v->src, AL_SOURCE_RESAMPLER_SOFT, resampler);
        s_voiceCount++;
    }
    if (s_voiceCount < 17) {
        printf("port: OpenAL: only %d sources\n", s_voiceCount);
        goto fail;
    }
    al_reverbOpen();
    name = NULL;
    if (!s_loopback && al.alcIsExtensionPresent(NULL, "ALC_ENUMERATE_ALL_EXT"))
        name = al.alcGetString(s_dev, ALC_ALL_DEVICES_SPECIFIER);
    if (!name)
        name = al.alcGetString(s_dev, ALC_DEVICE_SPECIFIER);
    printf("port: OpenAL: %s %s, %s%s, %d sources\n", (const char *)al.alGetString(AL_RENDERER),
           (const char *)al.alGetString(AL_VERSION), name ? name : "?", s_loopback ? " (loopback, --wav)" : "",
           s_voiceCount);
    printf("port: OpenAL: resampler %s\n",
           resampler >= 0 ? al.alGetStringiSOFT(AL_RESAMPLER_NAME_SOFT, resampler) : "OpenAL's default");
    if (!al_outputReport() && port_audioEnhanced && port_audioHrtf > 0 && !surround)
        printf("port: OpenAL: no HRTF (the device or OpenAL Soft refused it)\n");
    if (s_loopback) {
        s_rendering = 1;
        port_SdlOutputStart();
    }
    s_lastCheck = GetTickCount();
    s_lost = 0;
    s_heardEnhanced = port_audioEnhanced;
    return 1;

fail:
    al_close();
    return 0;
}

static void al_close(void)
{
    PortSndBuffer *b;
    int k;

    if (s_loopback)
        port_SdlOutputClose();  /* no more rendering */
    s_rendering = 0;
    for (k = 0; k < s_voiceCount; k++) {
        al.alSourceStop(s_voices[k].src);
        al.alSourcei(s_voices[k].src, AL_BUFFER, 0);
        al.alDeleteSources(1, &s_voices[k].src);
        al.alDeleteBuffers(1, &s_voices[k].buf);
        s_voices[k].owner = NULL;
        s_voices[k].sv = NULL;
        s_voices[k].held = 0;
        s_voices[k].spatial = 0;
    }
    s_voiceCount = 0;
    al_reverbClose();
    for (b = port_sndBuffers; b; b = b->next)
        b->voice = NULL;
    if (s_ctx) {
        al.alcMakeContextCurrent(NULL);
        al.alcDestroyContext(s_ctx);
        s_ctx = NULL;
    }
    if (s_dev) {
        al.alcCloseDevice(s_dev);
        s_dev = NULL;
    }
    s_loopback = 0;
    if (s_mutex) {
        SDL_DestroyMutex(s_mutex);
        s_mutex = NULL;
    }
    if (s_lib) {
        FreeLibrary(s_lib);
        s_lib = NULL;
    }
}

static void al_listDevices(void)
{
    const char *names[65];
    const char *def;
    int i;

    memset(&al, 0, sizeof(al));
    if (!al_loadLibrary()) {
        if (s_lib)
            FreeLibrary(s_lib);
        s_lib = NULL;
        return;
    }
    al_devices(names, 65, &def);
    printf("OpenAL (%s) output devices:\n", port_audioLib ? port_audioLib : "OpenAL32.dll");
    for (i = 0; names[i]; i++)
        printf("  %s%s\n", names[i], def && !strcmp(names[i], def) ? "  (default)" : "");
    FreeLibrary(s_lib);
    s_lib = NULL;
}

static int al_deviceList(const char **names, int max)
{
    int n;

    al_devices(names, max, NULL);
    for (n = 0; names[n]; n++)
        ;
    return n;
}

const PortAudioBackend port_audioOpenAL = {
    "OpenAL Soft",
    al_open, al_close, al_lock, al_unlock,
    al_play, al_stop, al_changed, al_stop,
    al_sampleLoad, al_sampleFree, al_voicePlay, al_voiceStop, al_voiceChanged, al_voiceDone,
    al_voicePlace,
    al_room,
    al_poll, al_listDevices,
    al_reconfigure,
    al_deviceList,
};
