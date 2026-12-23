/* harmonics.c - the harmonic enhancer (harmonics.h): an octave above a low-rate sound's edge.
 *
 * A sound at r Hz has nothing above its edge, e = r / 2. With the sound at a rate R of 44.1 kHz or
 * more, its top octave (e / 2 to e, two high-pass stages at e / 2) is rectified: the absolute value
 * of a band puts each tone at twice its frequency, so the top octave's tones land between e and
 * 2e, with what it also makes below e (the differences between them, and DC). A fourth-order
 * Butterworth high-pass at e keeps the octave above the edge, and a low-pass at 2e (or 0.45 R if
 * that is lower) tames what lies further up. That is added to the sound, which is otherwise
 * unchanged: nothing below the edge is touched. A rectified band is as loud as the band, so the
 * octave made follows the sound's level and its brightness: a sine in the top octave makes its
 * second harmonic at 0.42 times its own amplitude before the gain (4 / 3pi), -7.5 dB.
 *
 * The levels (the gain on what is made): low 0.5 (the second harmonic about 14 dB under the tone
 * that makes it), medium 1.0 (about 8 dB), high 1.8 (about 3 dB).
 */

#include <math.h>
#include <string.h>

#include "harmonics.h"

int port_audioHarmonics;

static const float s_gains[4] = { 0.0f, 0.5f, 1.0f, 1.8f };

#define HARM_RATE 44100

int port_AudioHarmonics(const char *name)
{
    static const char *const names[4] = { "off", "low", "medium", "high" };
    int k;

    for (k = 0; k < 4; k++) {
        if (!strcmp(name, names[k])) {
            port_audioHarmonics = k;
            return 1;
        }
    }
    return 0;
}

int port_HarmonicsUp(int rate)
{
    int up;

    if (!port_audioHarmonics || rate <= 0 || rate >= HARM_RATE)
        return 0;
    up = (HARM_RATE + rate - 1) / rate;
    return up > 8 ? 0 : up;  /* below 5.5 kHz: not a sound the game has */
}

/* RBJ's high- or low-pass at f Hz, quality q, at rate */
static void biquad(PortBiquad *b, int high, double f, double q, double rate)
{
    const double pi = 3.14159265358979323846;
    double w = 2.0 * pi * f / rate, c = cos(w), alpha = sin(w) / (2.0 * q), a0 = 1.0 + alpha;
    double edge = high ? (1.0 + c) / 2.0 : (1.0 - c) / 2.0;

    b->b0 = (float)(edge / a0);
    b->b1 = (float)((high ? -2.0 : 2.0) * edge / a0);
    b->b2 = (float)(edge / a0);
    b->a1 = (float)(-2.0 * c / a0);
    b->a2 = (float)((1.0 - alpha) / a0);
}

void port_HarmonicsSetup(PortHarmonics *h, double srcRate, double runRate, int level)
{
    double edge = srcRate / 2.0, top;

    if (h->srcRate == srcRate && h->runRate == runRate && h->level == level)
        return;
    h->srcRate = srcRate;
    h->runRate = runRate;
    h->level = level;
    h->gain = 0.0f;
    if (level <= 0 || level > 3 || !(srcRate > 0.0) || edge > 0.4 * runRate)
        return;  /* no room above the edge */
    top = 2.0 * edge < 0.45 * runRate ? 2.0 * edge : 0.45 * runRate;
    /* fourth-order Butterworth: two stages at Q 0.5412 and 1.3066 */
    biquad(&h->f[0], 1, edge / 2.0, 0.5412, runRate);
    biquad(&h->f[1], 1, edge / 2.0, 1.3066, runRate);
    biquad(&h->f[2], 1, edge, 0.5412, runRate);
    biquad(&h->f[3], 1, edge, 1.3066, runRate);
    biquad(&h->f[4], 0, top, 0.7071, runRate);
    h->gain = s_gains[level];
}

void port_HarmonicsReset(PortHarmonics *h)
{
    memset(h->z, 0, sizeof(h->z));
}

/* one stage, transposed direct form II */
static inline float stage(const PortBiquad *b, float *z, float x)
{
    float y = b->b0 * x + z[0];

    z[0] = b->b1 * x - b->a1 * y + z[1];
    z[1] = b->b2 * x - b->a2 * y;
    return y;
}

void port_HarmonicsRun(PortHarmonics *h, const float *in, float *out, int frames, int channels)
{
    int c, n, k;

    if (h->gain == 0.0f) {
        if (out && out != in)
            memmove(out, in, (size_t)frames * channels * sizeof(float));
        return;
    }
    if (channels > PORT_HARM_CHANNELS)
        channels = PORT_HARM_CHANNELS;
    for (c = 0; c < channels; c++) {
        float (*z)[2] = h->z[c];

        for (n = 0; n < frames; n++) {
            float x = in[n * channels + c];
            float band = stage(&h->f[1], z[1], stage(&h->f[0], z[0], x));
            float made = stage(&h->f[4], z[4], stage(&h->f[3], z[3], stage(&h->f[2], z[2], fabsf(band))));

            if (out)
                out[n * channels + c] = x + h->gain * made;
        }
        /* no denormals left in the state when a sound goes quiet */
        for (k = 0; k < PORT_HARM_STAGES; k++) {
            if (fabsf(z[k][0]) < 1e-20f)
                z[k][0] = 0.0f;
            if (fabsf(z[k][1]) < 1e-20f)
                z[k][1] = 0.0f;
        }
    }
}

void port_HarmonicsSample(float *x, unsigned int frames, int loop, double srcRate, double runRate,
                          int level)
{
    PortHarmonics h;

    memset(&h, 0, sizeof(h));
    port_HarmonicsSetup(&h, srcRate, runRate, level);
    if (h.gain == 0.0f || !frames)
        return;
    if (loop)
        port_HarmonicsRun(&h, x, NULL, (int)frames, 1);  /* round once: the state its end leaves */
    port_HarmonicsRun(&h, x, x, (int)frames, 1);
}
