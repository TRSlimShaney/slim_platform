/* dsound_sdl.c - the part of DirectSound music.c uses, over the audio output.
 *
 * src/music.c (the streamed music) is compiled as written (its PORT hooks only change the buffer's
 * format and where a second comes from, for MAT3's music: platform/port_music.h): it plays a looping 2-second buffer
 * through DirectSound's COM interfaces, writing one half while the other plays, and this file gives
 * it those interfaces. (The samples no longer come here: port_hydro/glue/sound_port.c, the port's
 * sound layer in place of sound.c, plays them through port_sound.h. It still creates music's buffer,
 * in sound_CreateBuffer, on the IDirectSound port_SndDirectSound hands it.)
 *
 * What is implemented is DirectSound's documented behaviour for what music.c and sound_CreateBuffer
 * call, and a little more:
 *   IDirectSound        CreateSoundBuffer (the primary buffer, and mono or stereo 8- or 16-bit PCM
 *                       buffers), DuplicateSoundBuffer (shares the data), SetCooperativeLevel
 *   IDirectSoundBuffer  Lock/Unlock (straight into the buffer's memory, wrapping at its end),
 *                       Play (once or looping), Stop, GetStatus, Get/SetCurrentPosition,
 *                       SetVolume, SetFrequency, SetPan, SetFormat and Play on the primary
 *                       (accepted, no effect), Restore (a buffer is never lost)
 * A control the buffer wasn't created with fails with DSERR_CONTROLUNAVAIL, as in DirectSound. 3D
 * buffers are not implemented (QueryInterface for IDirectSound3DBuffer fails).
 *
 * The output (audio_front.c) plays each buffer as a stream that reads its memory at its play
 * cursor (port_audio.h: the backend's play/stop/changed/remove).
 *
 * Threads: music.c's worker thread calls these methods. State the backend reads (the buffer list,
 * playing, position, volume, frequency) changes only under the backend's lock. Lock hands out the
 * buffer's memory directly, as DirectSound does; the game writes only the half the mixer isn't
 * reading.
 */

#include <windows.h>
#include <mmsystem.h>
#include <dsound.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "port_sdl.h"
#include "port_audio.h"

typedef struct PortSound {
    IDirectSoundVtbl *lpVtbl;        /* first: the object is an IDirectSound */
    LONG refs;
} PortSound;

/* The interface IDs it answers to (sound.c defines IID_IDirectSound3DBuffer itself, as the exe
   does, so dxguid isn't linked). */
static const GUID s_iidUnknown = { 0x00000000, 0x0000, 0x0000, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID s_iidSound = { 0x279AFA83, 0x4981, 0x11CE, { 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 } };
static const GUID s_iidBuffer = { 0x279AFA85, 0x4981, 0x11CE, { 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 } };

static IDirectSoundBufferVtbl s_bufferVtbl;
static IDirectSoundVtbl s_soundVtbl;
PortSndBuffer *port_sndBuffers;      /* every non-primary buffer */
static PortSound *s_sound;           /* the one IDirectSound */
static char s_dsoundModule;          /* its address is the "dsound.dll" handle */
#define s_backend port_audioBackend

/* The switch lock first, so port_AudioSwitch can't change the backend under music.c's thread,
   then the backend's. The backend's calls (play, stop, changed, remove) are made outside the
   backend's lock, as audio_al.c needs, but inside the switch lock. */
static void snd_lock(void)
{
    port_AudioSwitchLock();
    if (s_backend)
        s_backend->lock();
}

static void snd_unlock(void)
{
    if (s_backend)
        s_backend->unlock();
    port_AudioSwitchUnlock();
}

/* DirectSound's attenuation: hundredths of a decibel to an amplitude factor. */
static float snd_dbToGain(LONG hundredths)
{
    if (hundredths <= DSBVOLUME_MIN)
        return 0.0f;
    if (hundredths >= 0)
        return 1.0f;
    return (float)pow(10.0, hundredths / 2000.0);
}

/* Pan attenuates the far side only: centre is full volume on both. */
static void snd_updateGains(PortSndBuffer *b)
{
    b->gain = snd_dbToGain(b->volume);
    b->panL = b->pan > 0 ? snd_dbToGain(-b->pan) : 1.0f;
    b->panR = b->pan < 0 ? snd_dbToGain(b->pan) : 1.0f;
}

static void snd_changed(PortSndBuffer *b)
{
    port_AudioSwitchLock();
    if (s_backend && b->data)
        s_backend->changed(b);
    port_AudioSwitchUnlock();
}

/* ---- IDirectSoundBuffer ---- */

#define BUF(This) ((PortSndBuffer *)(This))

static HRESULT STDMETHODCALLTYPE buf_QueryInterface(IDirectSoundBuffer *This, REFIID riid, void **out)
{
    if (IsEqualGUID(riid, &s_iidUnknown) || IsEqualGUID(riid, &s_iidBuffer)) {
        BUF(This)->refs++;
        *out = This;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE buf_AddRef(IDirectSoundBuffer *This)
{
    return ++BUF(This)->refs;
}

static ULONG STDMETHODCALLTYPE buf_Release(IDirectSoundBuffer *This)
{
    PortSndBuffer *b = BUF(This);

    if (--b->refs > 0)
        return b->refs;
    if (b->data) {
        port_AudioSwitchLock();
        if (s_backend)
            s_backend->remove(b);
        snd_lock();
        if (b->prev)
            b->prev->next = b->next;
        else
            port_sndBuffers = b->next;
        if (b->next)
            b->next->prev = b->prev;
        snd_unlock();
        port_AudioSwitchUnlock();
        if (--b->data->refs == 0)
            SDL_free(b->data);
    }
    SDL_free(b);
    return 0;
}

static HRESULT STDMETHODCALLTYPE buf_GetCaps(IDirectSoundBuffer *This, LPDSBCAPS caps)
{
    PortSndBuffer *b = BUF(This);

    if (!caps || caps->dwSize < sizeof(DSBCAPS))
        return DSERR_INVALIDPARAM;
    caps->dwFlags = b->flags;
    caps->dwBufferBytes = b->data ? b->data->size : 0;
    caps->dwUnlockTransferRate = 0;
    caps->dwPlayCpuOverhead = 0;
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_GetCurrentPosition(IDirectSoundBuffer *This, LPDWORD play, LPDWORD write)
{
    PortSndBuffer *b = BUF(This);
    DWORD p = 0;

    if (b->data) {
        snd_lock();
        p = (DWORD)b->pos * b->block;
        snd_unlock();
    }
    if (play)
        *play = p;
    if (write)
        *write = b->data ? (p + b->block * (b->freq / 100 + 1)) % b->data->size : 0;  /* ~10 ms ahead */
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_GetFormat(IDirectSoundBuffer *This, LPWAVEFORMATEX wfx, DWORD size, LPDWORD written)
{
    PortSndBuffer *b = BUF(This);
    WAVEFORMATEX f;

    memset(&f, 0, sizeof(f));
    f.wFormatTag = WAVE_FORMAT_PCM;
    f.nChannels = (WORD)b->channels;
    f.nSamplesPerSec = b->rate;
    f.wBitsPerSample = (WORD)b->bits;
    f.nBlockAlign = (WORD)b->block;
    f.nAvgBytesPerSec = b->rate * b->block;
    if (wfx)
        memcpy(wfx, &f, size < sizeof(f) ? size : sizeof(f));
    if (written)
        *written = sizeof(f);
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_GetVolume(IDirectSoundBuffer *This, LPLONG volume)
{
    if (!(BUF(This)->flags & DSBCAPS_CTRLVOLUME))
        return DSERR_CONTROLUNAVAIL;
    *volume = BUF(This)->volume;
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_GetPan(IDirectSoundBuffer *This, LPLONG pan)
{
    if (!(BUF(This)->flags & DSBCAPS_CTRLPAN))
        return DSERR_CONTROLUNAVAIL;
    *pan = BUF(This)->pan;
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_GetFrequency(IDirectSoundBuffer *This, LPDWORD freq)
{
    if (!(BUF(This)->flags & DSBCAPS_CTRLFREQUENCY))
        return DSERR_CONTROLUNAVAIL;
    *freq = BUF(This)->freq;
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_GetStatus(IDirectSoundBuffer *This, LPDWORD status)
{
    PortSndBuffer *b = BUF(This);
    DWORD s = 0;

    if (!status)
        return DSERR_INVALIDPARAM;
    snd_lock();
    if (b->playing)
        s = DSBSTATUS_PLAYING | (b->looping ? DSBSTATUS_LOOPING : 0);
    snd_unlock();
    *status = s;
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_Initialize(IDirectSoundBuffer *This, LPDIRECTSOUND ds, LPCDSBUFFERDESC desc)
{
    (void)This; (void)ds; (void)desc;
    return DSERR_ALREADYINITIALIZED;
}

static HRESULT STDMETHODCALLTYPE buf_Lock(IDirectSoundBuffer *This, DWORD offset, DWORD bytes, LPVOID *p1, LPDWORD n1,
                                          LPVOID *p2, LPDWORD n2, DWORD flags)
{
    PortSndBuffer *b = BUF(This);
    DWORD size;

    if (!b->data)
        return DSERR_INVALIDCALL;  /* the primary buffer, which the game never writes */
    size = b->data->size;
    if (flags & DSBLOCK_FROMWRITECURSOR)
        buf_GetCurrentPosition(This, NULL, &offset);
    if (flags & DSBLOCK_ENTIREBUFFER)
        bytes = size;
    if (!p1 || !n1 || offset >= size || bytes > size || bytes == 0)
        return DSERR_INVALIDPARAM;
    *p1 = b->data->bytes + offset;
    if (offset + bytes <= size) {
        *n1 = bytes;
        if (p2)
            *p2 = NULL;
        if (n2)
            *n2 = 0;
    } else {
        *n1 = size - offset;
        if (!p2 || !n2)
            return DSERR_INVALIDPARAM;
        *p2 = b->data->bytes;
        *n2 = bytes - *n1;
    }
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_Play(IDirectSoundBuffer *This, DWORD r1, DWORD r2, DWORD flags)
{
    PortSndBuffer *b = BUF(This);

    (void)r1; (void)r2;
    if (!b->data)
        return DS_OK;  /* the primary buffer: mixing runs anyway */
    port_AudioSwitchLock();
    snd_lock();
    b->playing = 1;
    b->looping = (flags & DSBPLAY_LOOPING) != 0;
    snd_unlock();
    if (s_backend)
        s_backend->play(b);
    port_AudioSwitchUnlock();
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_SetCurrentPosition(IDirectSoundBuffer *This, DWORD pos)
{
    PortSndBuffer *b = BUF(This);

    if (!b->data)
        return DSERR_INVALIDCALL;
    if (pos >= b->data->size)
        return DSERR_INVALIDPARAM;
    snd_lock();
    b->pos = (double)(pos / b->block);
    b->histValid = 0;
    snd_unlock();
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_SetFormat(IDirectSoundBuffer *This, LPCWAVEFORMATEX wfx)
{
    (void)wfx;
    /* only the primary buffer's format can be set; the mixer keeps the device's */
    return BUF(This)->data ? DSERR_INVALIDCALL : DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_SetVolume(IDirectSoundBuffer *This, LONG volume)
{
    PortSndBuffer *b = BUF(This);

    if (!(b->flags & DSBCAPS_CTRLVOLUME))
        return DSERR_CONTROLUNAVAIL;
    if (volume < DSBVOLUME_MIN || volume > DSBVOLUME_MAX)
        return DSERR_INVALIDPARAM;
    snd_lock();
    b->volume = volume;
    snd_updateGains(b);
    snd_unlock();
    snd_changed(b);
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_SetPan(IDirectSoundBuffer *This, LONG pan)
{
    PortSndBuffer *b = BUF(This);

    if (!(b->flags & DSBCAPS_CTRLPAN))
        return DSERR_CONTROLUNAVAIL;
    if (pan < DSBPAN_LEFT || pan > DSBPAN_RIGHT)
        return DSERR_INVALIDPARAM;
    snd_lock();
    b->pan = pan;
    snd_updateGains(b);
    snd_unlock();
    snd_changed(b);
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_SetFrequency(IDirectSoundBuffer *This, DWORD freq)
{
    PortSndBuffer *b = BUF(This);

    if (!(b->flags & DSBCAPS_CTRLFREQUENCY))
        return DSERR_CONTROLUNAVAIL;
    if (freq == DSBFREQUENCY_ORIGINAL)
        freq = b->rate;
    else if (freq < DSBFREQUENCY_MIN || freq > DSBFREQUENCY_MAX)
        return DSERR_INVALIDPARAM;
    snd_lock();
    b->freq = freq;
    snd_unlock();
    snd_changed(b);
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_Stop(IDirectSoundBuffer *This)
{
    PortSndBuffer *b = BUF(This);

    if (!b->data)
        return DS_OK;
    port_AudioSwitchLock();
    snd_lock();
    b->playing = 0;
    snd_unlock();
    if (s_backend)
        s_backend->stop(b);
    port_AudioSwitchUnlock();
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_Unlock(IDirectSoundBuffer *This, LPVOID p1, DWORD n1, LPVOID p2, DWORD n2)
{
    (void)This; (void)p1; (void)n1; (void)p2; (void)n2;
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE buf_Restore(IDirectSoundBuffer *This)
{
    (void)This;
    return DS_OK;
}

static IDirectSoundBufferVtbl s_bufferVtbl = {
    buf_QueryInterface, buf_AddRef, buf_Release,
    buf_GetCaps, buf_GetCurrentPosition, buf_GetFormat, buf_GetVolume, buf_GetPan,
    buf_GetFrequency, buf_GetStatus, buf_Initialize, buf_Lock, buf_Play, buf_SetCurrentPosition,
    buf_SetFormat, buf_SetVolume, buf_SetPan, buf_SetFrequency, buf_Stop, buf_Unlock, buf_Restore,
};

static PortSndBuffer *snd_newBuffer(DWORD flags)
{
    PortSndBuffer *b = SDL_calloc(1, sizeof(*b));

    if (!b)
        return NULL;
    b->lpVtbl = &s_bufferVtbl;
    b->refs = 1;
    b->flags = flags;
    return b;
}

static void snd_addBuffer(PortSndBuffer *b)
{
    snd_lock();
    b->next = port_sndBuffers;
    if (port_sndBuffers)
        port_sndBuffers->prev = b;
    port_sndBuffers = b;
    snd_unlock();
}

/* ---- IDirectSound ---- */

static HRESULT STDMETHODCALLTYPE ds_QueryInterface(IDirectSound *This, REFIID riid, void **out)
{
    if (IsEqualGUID(riid, &s_iidUnknown) || IsEqualGUID(riid, &s_iidSound)) {
        ((PortSound *)This)->refs++;
        *out = This;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE ds_AddRef(IDirectSound *This)
{
    return ++((PortSound *)This)->refs;
}

/* Buffers the game still holds stay valid. The output is closed separately (port_SndClose). */
static ULONG STDMETHODCALLTYPE ds_Release(IDirectSound *This)
{
    PortSound *ds = (PortSound *)This;

    if (--ds->refs > 0)
        return ds->refs;
    SDL_free(ds);
    s_sound = NULL;
    return 0;
}

static HRESULT STDMETHODCALLTYPE ds_CreateSoundBuffer(IDirectSound *This, LPCDSBUFFERDESC desc, LPLPDIRECTSOUNDBUFFER out,
                                                      IUnknown *outer)
{
    const WAVEFORMATEX *wfx;
    PortSndBuffer *b;
    DWORD size;

    (void)This;
    if (!out)
        return DSERR_INVALIDPARAM;
    *out = NULL;
    if (outer)
        return DSERR_NOAGGREGATION;
    /* DirectX 7's DSBUFFERDESC or DirectX 5's, which lacks guid3DAlgorithm */
    if (!desc || (desc->dwSize != sizeof(DSBUFFERDESC) && desc->dwSize != 0x14))
        return DSERR_INVALIDPARAM;
    if (desc->dwFlags & DSBCAPS_PRIMARYBUFFER) {
        b = snd_newBuffer(desc->dwFlags);
        if (!b)
            return DSERR_OUTOFMEMORY;
        b->bits = 16;
        b->channels = 2;
        b->rate = 22050;
        b->block = 4;
        b->freq = b->rate;
        snd_updateGains(b);
        *out = (LPDIRECTSOUNDBUFFER)b;
        return DS_OK;
    }
    wfx = desc->lpwfxFormat;
    size = desc->dwBufferBytes;
    if (!wfx || wfx->wFormatTag != WAVE_FORMAT_PCM || (wfx->nChannels != 1 && wfx->nChannels != 2) ||
        (wfx->wBitsPerSample != 8 && wfx->wBitsPerSample != 16) ||
        wfx->nSamplesPerSec < DSBFREQUENCY_MIN || wfx->nSamplesPerSec > DSBFREQUENCY_MAX ||
        size < DSBSIZE_MIN || size > DSBSIZE_MAX)
        return DSERR_INVALIDPARAM;
    b = snd_newBuffer(desc->dwFlags);
    if (!b)
        return DSERR_OUTOFMEMORY;
    b->bits = wfx->wBitsPerSample;
    b->channels = wfx->nChannels;
    b->rate = wfx->nSamplesPerSec;
    b->block = (DWORD)(b->bits >> 3) * b->channels;
    size -= size % b->block;
    b->frames = size / b->block;
    if (b->frames == 0) {
        SDL_free(b);
        return DSERR_INVALIDPARAM;
    }
    b->data = SDL_malloc(sizeof(PortSndData) + size);
    if (!b->data) {
        SDL_free(b);
        return DSERR_OUTOFMEMORY;
    }
    b->data->refs = 1;
    b->data->size = size;
    memset(b->data->bytes, b->bits == 8 ? 0x80 : 0, size);  /* silence */
    b->freq = b->rate;
    snd_updateGains(b);
    snd_addBuffer(b);
    *out = (LPDIRECTSOUNDBUFFER)b;
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE ds_GetCaps(IDirectSound *This, LPDSCAPS caps)
{
    (void)This; (void)caps;
    return DSERR_UNSUPPORTED;
}

/* A duplicate shares the original's memory and starts stopped at the start, with its settings. */
static HRESULT STDMETHODCALLTYPE ds_DuplicateSoundBuffer(IDirectSound *This, LPDIRECTSOUNDBUFFER original,
                                                         LPLPDIRECTSOUNDBUFFER out)
{
    PortSndBuffer *src = BUF(original);
    PortSndBuffer *b;

    (void)This;
    if (!out)
        return DSERR_INVALIDPARAM;
    *out = NULL;
    if (!src || !src->data)
        return DSERR_INVALIDCALL;
    b = snd_newBuffer(src->flags);
    if (!b)
        return DSERR_OUTOFMEMORY;
    b->data = src->data;
    b->data->refs++;
    b->bits = src->bits;
    b->channels = src->channels;
    b->rate = src->rate;
    b->block = src->block;
    b->frames = src->frames;
    snd_lock();
    b->freq = src->freq;
    b->volume = src->volume;
    b->pan = src->pan;
    snd_unlock();
    snd_updateGains(b);
    snd_addBuffer(b);
    *out = (LPDIRECTSOUNDBUFFER)b;
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE ds_SetCooperativeLevel(IDirectSound *This, HWND hwnd, DWORD level)
{
    (void)This; (void)hwnd; (void)level;
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE ds_Compact(IDirectSound *This)
{
    (void)This;
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE ds_GetSpeakerConfig(IDirectSound *This, LPDWORD config)
{
    (void)This;
    *config = DSSPEAKER_STEREO;
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE ds_SetSpeakerConfig(IDirectSound *This, DWORD config)
{
    (void)This; (void)config;
    return DS_OK;
}

static HRESULT STDMETHODCALLTYPE ds_Initialize(IDirectSound *This, LPCGUID guid)
{
    (void)This; (void)guid;
    return DSERR_ALREADYINITIALIZED;
}

static IDirectSoundVtbl s_soundVtbl = {
    ds_QueryInterface, ds_AddRef, ds_Release,
    ds_CreateSoundBuffer, ds_GetCaps, ds_DuplicateSoundBuffer, ds_SetCooperativeLevel, ds_Compact,
    ds_GetSpeakerConfig, ds_SetSpeakerConfig, ds_Initialize,
};

/* The one IDirectSound, on the output port_SndOpen opened (audio_front.c). */
void *port_DsCreate(void)
{
    if (!port_audioBackend)
        return NULL;
    if (s_sound) {
        s_sound->refs++;
        return s_sound;
    }
    s_sound = SDL_calloc(1, sizeof(*s_sound));
    if (!s_sound)
        return NULL;
    s_sound->lpVtbl = &s_soundVtbl;
    s_sound->refs = 1;
    return s_sound;
}

static HRESULT WINAPI port_DirectSoundCreate(GUID *guid, LPDIRECTSOUND *out, IUnknown *outer)
{
    (void)guid;
    if (!out)
        return DSERR_INVALIDPARAM;
    *out = NULL;
    if (outer)
        return DSERR_NOAGGREGATION;
    *out = (LPDIRECTSOUND)port_DsCreate();
    return *out ? DS_OK : DSERR_NODRIVER;
}

/* ---- LoadLibraryA / GetProcAddress / FreeLibrary in the game files (hydro.h): "dsound.dll" is
   this file (sound.c found DirectSoundCreate this way; nothing compiled asks for it now) ---- */

void *__stdcall port_LoadLibraryA(const char *name)
{
    if (name && SDL_strcasecmp(name, "dsound.dll") == 0)
        return &s_dsoundModule;
    return LoadLibraryA(name);
}

void *__stdcall port_GetProcAddress(void *module, const char *name)
{
    if (module == &s_dsoundModule)
        return strcmp(name, "DirectSoundCreate") == 0 ? (void *)port_DirectSoundCreate : NULL;
    return (void *)GetProcAddress((HMODULE)module, name);
}

int __stdcall port_FreeLibrary(void *module)
{
    if (module == &s_dsoundModule)
        return 1;
    return FreeLibrary((HMODULE)module);
}
