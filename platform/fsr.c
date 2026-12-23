/* fsr.c - the port's own (port_fsr.h): textures upscaled 2x on the CPU as they're uploaded, with AMD's
 * FidelityFX Super Resolution 1 (FSR 1): EASU (edge-adaptive spatial upsampling) to two or three
 * times the size or four (the tex-upscale setting: fsr, fsr3, fsr4), then optionally RCAS (robust contrast-adaptive sharpening). The tex-upscale and tex-sharpen
 * settings (the game's: Port Hydro's d3d_port.c's d3d_UploadTexture calls port_FsrUpscale for the
 * game's textures, hqtex.c port_FsrUpscaleARGB for the arcade's that replace them; Port Offroad's
 * pc_LoadTexture port_FsrUpscaleARGB for its TGAs). Normal C conventions.
 *
 * Written for this project from AMD's published description of the two passes (GPUOpen's FSR 1
 * documentation and presentation), not from AMD's shader source:
 *   EASU: each output pixel takes the 12 input texels around it (the 2x2 it falls in and the two
 *   beyond each side of it). The local gradient direction and its strength are measured on luma at
 *   each of the 2x2 (from its four neighbours) and blended bilinearly. The 12 taps are weighted by
 *   an approximate Lanczos-2 kernel whose footprint is turned to that direction and stretched
 *   along an edge, narrower across it the stronger the edge; the result is clamped to the 2x2's
 *   range so the negative lobe can't ring.
 *   RCAS: each pixel is sharpened against its four neighbours by the largest negative lobe that
 *   keeps the result in range (no clipping), at most -0.1875, scaled by 2^-stops (0 stops is the
 *   most).
 * Alpha isn't sharpened; it is upscaled bilinearly, one-bit alpha kept one-bit (cutouts keep a hard
 * edge, at twice the detail). The colour under transparent texels is first filled from opaque
 * neighbours, so edges don't pull in the colour that was never meant to show.
 *
 * Dedither (the tex-dedither setting, the port's own, before EASU): the textures are 16-bit, and
 * some carry a faint diffusion dither from their conversion (measured against the arcade's images
 * box-filtered down, 2026-11-22: no ordered pattern, but the rounding error's horizontal neighbours
 * correlated at -0.14 on the median ARGB1555 texture, -0.3 on the worst tenth). EASU reads that
 * one-step noise as small edges and RCAS sharpens it, and both keep the 5-bit banding. So each
 * opaque texel is averaged with its 3x3 opaque neighbours, each weighted by its distance and by
 * how far its colour is in the format's steps: (1 - d^2 / 4)^2, d the channel that differs most
 * (not summed: a grey one step lighter is one step away, not three), so a neighbour two steps
 * away or more counts for nothing and real edges stay. The arcade's sheets carry the same in
 * places as a two-level alternation along rows (the HUD font's A4L4 gradients: 8787..., a9a9...),
 * which this averages to the level between. The result is kept
 * within one step of the texel's own value, so no detail moves further than the 16 bits blurred
 * it. A channel whose step isn't known (a palette's colours, an arcade image not in 4 or 5 bits)
 * is left as it is. That is the setting's MEDIUM (2026-11-29; until then the only strength, "on").
 * LOW counts neighbours up to 1.5 steps away (the weight (1 - d^2 / 2.25)^2), weights the sides and
 * corners 0.4 and 0.2 and keeps the result within half a step; HIGH up to 3 steps
 * ((1 - d^2 / 9)^2), 0.85 and 0.6, and within one and a half (dedither_rows).
 *
 * The tex-cache setting (on by default): each texture's result is kept on disk and read back the
 * next time instead of upscaled again (platform/texcache.c; fsr_cache_find, fsr_cache_keep). Not
 * the frame's pictures (port_FsrUpscaleFrame), which are a different rectangle each time.
 */
#include <math.h>
#include <string.h>
#include <windows.h>

#include "port_fsr.h"

#define FSR_MAX_IN 256                 /* a texture's sides */
#define FSR_BUF_IN (640 * 480)         /* texels: the largest texture, or the game's frame */
#define FSR_MAX_SCALE 4
#define FSR_BUF_OUT (FSR_BUF_IN * FSR_MAX_SCALE * FSR_MAX_SCALE)
#define RCAS_LIMIT (0.25f - 1.0f / 16.0f)

int g_portTexUpscale;          /* tex-upscale: 0 off, else the scale (2 fsr, 3 fsr3, 4 fsr4) */
float g_portTexSharpen = -1.0f; /* tex-sharpen: RCAS stops, < 0 off */
int g_portTexDedither;         /* tex-dedither: 0 off, 1 low, 2 medium, 3 high */

/* The tex-cache setting (platform/texcache.c): an upscale's result kept on disk, read back the
   next time instead of upscaled again. FSR_CACHE_VERSION is part of every key: raise it with any
   change to what these passes produce, or the cache hands back the old results. */
#define FSR_CACHE_VERSION 1
#include "port_texcache.h"

static float s_in[FSR_BUF_IN][4];     /* r, g, b, a: 0-1 */
static float s_out[FSR_BUF_OUT][4];
static float s_luma[FSR_BUF_IN];
static unsigned int s_argb[FSR_BUF_OUT];

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static float saturate(float v)
{
    return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

/* texel (x, y) of the input, edges clamped */
static const float *in_at(int x, int y, int w, int h)
{
    return s_in[clampi(y, 0, h - 1) * w + clampi(x, 0, w - 1)];
}

static float luma_at(int x, int y, int w, int h)
{
    return s_luma[clampi(y, 0, h - 1) * w + clampi(x, 0, w - 1)];
}

/* one of the 2x2's contribution to the direction and the edge strength, weighted by wgt: its
   horizontal and vertical luma gradients (l, r; u, d its neighbours, c itself) */
static void easu_dir(float *dir, float *len, float wgt, float l, float c, float r, float u, float d)
{
    float g, a, b, m;

    g = r - l;
    a = fabsf(r - c);
    b = fabsf(c - l);
    m = a > b ? a : b;
    m = m > 0.0f ? saturate(fabsf(g) / m) : 0.0f;
    dir[0] += g * wgt;
    *len += m * m * wgt;

    g = d - u;
    a = fabsf(d - c);
    b = fabsf(c - u);
    m = a > b ? a : b;
    m = m > 0.0f ? saturate(fabsf(g) / m) : 0.0f;
    dir[1] += g * wgt;
    *len += m * m * wgt;
}

static void easu_pixel(float *out, float px, float py, int w, int h)
{
    static const int tap[12][2] = { { 0, -1 }, { 1, -1 }, { -1, 0 }, { 0, 0 }, { 1, 0 }, { 2, 0 },
                                    { -1, 1 }, { 0, 1 }, { 1, 1 }, { 2, 1 }, { 0, 2 }, { 1, 2 } };
    int fx = (int)floorf(px), fy = (int)floorf(py);
    float tx = px - fx, ty = py - fy;
    float dir[2] = { 0.0f, 0.0f }, len = 0.0f;
    float d2, stretch, lx, ly, lob, clp, wsum, acc[3], mn[3], mx[3], ox, oy, vx, vy, wa, wb, wt;
    const float *c;
    int i, k, qx, qy;

    /* direction and edge strength at the 2x2 (f g / j k), blended bilinearly */
    for (i = 0; i < 4; i++) {
        qx = fx + (i & 1);
        qy = fy + (i >> 1);
        easu_dir(dir, &len, ((i & 1) ? tx : 1.0f - tx) * ((i >> 1) ? ty : 1.0f - ty),
                 luma_at(qx - 1, qy, w, h), luma_at(qx, qy, w, h), luma_at(qx + 1, qy, w, h),
                 luma_at(qx, qy - 1, w, h), luma_at(qx, qy + 1, w, h));
    }
    d2 = dir[0] * dir[0] + dir[1] * dir[1];
    if (d2 < 1.0f / 32768.0f) {
        dir[0] = 1.0f;
        dir[1] = 0.0f;
    } else {
        d2 = 1.0f / sqrtf(d2);
        dir[0] *= d2;
        dir[1] *= d2;
    }
    len *= 0.5f;
    len *= len;
    /* 1 along an axis, up to sqrt 2 on a diagonal */
    stretch = (dir[0] * dir[0] + dir[1] * dir[1])
              / (fabsf(dir[0]) > fabsf(dir[1]) ? fabsf(dir[0]) : fabsf(dir[1]));
    lx = 1.0f + (stretch - 1.0f) * len;   /* along the edge */
    ly = 1.0f - 0.5f * len;               /* across it */
    lob = 0.5f + (0.25f - 0.04f - 0.5f) * len;
    clp = 1.0f / lob;

    wsum = 0.0f;
    for (k = 0; k < 3; k++) {
        acc[k] = 0.0f;
        mn[k] = 1.0f;
        mx[k] = 0.0f;
    }
    for (i = 0; i < 12; i++) {
        c = in_at(fx + tap[i][0], fy + tap[i][1], w, h);
        ox = tap[i][0] - tx;
        oy = tap[i][1] - ty;
        vx = (ox * dir[0] + oy * dir[1]) * lx;
        vy = (oy * dir[0] - ox * dir[1]) * ly;
        d2 = vx * vx + vy * vy;
        if (d2 > clp)
            d2 = clp;
        /* Lanczos-2 approximated: (25/16 (2/5 x^2 - 1)^2 - 9/16) (lob x^2 - 1)^2 */
        wb = 0.4f * d2 - 1.0f;
        wa = lob * d2 - 1.0f;
        wt = (25.0f / 16.0f * wb * wb - (25.0f / 16.0f - 1.0f)) * (wa * wa);
        for (k = 0; k < 3; k++)
            acc[k] += c[k] * wt;
        wsum += wt;
        if ((tap[i][0] == 0 || tap[i][0] == 1) && (tap[i][1] == 0 || tap[i][1] == 1)) {
            for (k = 0; k < 3; k++) {
                if (c[k] < mn[k])
                    mn[k] = c[k];
                if (c[k] > mx[k])
                    mx[k] = c[k];
            }
        }
    }
    for (k = 0; k < 3; k++) {
        float v = wsum != 0.0f ? acc[k] / wsum : 0.0f;

        out[k] = v < mn[k] ? mn[k] : v > mx[k] ? mx[k] : v;
    }
}

/* the colour under transparent texels, from opaque neighbours (a few passes, spreading outwards) */
static void fill_transparent(int w, int h)
{
    static unsigned char known[FSR_BUF_IN], next[FSR_BUF_IN];
    int pass, x, y, i, j, n, any;
    float sum[3];

    any = 0;
    for (i = 0; i < w * h; i++) {
        known[i] = s_in[i][3] > 0.0f;
        any |= !known[i];
    }
    for (pass = 0; pass < 4 && any; pass++) {
        any = 0;
        memcpy(next, known, (size_t)w * h);
        for (y = 0; y < h; y++) {
            for (x = 0; x < w; x++) {
                i = y * w + x;
                if (known[i])
                    continue;
                n = 0;
                sum[0] = sum[1] = sum[2] = 0.0f;
                for (j = 0; j < 4; j++) {
                    int nx = x + (j == 0 ? -1 : j == 1 ? 1 : 0), ny = y + (j == 2 ? -1 : j == 3 ? 1 : 0);

                    if (nx < 0 || ny < 0 || nx >= w || ny >= h || !known[ny * w + nx])
                        continue;
                    sum[0] += s_in[ny * w + nx][0];
                    sum[1] += s_in[ny * w + nx][1];
                    sum[2] += s_in[ny * w + nx][2];
                    n++;
                }
                if (n) {
                    s_in[i][0] = sum[0] / n;
                    s_in[i][1] = sum[1] / n;
                    s_in[i][2] = sum[2] / n;
                    next[i] = 1;
                } else {
                    any = 1;
                }
            }
        }
        memcpy(known, next, (size_t)w * h);
    }
}

/* RCAS's copy of EASU's colours: the rectangle being sharpened and the ring round it */
static float s_rcasSrc[FSR_BUF_OUT][3];

static void rcas_rows(int w, int h, float con, int x0, int x1, int y0, int y1)
{
    const float *b, *d, *e, *f, *g;
    float mn4, mx4, hitMin, hitMax, lobe, lobeC, rcp;
    int x, y, k;

    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            b = s_rcasSrc[clampi(y - 1, 0, h - 1) * w + x];
            d = s_rcasSrc[y * w + clampi(x - 1, 0, w - 1)];
            e = s_rcasSrc[y * w + x];
            f = s_rcasSrc[y * w + clampi(x + 1, 0, w - 1)];
            g = s_rcasSrc[clampi(y + 1, 0, h - 1) * w + x];
            /* the largest negative lobe that keeps every channel in 0-1 */
            lobe = -RCAS_LIMIT;
            for (k = 0; k < 3; k++) {
                mn4 = fminf(fminf(b[k], d[k]), fminf(f[k], g[k]));
                mx4 = fmaxf(fmaxf(b[k], d[k]), fmaxf(f[k], g[k]));
                hitMin = mx4 > 0.0f ? fminf(mn4, e[k]) / (4.0f * mx4) : 0.0f;
                hitMax = 4.0f * mn4 - 4.0f < 0.0f ? (1.0f - fmaxf(mx4, e[k])) / (4.0f * mn4 - 4.0f) : 0.0f;
                lobeC = fmaxf(-hitMin, hitMax);
                if (lobeC > lobe)
                    lobe = lobeC;
            }
            lobe = fmaxf(-RCAS_LIMIT, fminf(lobe, 0.0f)) * con;
            rcp = 1.0f / (4.0f * lobe + 1.0f);
            for (k = 0; k < 3; k++)
                s_out[y * w + x][k] = saturate((lobe * (b[k] + d[k] + f[k] + g[k]) + e[k]) * rcp);
        }
    }
}

/* EASU, and the bilinear alpha, on output rows y0-y1 (columns x0-x1) */
static void easu_rows(int w, int h, int scale, int oneBit, int x0, int x1, int y0, int y1)
{
    int x, y, ow = w * scale, fx, fy;
    float px, py, tx, ty, a00, a10, a01, a11, a, inv = 1.0f / scale;

    for (y = y0; y < y1; y++) {
        py = (y + 0.5f) * inv - 0.5f;
        for (x = x0; x < x1; x++) {
            px = (x + 0.5f) * inv - 0.5f;
            easu_pixel(s_out[y * ow + x], px, py, w, h);
            fx = (int)floorf(px);
            fy = (int)floorf(py);
            tx = px - fx;
            ty = py - fy;
            a00 = in_at(fx, fy, w, h)[3];
            a10 = in_at(fx + 1, fy, w, h)[3];
            a01 = in_at(fx, fy + 1, w, h)[3];
            a11 = in_at(fx + 1, fy + 1, w, h)[3];
            a = (a00 * (1.0f - tx) + a10 * tx) * (1.0f - ty) + (a01 * (1.0f - tx) + a11 * tx) * ty;
            s_out[y * ow + x][3] = oneBit ? (a >= 0.5f ? 1.0f : 0.0f) : a;
        }
    }
}

/* the dedither's result, copied back into s_in when every row is done */
static float s_dd[FSR_BUF_IN][3];

/* The dedither (the header) on input rows y0-y1 (columns x0-x1) of s_in, into s_dd. step: each
   channel's step (0-1), 0 to leave it; v*: the texels that hold the input (the neighbours are
   clamped to them, as EASU clamps to the edges). */
static void dedither_rows(int w, const float *step, int vx0, int vx1, int vy0, int vy1,
                          int x0, int x1, int y0, int y1)
{
    /* by the setting's level (LOW, MEDIUM, HIGH): how far in steps a neighbour may be and still
       count (squared), the centre, side and corner weights, and how far the result may move from
       the texel, in steps. MEDIUM is the dedither as it was first made (2026-11-23, then "on"). */
    static const struct {
        float range2;
        float spatial[3];
        float clamp;
    } level[3] = {
        { 2.25f, { 1.0f, 0.4f, 0.2f }, 0.5f },
        { 4.0f, { 1.0f, 0.6f, 0.37f }, 1.0f },
        { 9.0f, { 1.0f, 0.85f, 0.6f }, 1.5f },
    };
    int lv = g_portTexDedither < 1 ? 1 : g_portTexDedither > 3 ? 3 : g_portTexDedither;
    const float *spatial = level[lv - 1].spatial;
    float range2 = level[lv - 1].range2, clamp = level[lv - 1].clamp;
    float inv[3], sum[3], wsum, d2, d, wt, lo, hi;
    int x, y, dx, dy, k;

    for (k = 0; k < 3; k++)
        inv[k] = step[k] > 0.0f ? 1.0f / step[k] : 0.0f;
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            const float *c = s_in[y * w + x];
            float *o = s_dd[y * w + x];

            o[0] = c[0];
            o[1] = c[1];
            o[2] = c[2];
            if (c[3] <= 0.0f)
                continue;
            sum[0] = sum[1] = sum[2] = 0.0f;
            wsum = 0.0f;
            for (dy = -1; dy <= 1; dy++) {
                for (dx = -1; dx <= 1; dx++) {
                    const float *n = s_in[clampi(y + dy, vy0, vy1 - 1) * w + clampi(x + dx, vx0, vx1 - 1)];

                    if (n[3] <= 0.0f)
                        continue;
                    d2 = 0.0f;
                    for (k = 0; k < 3; k++) {
                        d = (n[k] - c[k]) * inv[k];
                        if (d * d > d2)
                            d2 = d * d;
                    }
                    if (d2 >= range2)
                        continue;
                    wt = 1.0f - d2 / range2;
                    wt *= wt * spatial[(dx != 0) + (dy != 0)];
                    sum[0] += n[0] * wt;
                    sum[1] += n[1] * wt;
                    sum[2] += n[2] * wt;
                    wsum += wt;
                }
            }
            for (k = 0; k < 3; k++) {
                if (step[k] <= 0.0f)
                    continue;
                lo = c[k] - step[k] * clamp;
                hi = c[k] + step[k] * clamp;
                d = sum[k] / wsum;
                o[k] = saturate(d < lo ? lo : d > hi ? hi : d);
            }
        }
    }
}

/* The work is split by rows across the CPU's cores: every output pixel reads only the input (EASU,
   the dedither) or the copy of EASU's result (RCAS), so the rows are independent. */
#define FSR_MAX_THREADS 16

typedef struct FsrJob {
    int pass;                   /* 0 EASU, 1 RCAS, 2 the dedither */
    int w, h, scale, oneBit;    /* the input (EASU, the dedither) or the output (RCAS) */
    float con;
    float step[3];              /* the dedither's: each channel's step */
    int vx0, vx1, vy0, vy1;     /* the dedither's: the texels that hold the input */
    int x0, x1, y0, y1;
} FsrJob;

static DWORD WINAPI fsr_worker(LPVOID arg)
{
    const FsrJob *j = (const FsrJob *)arg;

    if (j->pass == 0)
        easu_rows(j->w, j->h, j->scale, j->oneBit, j->x0, j->x1, j->y0, j->y1);
    else if (j->pass == 1)
        rcas_rows(j->w, j->h, j->con, j->x0, j->x1, j->y0, j->y1);
    else
        dedither_rows(j->w, j->step, j->vx0, j->vx1, j->vy0, j->vy1, j->x0, j->x1, j->y0, j->y1);
    return 0;
}

static int fsr_threads(void)
{
    static int n;

    if (n == 0) {
        SYSTEM_INFO si;

        GetSystemInfo(&si);
        n = (int)si.dwNumberOfProcessors;
        n = n < 1 ? 1 : n > FSR_MAX_THREADS ? FSR_MAX_THREADS : n;
    }
    return n;
}

/* run job's pass over its rows, split between threads (the calling one takes the first share) */
static void fsr_parallel(const FsrJob *job)
{
    FsrJob jobs[FSR_MAX_THREADS];
    HANDLE th[FSR_MAX_THREADS];
    int n = fsr_threads(), rows = job->y1 - job->y0, i, started = 0;

    if (rows < 32 || n == 1) {
        fsr_worker((LPVOID)job);
        return;
    }
    if (n > rows / 16)
        n = rows / 16;
    for (i = 0; i < n; i++) {
        jobs[i] = *job;
        jobs[i].y0 = job->y0 + rows * i / n;
        jobs[i].y1 = job->y0 + rows * (i + 1) / n;
    }
    for (i = 1; i < n; i++) {
        th[started] = CreateThread(NULL, 0, fsr_worker, &jobs[i], 0, NULL);
        if (th[started] != NULL)
            started++;
        else
            fsr_worker(&jobs[i]);
    }
    fsr_worker(&jobs[0]);
    if (started)
        WaitForMultipleObjects((DWORD)started, th, TRUE, INFINITE);
    for (i = 0; i < started; i++)
        CloseHandle(th[i]);
}

/* EASU (and RCAS) on the w x h texels in s_in, the output rectangle rx0-rx1 x ry0-ry1 of the
   sw x sh result in s_argb (s the scale, g_portTexUpscale); oneBit: the alpha is 0 or 1 only, and stays so. Only the input the
   rectangle reads is prepared (the dedither; its luma; the transparent texels' colour). step: each
   channel's step for the dedither (tex-dedither), NULL for none; the texels vx0-vx1 x vy0-vy1 hold
   the input, the dedither reads one round what EASU does. */
static const unsigned int *fsr_run(int w, int h, int oneBit, int rx0, int ry0, int rx1, int ry1, int fill,
                                   const float *step, int vx0, int vy0, int vx1, int vy1)
{
    int x, y, s = g_portTexUpscale, ow = w * s, oh = h * s;
    /* EASU over the rectangle and, for RCAS, the ring round it */
    int ex0 = rx0 > 0 ? rx0 - 1 : 0, ey0 = ry0 > 0 ? ry0 - 1 : 0;
    int ex1 = rx1 < ow ? rx1 + 1 : ow, ey1 = ry1 < oh ? ry1 + 1 : oh;
    /* the input it reads: three texels round it */
    int ix0 = clampi(ex0 / s - 3, 0, w), ix1 = clampi(ex1 / s + 3, 0, w);
    int iy0 = clampi(ey0 / s - 3, 0, h), iy1 = clampi(ey1 / s + 3, 0, h);
    FsrJob job;

    if (g_portTexDedither && step != NULL && (step[0] > 0.0f || step[1] > 0.0f || step[2] > 0.0f)) {
        job.pass = 2;
        job.w = w;
        job.step[0] = step[0];
        job.step[1] = step[1];
        job.step[2] = step[2];
        job.vx0 = vx0;
        job.vx1 = vx1;
        job.vy0 = vy0;
        job.vy1 = vy1;
        job.x0 = ix0;
        job.x1 = ix1;
        job.y0 = iy0;
        job.y1 = iy1;
        fsr_parallel(&job);
        for (y = iy0; y < iy1; y++) {
            for (x = ix0; x < ix1; x++) {
                s_in[y * w + x][0] = s_dd[y * w + x][0];
                s_in[y * w + x][1] = s_dd[y * w + x][1];
                s_in[y * w + x][2] = s_dd[y * w + x][2];
            }
        }
    }
    if (fill)
        fill_transparent(w, h);
    for (y = iy0; y < iy1; y++) {
        for (x = ix0; x < ix1; x++) {
            const float *t = s_in[y * w + x];

            s_luma[y * w + x] = t[2] * 0.5f + (t[0] * 0.5f + t[1]);
        }
    }
    job.pass = 0;
    job.w = w;
    job.h = h;
    job.scale = s;
    job.oneBit = oneBit;
    job.con = 0.0f;
    job.x0 = ex0;
    job.x1 = ex1;
    job.y0 = ey0;
    job.y1 = ey1;
    fsr_parallel(&job);
    if (g_portTexSharpen >= 0.0f) {
        for (y = ey0; y < ey1; y++) {
            for (x = ex0; x < ex1; x++) {
                s_rcasSrc[y * ow + x][0] = s_out[y * ow + x][0];
                s_rcasSrc[y * ow + x][1] = s_out[y * ow + x][1];
                s_rcasSrc[y * ow + x][2] = s_out[y * ow + x][2];
            }
        }
        job.pass = 1;
        job.w = ow;
        job.h = oh;
        job.con = exp2f(-g_portTexSharpen);
        job.x0 = rx0;
        job.x1 = rx1;
        job.y0 = ry0;
        job.y1 = ry1;
        fsr_parallel(&job);
    }
    for (y = ry0; y < ry1; y++) {
        for (x = rx0; x < rx1; x++) {
            const float *t = s_out[y * ow + x];

            s_argb[y * ow + x] = (unsigned int)(saturate(t[3]) * 255.0f + 0.5f) << 24
                                 | (unsigned int)(saturate(t[0]) * 255.0f + 0.5f) << 16
                                 | (unsigned int)(saturate(t[1]) * 255.0f + 0.5f) << 8
                                 | (unsigned int)(saturate(t[2]) * 255.0f + 0.5f);
        }
    }
    return s_argb;
}

/* The tex-cache: the key of the upscale of the w x h texels at data (rowBytes bytes a row, pitch
   apart; kind: 0 16-bit ARGB1555, 1 ARGB4444, 2 32-bit ARGB) with this run's settings, and its
   result from the cache in s_argb if it's there (returned; else NULL, and *t0 the time FSR
   starts). */
static double fsr_now(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER t;

    if (f.QuadPart == 0)
        QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

static const unsigned int *fsr_cache_find(TexKey *key, int kind, const void *data, int rowBytes, int pitch,
                                          int w, int h, double *t0)
{
    unsigned int params[7];
    float sharpen = g_portTexSharpen;

    *t0 = fsr_now();
    if (!g_portTexCache)
        return NULL;
    params[0] = FSR_CACHE_VERSION;
    params[1] = (unsigned int)kind;
    params[2] = (unsigned int)w;
    params[3] = (unsigned int)h;
    params[4] = (unsigned int)g_portTexUpscale;
    memcpy(&params[5], &sharpen, 4);
    params[6] = (unsigned int)g_portTexDedither;
    port_TexCacheKey(key, data, rowBytes, h, pitch, params, 7);
    if (port_TexCacheLoad(key, s_argb, w * g_portTexUpscale, h * g_portTexUpscale))
        return s_argb;
    *t0 = fsr_now();
    return NULL;
}

/* the result FSR made, kept in the cache (and returned) */
static const unsigned int *fsr_cache_keep(const TexKey *key, const unsigned int *up, int w, int h, double t0)
{
    if (g_portTexCache && up != NULL)
        port_TexCacheSave(key, up, w * g_portTexUpscale, h * g_portTexUpscale, fsr_now() - t0);
    return up;
}

/* Upscale a texture of w x h 16-bit texels (rows pitch bytes apart; ARGB4444 when argb4444, else
   ARGB1555) to sw x sh (s the scale, g_portTexUpscale), 0xAARRGGBB. NULL if it's off or the texture is too small or large. */
const unsigned int *__cdecl port_FsrUpscale(const unsigned short *pixels, int pitch, int w, int h,
                                               int argb4444)
{
    static const float step1555[3] = { 1.0f / 31.0f, 1.0f / 31.0f, 1.0f / 31.0f };
    static const float step4444[3] = { 1.0f / 15.0f, 1.0f / 15.0f, 1.0f / 15.0f };
    int x, y;
    unsigned int v;
    const unsigned int *hit;
    TexKey key;
    double t0;

    if (g_portTexUpscale < 2 || g_portTexUpscale > FSR_MAX_SCALE || pixels == NULL || w < 4 || h < 4
        || w > FSR_MAX_IN || h > FSR_MAX_IN)
        return NULL;
    hit = fsr_cache_find(&key, argb4444 ? 1 : 0, pixels, w * 2, pitch, w, h, &t0);
    if (hit != NULL)
        return hit;
    for (y = 0; y < h; y++) {
        const unsigned short *row = (const unsigned short *)((const char *)pixels + (size_t)y * pitch);

        for (x = 0; x < w; x++) {
            float *t = s_in[y * w + x];

            v = row[x];
            if (argb4444) {
                t[3] = (v >> 12) / 15.0f;
                t[0] = ((v >> 8) & 15) / 15.0f;
                t[1] = ((v >> 4) & 15) / 15.0f;
                t[2] = (v & 15) / 15.0f;
            } else {
                t[3] = v & 0x8000 ? 1.0f : 0.0f;
                t[0] = ((v >> 10) & 31) / 31.0f;
                t[1] = ((v >> 5) & 31) / 31.0f;
                t[2] = (v & 31) / 31.0f;
            }
        }
    }
    return fsr_cache_keep(&key,
                          fsr_run(w, h, !argb4444, 0, 0, w * g_portTexUpscale, h * g_portTexUpscale, 1,
                                  argb4444 ? step4444 : step1555, 0, 0, w, h),
                          w, h, t0);
}

/* The step of an 8-bit channel (at bit shift) of n texels for the dedither: 1/15 when every
   opaque texel's is a 4-bit value widened (v * 17), 1/31 when it is a 5-bit one as hqtex.c widens
   it ((v * 255 + 15) / 31), else 0 (a palette's colours: no step to work to). */
static float channel_step(const unsigned int *texels, int n, int shift)
{
    int i, c, k, four = 1, five = 1;

    for (i = 0; i < n && (four || five); i++) {
        if ((texels[i] >> 24) == 0)
            continue;
        c = (texels[i] >> shift) & 255;
        if (c % 17)
            four = 0;
        k = (c * 31 + 127) / 255;
        if ((k * 255 + 15) / 31 != c)
            five = 0;
    }
    return four ? 1.0f / 15.0f : five ? 1.0f / 31.0f : 0.0f;
}

/* The same for an image already at 8 bits a channel (0xAARRGGBB, rows packed): an arcade texture
   that replaces the game's (hqtex.c). Its alpha stays one-bit if it is (0 or 255 throughout). */
const unsigned int *__cdecl port_FsrUpscaleARGB(const unsigned int *texels, int w, int h)
{
    int i, k, oneBit = 1;
    unsigned int v;
    float step[3];
    const unsigned int *hit;
    TexKey key;
    double t0;

    if (g_portTexUpscale < 2 || g_portTexUpscale > FSR_MAX_SCALE || texels == NULL || w < 4 || h < 4
        || w > FSR_MAX_IN || h > FSR_MAX_IN)
        return NULL;
    hit = fsr_cache_find(&key, 2, texels, w * 4, w * 4, w, h, &t0);
    if (hit != NULL)
        return hit;
    for (i = 0; i < w * h; i++) {
        v = texels[i];
        s_in[i][3] = (v >> 24) / 255.0f;
        s_in[i][0] = ((v >> 16) & 255) / 255.0f;
        s_in[i][1] = ((v >> 8) & 255) / 255.0f;
        s_in[i][2] = (v & 255) / 255.0f;
        if ((v >> 24) != 0 && (v >> 24) != 255)
            oneBit = 0;
    }
    for (k = 0; k < 3; k++)
        step[k] = channel_step(texels, w * h, 16 - 8 * k);
    return fsr_cache_keep(&key, fsr_run(w, h, oneBit, 0, 0, w * g_portTexUpscale, h * g_portTexUpscale, 1, step, 0, 0, w, h),
                          w, h, t0);
}

/* The same for an arcade font sheet (text.c's text_PortDrawArcadeChar, 2026-11-30): its glyphs
   sit in rows of cells band texels high, counted from the sheet's last row, with no gap between
   them. Upscaled as one image, EASU (12 taps, two texels each way) and the dedither carried each
   glyph's edge into the cells above and below it, so a cell's first and last rows held a little of
   its neighbours: a thin line over a space, a greyer row under a letter's shadow, found in the
   credits roll at FSR 4X. Each row of cells is upscaled on its own, its edges clamped as an
   image's are; a remainder under 4 texels (FSR's least) is doubled as it is. */
const unsigned int *__cdecl port_FsrUpscaleARGBBands(const unsigned int *texels, int w, int h, int band)
{
    static unsigned int out[FSR_MAX_IN * FSR_MAX_IN * FSR_MAX_SCALE * FSR_MAX_SCALE];
    const unsigned int *r;
    int s = g_portTexUpscale, y0, y1, bh, y, x;

    if (band < 4 || band >= h)
        return port_FsrUpscaleARGB(texels, w, h);
    if (s < 2 || s > FSR_MAX_SCALE || texels == NULL || w < 4 || w > FSR_MAX_IN || h > FSR_MAX_IN)
        return NULL;
    for (y1 = h; y1 > 0; y1 = y0) {
        y0 = y1 - band < 0 ? 0 : y1 - band;
        bh = y1 - y0;
        r = bh >= 4 ? port_FsrUpscaleARGB(texels + (size_t)y0 * w, w, bh) : NULL;
        if (r != NULL) {
            memcpy(out + (size_t)y0 * s * w * s, r, (size_t)bh * s * w * s * sizeof(*out));
        } else {
            for (y = 0; y < bh * s; y++)
                for (x = 0; x < w * s; x++)
                    out[((size_t)y0 * s + y) * w * s + x] = texels[(size_t)(y0 + y / s) * w + x / s];
        }
    }
    return out;
}

#define FRAME_MARGIN 5

/* The game's frame (w x h RGB565, rows pitch bytes apart), where a picture was drawn into it
   (d3d_UnlockFrame: the title, the loading screens): the rectangle x, y, rw x rh upscaled by the
   scale s (g_portTexUpscale), in the sw x sh result (rows sw apart; only that rectangle is valid). NULL if it's off. */
const unsigned int *__cdecl port_FsrUpscaleFrame(const unsigned short *pixels, int pitch, int w, int h,
                                                    int x, int y, int rw, int rh)
{
    static const float step565[3] = { 1.0f / 31.0f, 1.0f / 63.0f, 1.0f / 31.0f };
    int i, j;
    unsigned int v;

    if (g_portTexUpscale < 2 || g_portTexUpscale > FSR_MAX_SCALE || pixels == NULL || w * h > FSR_BUF_IN
        || rw <= 0 || rh <= 0)
        return NULL;
    /* only the part the rectangle reads: four texels round it, five with the dedither */
    for (j = y - FRAME_MARGIN < 0 ? 0 : y - FRAME_MARGIN; j < h && j < y + rh + FRAME_MARGIN; j++) {
        const unsigned short *row = (const unsigned short *)((const char *)pixels + (size_t)j * pitch);

        for (i = x - FRAME_MARGIN < 0 ? 0 : x - FRAME_MARGIN; i < w && i < x + rw + FRAME_MARGIN; i++) {
            float *t = s_in[j * w + i];

            v = row[i];
            t[0] = ((v >> 11) & 31) / 31.0f;
            t[1] = ((v >> 5) & 63) / 63.0f;
            t[2] = (v & 31) / 31.0f;
            t[3] = 1.0f;
        }
    }
    return fsr_run(w, h, 1, x * g_portTexUpscale, y * g_portTexUpscale, (x + rw) * g_portTexUpscale,
                   (y + rh) * g_portTexUpscale, 0, step565, x - FRAME_MARGIN < 0 ? 0 : x - FRAME_MARGIN,
                   y - FRAME_MARGIN < 0 ? 0 : y - FRAME_MARGIN, x + rw + FRAME_MARGIN > w ? w : x + rw + FRAME_MARGIN,
                   y + rh + FRAME_MARGIN > h ? h : y + rh + FRAME_MARGIN);
}
