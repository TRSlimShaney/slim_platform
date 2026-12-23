/* resample.c - windowed-sinc resampling, for the SDL mixer and for audio_al.c's doubling.
 *
 * The kernel is a Kaiser-windowed sinc of 64 taps with its cutoff at the source's Nyquist, kept at
 * 256 phases and interpolated between them. An 11,025 Hz source stays flat to about 5 kHz and its
 * images above 5.9 kHz are some 60 dB down. A position on a frame gives that frame exactly, so a
 * source at the output's rate passes unchanged. Above the output's rate (a raised pitch) the kernel
 * is stretched by the step, up to RS_STRETCH, so what wouldn't fit is filtered out and doesn't alias.
 *
 * A sinc reads RS_HALF frames either side of the cursor. For a sample those are in its PCM (or
 * silence, beyond a one-shot's ends). For music's buffer the ones behind can't be read back:
 * music.c writes the next second over the half the cursor has just left. So the buffer keeps the
 * frames it has played (PortSndBuffer.hist). The ones ahead are in the half already written.
 */

#include <math.h>
#include <string.h>
#include <xmmintrin.h>

#include "resample.h"

#define RS_HALF 32
#define RS_PHASES 256
#define RS_STRETCH 4
#define RS_BETA 6.0
#define RS_REACH (RS_HALF * RS_STRETCH)  /* frames read either side of the cursor, at most */
#define RS_SPAN 2048                     /* source frames laid out at a time */

typedef char rs_historyFits[PORT_AUDIO_HISTORY == RS_REACH ? 1 : -1];

static float s_row[RS_PHASES + 1][2 * RS_HALF];  /* by phase, for a step of 1 or less */
static float s_kernel[RS_HALF * RS_PHASES + 2];  /* by distance, for stretching */

static double rs_bessel0(double x)
{
    double sum = 1.0, term = 1.0;
    int k;

    for (k = 1; term > sum * 1e-12; k++) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

void port_ResampleInit(void)
{
    const double pi = 3.14159265358979323846;
    double norm = rs_bessel0(RS_BETA);
    int n, p, k;

    if (s_kernel[0] != 0.0f)
        return;
    for (n = 1; n < RS_HALF * RS_PHASES; n++) {
        double x = (double)n / RS_PHASES, r = x / RS_HALF;

        if (n % RS_PHASES)  /* exactly 0 on the other frames */
            s_kernel[n] = (float)(sin(pi * x) / (pi * x) * rs_bessel0(RS_BETA * sqrt(1.0 - r * r)) / norm);
    }
    s_kernel[0] = 1.0f;
    for (p = 0; p <= RS_PHASES; p++) {
        float sum = 0.0f;

        for (k = 0; k < 2 * RS_HALF; k++) {
            n = (k - RS_HALF + 1) * RS_PHASES - p;
            s_row[p][k] = s_kernel[n < 0 ? -n : n];
            sum += s_row[p][k];
        }
        for (k = 0; k < 2 * RS_HALF; k++)
            s_row[p][k] /= sum;  /* unity gain at DC in every phase */
    }
}

static float rs_sum(__m128 v)
{
    v = _mm_add_ps(v, _mm_movehl_ps(v, v));
    v = _mm_add_ss(v, _mm_shuffle_ps(v, v, 1));
    return _mm_cvtss_f32(v);
}

/* A step of 1 or less: the two rows either side of the phase, interpolated. r may be NULL. */
static void rs_up(const float *l, const float *r, double frac, float *outL, float *outR)
{
    double at = frac * RS_PHASES;
    int p = (int)at, k;
    const float *a = s_row[p], *b = s_row[p + 1];
    __m128 f = _mm_set1_ps((float)(at - p));
    __m128 sl = _mm_setzero_ps(), sr = _mm_setzero_ps();

    for (k = 0; k < 2 * RS_HALF; k += 4) {
        __m128 wa = _mm_loadu_ps(a + k);
        __m128 w = _mm_add_ps(wa, _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(b + k), wa), f));

        sl = _mm_add_ps(sl, _mm_mul_ps(w, _mm_loadu_ps(l + k)));
        if (r)
            sr = _mm_add_ps(sr, _mm_mul_ps(w, _mm_loadu_ps(r + k)));
    }
    *outL = rs_sum(sl);
    if (r)
        *outR = rs_sum(sr);
}

/* A step over 1: the kernel stretched by it. l and r point at the cursor's frame. */
static void rs_down(const float *l, const float *r, double frac, float stretch, float *outL, float *outR)
{
    float scale = RS_PHASES / stretch, sum = 0.0f, sl = 0.0f, sr = 0.0f;
    float offset = (float)frac;
    int reach = (int)(RS_HALF * stretch), k;

    for (k = 1 - reach; k <= reach; k++) {
        float at = fabsf((float)k - offset) * scale, w;
        int n = (int)at;

        if (n >= RS_HALF * RS_PHASES)
            continue;
        w = s_kernel[n] + (s_kernel[n + 1] - s_kernel[n]) * (at - n);
        sum += w;
        sl += w * l[k];
        if (r)
            sr += w * r[k];
    }
    *outL = sl / sum;
    if (r)
        *outR = sr / sum;
}

/* count frames from l and r, whose frame RS_REACH is the cursor's; frac is how far past it. */
static void rs_run(const float *l, const float *r, double frac, double step, float *out, int count)
{
    float stretch = step < RS_STRETCH ? (float)step : (float)RS_STRETCH;
    int channels = r ? 2 : 1, n;

    for (n = 0; n < count; n++, out += channels) {
        double at = frac + n * step;
        int i = (int)at, c = RS_REACH + i;

        if (step <= 1.0)
            rs_up(l + c - RS_HALF + 1, r ? r + c - RS_HALF + 1 : NULL, at - i, out, out + 1);
        else
            rs_down(l + c, r ? r + c : NULL, at - i, stretch, out, out + 1);
    }
}

/* How many frames to make in one go: no more than fit RS_SPAN, or than are left of a one-shot. */
static int rs_chunk(double pos, double step, unsigned int frames, int loop, int count)
{
    double room = (RS_SPAN - 2 * RS_REACH - 2) / step;

    if (!loop) {
        double left = ceil((frames - pos) / step);

        if (left < room)
            room = left;
    }
    return room >= count ? count : room < 1.0 ? 1 : (int)room;
}

/* port_ResampleSample's, from s16 or f32 (the other NULL) */
static int rs_sample(const short *s16, const float *f32, unsigned int frames, int loop, int *wrapped,
                     double *pos, double step, float *out, int count)
{
    float span[RS_SPAN];
    double p = *pos;
    int done = 0;

    if (!frames || !(step > 0.0))
        return 0;
    while (done < count && p < frames) {
        int cur = (int)p, first = cur - RS_REACH, n = rs_chunk(p, step, frames, loop, count - done);
        int len = (int)((p - cur) + (n - 1) * step) + 2 * RS_REACH + 1, k;

        if (len > RS_SPAN)
            break;  /* a step too large to be a sound */
        for (k = 0; k < len; k++) {
            int i = first + k;

            if (i < 0 || (unsigned int)i >= frames) {
                if (!loop || (i < 0 && !*wrapped)) {
                    span[k] = 0.0f;
                    continue;
                }
                i %= (int)frames;
                if (i < 0)
                    i += (int)frames;
            }
            span[k] = s16 ? s16[i] * (1.0f / 32768.0f) : f32[i];
        }
        rs_run(span, NULL, p - cur, step, out + done, n);
        done += n;
        p += n * step;
        if (loop && p >= frames) {
            p = fmod(p, (double)frames);
            *wrapped = 1;
        }
    }
    *pos = p;
    return done;
}

int port_ResampleSample(const short *pcm, unsigned int frames, int loop, int *wrapped, double *pos,
                        double step, float *out, int count)
{
    return rs_sample(pcm, NULL, frames, loop, wrapped, pos, step, out, count);
}

int port_ResampleSampleF(const float *pcm, unsigned int frames, int loop, int *wrapped, double *pos,
                         double step, float *out, int count)
{
    return rs_sample(NULL, pcm, frames, loop, wrapped, pos, step, out, count);
}

int port_ResampleBuffer(PortSndBuffer *b, double step, float *out, int count)
{
    float span[2][RS_SPAN];
    int done = 0;

    if (!(step > 0.0))
        return 0;
    while (done < count && b->playing) {
        DWORD cur = (DWORD)b->pos;
        double frac = b->pos - cur;
        int n = rs_chunk(b->pos, step, b->frames, b->looping, count - done);
        int len = (int)(frac + (n - 1) * step) + 2 * RS_REACH + 1;
        int next = (int)(frac + n * step), c, k;

        if (len < next + RS_REACH)
            len = next + RS_REACH;  /* the frames the history takes */
        if (len > RS_SPAN)
            break;
        if (!b->histValid || b->histPos != cur)
            memset(b->hist, 0, sizeof(b->hist));  /* started or moved: silence before it */
        for (c = 0; c < 2; c++) {
            memcpy(span[c], b->hist[c], sizeof(b->hist[c]));
            for (k = RS_REACH; k < len; k++) {
                DWORD i = cur + (DWORD)(k - RS_REACH);

                if (i >= b->frames) {
                    if (!b->looping) {
                        span[c][k] = 0.0f;
                        continue;
                    }
                    i %= b->frames;
                }
                span[c][k] = port_SndFrame(b, i, c);
            }
        }
        rs_run(span[0], span[1], frac, step, out + 2 * done, n);
        done += n;
        for (c = 0; c < 2; c++)
            memcpy(b->hist[c], span[c] + next, sizeof(b->hist[c]));
        b->pos += n * step;
        b->histValid = 1;
        if (b->pos >= b->frames) {
            if (b->looping) {
                b->pos = fmod(b->pos, (double)b->frames);
            } else {
                b->playing = 0;
                b->pos = 0.0;
                b->histValid = 0;
            }
        }
        b->histPos = (DWORD)b->pos;
    }
    return done;
}
