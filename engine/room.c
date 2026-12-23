/* room.c - enhanced audio's surroundings: how enclosed the camera is, for the output's reverb
 * (room.h). Moved from Port Hydro's room_port.c, which now gives it Hydro's world, as Port
 * Offroad's gives Offroad's.
 *
 * Nothing in the track data says "tunnel", "cave" or "canyon", so this measures it from the
 * geometry the game draws. For each sector, the first time the camera is in it, rays are cast from
 * the points the game gives (room.h: samples): one straight up, eight 45 degrees up and eight 10
 * degrees up, against the faces of the sectors drawn from it (its display list; the world mesh's
 * groups, in world space as the game draws them), culled by the groups' and faces' bounding
 * spheres. up, mid and low are the shares of each kind that hit within ROOM_REACH; enclosure =
 * 0.6 up + 0.25 mid + 0.15 low (the straight-up ray tells a roof from a hillside, which the 45
 * degree rays also reach), and distance the mean distance of the hits. Each tick the camera's
 * sector gives the target, approached with a 0.4 s time constant, and port_SndRoom passes it to
 * the output. With no track it is open.
 *
 * Only the game's own data is read, and nothing is written back: the game's state is the same
 * with or without it.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port_sound.h"
#include "room.h"

#define ROOM_REACH 2000.0f    /* game units: a hit further than this is open */
#define ROOM_UP_RAYS 9
#define ROOM_LOW_RAYS 8
#define ROOM_RAYS (ROOM_UP_RAYS + ROOM_LOW_RAYS)
#define ROOM_SMOOTH 0.08f     /* per tick: 1 - exp(-1 / (30 * 0.4)) */

/* The parts of SCLFX's structures read here (world.c, mesh3d.c: the same in both games). */
typedef struct RoomFace {
    float centre[3];          /* 0x00 */
    float radius;             /* 0x0C */
    float normal[3];          /* 0x10 */
    unsigned short c[3][3];   /* 0x1C each corner: vert, shade, st */
    short pad;
} RoomFace;                   /* 0x30 */

typedef struct RoomFaceList {
    unsigned int count;       /* the low 16 bits (Offroad keeps flags above them) */
    RoomFace *faces;
    void *mat;
} RoomFaceList;

typedef struct RoomGroup {
    int unk00;
    unsigned int numLists;    /* 0x04 */
    RoomFaceList *lists;      /* 0x08 */
    float pos[3];             /* 0x0C the bound's centre */
    float radius;             /* 0x18 */
    char rest[0xC4 - 0x1C];
} RoomGroup;                  /* 0xC4 */

typedef struct RoomVert {
    float pos[3];
    char rest[0x0C];
} RoomVert;                   /* 0x18 */

typedef struct RoomMesh {
    char unk00[0x14];
    unsigned int numVerts;    /* 0x14 */
    char unk18[0x20];
    RoomVert *verts;          /* 0x38 */
} RoomMesh;

typedef struct RoomSector {   /* WorldSector's start */
    char unk00[0x50];
    unsigned int numGroups;   /* 0x50 */
    RoomGroup *groups;        /* 0x54 */
    char unk58[8];
    struct RoomSector **displayList; /* 0x60 */
    unsigned int displayCount;  /* 0x64 */
} RoomSector;

typedef struct RoomInfo {
    signed char done;
    float up, mid, low, distance;  /* shares of the straight-up, 45-degree and low rays that hit */
} RoomInfo;

static RoomInfo *s_info;
static const void *s_infoFor;      /* the sectors s_info was made for */
static unsigned int s_infoCount;
static float s_enclosure, s_distance;
static FILE *s_log;
static unsigned int s_tick;
static float s_dirs[ROOM_RAYS][3];

void __cdecl port_RoomLog(const char *path)
{
    s_log = fopen(path, "w");
    if (!s_log)
        fprintf(stderr, "port: can't write %s\n", path);
}

static void room_Dirs(void)
{
    int k;

    s_dirs[0][0] = 0.0f;
    s_dirs[0][1] = 1.0f;
    s_dirs[0][2] = 0.0f;
    for (k = 0; k < 8; k++) {
        float a = k * 0.785398f;

        s_dirs[1 + k][0] = cosf(a) * 0.7071f;
        s_dirs[1 + k][1] = 0.7071f;
        s_dirs[1 + k][2] = sinf(a) * 0.7071f;
        s_dirs[ROOM_UP_RAYS + k][0] = cosf(a) * 0.9848f;
        s_dirs[ROOM_UP_RAYS + k][1] = 0.1736f;  /* 10 degrees up */
        s_dirs[ROOM_UP_RAYS + k][2] = sinf(a) * 0.9848f;
    }
}

/* The distance along the unit ray o + t d to the triangle, or -1 (either side counts). */
static float room_Hit(const float *o, const float *d, const float *a, const float *b, const float *c)
{
    float e1[3], e2[3], p[3], q[3], s[3];
    float det, inv, u, v, t;

    e1[0] = b[0] - a[0]; e1[1] = b[1] - a[1]; e1[2] = b[2] - a[2];
    e2[0] = c[0] - a[0]; e2[1] = c[1] - a[1]; e2[2] = c[2] - a[2];
    p[0] = d[1] * e2[2] - d[2] * e2[1];
    p[1] = d[2] * e2[0] - d[0] * e2[2];
    p[2] = d[0] * e2[1] - d[1] * e2[0];
    det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
    if (det > -1e-6f && det < 1e-6f)
        return -1.0f;
    inv = 1.0f / det;
    s[0] = o[0] - a[0]; s[1] = o[1] - a[1]; s[2] = o[2] - a[2];
    u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) * inv;
    if (u < 0.0f || u > 1.0f)
        return -1.0f;
    q[0] = s[1] * e1[2] - s[2] * e1[1];
    q[1] = s[2] * e1[0] - s[0] * e1[2];
    q[2] = s[0] * e1[1] - s[1] * e1[0];
    v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * inv;
    if (v < 0.0f || u + v > 1.0f)
        return -1.0f;
    t = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
    return t > 1.0f ? t : -1.0f;  /* not the surface the point sits on */
}

/* Does the segment o .. o + ROOM_REACH d pass within r of centre? */
static int room_Near(const float *o, const float *d, const float *centre, float r)
{
    float w[3], t, x, y, z;

    w[0] = centre[0] - o[0];
    w[1] = centre[1] - o[1];
    w[2] = centre[2] - o[2];
    t = w[0] * d[0] + w[1] * d[1] + w[2] * d[2];
    if (t < -r || t > ROOM_REACH + r)
        return 0;
    if (t < 0.0f)
        t = 0.0f;
    else if (t > ROOM_REACH)
        t = ROOM_REACH;
    x = w[0] - d[0] * t;
    y = w[1] - d[1] * t;
    z = w[2] - d[2] * t;
    return x * x + y * y + z * z <= r * r;
}

/* The nearest hit along the ray within ROOM_REACH among the groups drawn from sector s, or -1. */
static float room_Cast(const RoomSector *s, const RoomMesh *mesh, const float *o, const float *d)
{
    float best = -1.0f;
    unsigned int i, g, l, f;

    for (i = 0; i < s->displayCount; i++) {
        const RoomSector *t = s->displayList[i];

        for (g = 0; g < t->numGroups; g++) {
            const RoomGroup *grp = &t->groups[g];

            if (!room_Near(o, d, grp->pos, grp->radius))
                continue;
            for (l = 0; l < grp->numLists; l++) {
                const RoomFaceList *fl = &grp->lists[l];

                unsigned int n = fl->count & 0xFFFF;

                for (f = 0; f < n; f++) {
                    const RoomFace *face = &fl->faces[f];
                    float h;

                    if (!room_Near(o, d, face->centre, face->radius))
                        continue;
                    if (face->c[0][0] >= mesh->numVerts || face->c[1][0] >= mesh->numVerts
                        || face->c[2][0] >= mesh->numVerts)
                        continue;
                    h = room_Hit(o, d, mesh->verts[face->c[0][0]].pos, mesh->verts[face->c[1][0]].pos,
                                 mesh->verts[face->c[2][0]].pos);
                    if (h > 0.0f && h <= ROOM_REACH && (best < 0.0f || h < best))
                        best = h;
                }
            }
        }
    }
    return best;
}

/* The lowest surface of s's own mesh groups straight below (x, z): 1 and *low, or 0. */
static int room_GroundIn(const RoomSector *s, const RoomMesh *mesh, float x, float z, float *low)
{
    const float top = 1.0e6f, down[3] = { 0.0f, -1.0f, 0.0f };
    float o[3];
    unsigned int g, l, f;
    int found = 0;

    o[0] = x;
    o[1] = top;
    o[2] = z;
    for (g = 0; g < s->numGroups; g++) {
        const RoomGroup *grp = &s->groups[g];
        float gx = grp->pos[0] - x, gz = grp->pos[2] - z;

        if (gx * gx + gz * gz > grp->radius * grp->radius)
            continue;
        for (l = 0; l < grp->numLists; l++) {
            const RoomFaceList *fl = &grp->lists[l];
            unsigned int n = fl->count & 0xFFFF;

            for (f = 0; f < n; f++) {
                const RoomFace *face = &fl->faces[f];
                float fx = face->centre[0] - x, fz = face->centre[2] - z, h;

                if (fx * fx + fz * fz > face->radius * face->radius)
                    continue;
                if (face->c[0][0] >= mesh->numVerts || face->c[1][0] >= mesh->numVerts
                    || face->c[2][0] >= mesh->numVerts)
                    continue;
                h = room_Hit(o, down, mesh->verts[face->c[0][0]].pos, mesh->verts[face->c[1][0]].pos,
                             mesh->verts[face->c[2][0]].pos);
                if (h > 0.0f && (!found || top - h < *low)) {
                    *low = top - h;
                    found = 1;
                }
            }
        }
    }
    return found;
}

int port_RoomGround(const void *worldMesh, const char *sector, float x, float z, float *y)
{
    const RoomSector *s = (const RoomSector *)sector;
    const RoomMesh *mesh = (const RoomMesh *)worldMesh;
    float low = 0.0f, h;
    unsigned int i;
    int found;

    found = room_GroundIn(s, mesh, x, z, &low);
    for (i = 0; !found && i < s->displayCount; i++) {
        if (room_GroundIn(s->displayList[i], mesh, x, z, &h) && (!found || h < low)) {
            low = h;
            found = 1;
        }
    }
    if (found)
        *y = low;
    return found;
}

static void room_Measure(const PortRoomWorld *w, const char *sector, RoomInfo *info)
{
    const RoomSector *s = (const RoomSector *)sector;
    const RoomMesh *mesh = (const RoomMesh *)w->mesh;
    float o[PORT_ROOM_MAX_SAMPLES][3], dist = 0.0f;
    int up = 0, mid = 0, low = 0, hits = 0, k, r, n;

    n = w->samples(sector, o);
    if (n > PORT_ROOM_MAX_SAMPLES)
        n = PORT_ROOM_MAX_SAMPLES;
    for (k = 0; k < n; k++) {
        for (r = 0; r < ROOM_RAYS; r++) {
            float h = room_Cast(s, mesh, o[k], s_dirs[r]);

            if (h < 0.0f)
                continue;
            if (r == 0)
                up++;
            else if (r < ROOM_UP_RAYS)
                mid++;
            else
                low++;
            hits++;
            dist += h;
        }
    }
    if (n > 0) {
        info->up = (float)up / n;
        info->mid = (float)mid / (n * (ROOM_UP_RAYS - 1));
        info->low = (float)low / (n * ROOM_LOW_RAYS);
    }
    info->distance = hits ? dist / hits : 0.0f;
    info->done = 1;
}

void port_RoomTick(const PortRoomWorld *w)
{
    const char *s = w->camera;
    float enclosure = 0.0f, distance = 0.0f;
    int index = -1;

    if (!s_dirs[0][1])
        room_Dirs();
    if (!w->sectors || !w->mesh || !w->size) {
        s = NULL;
    } else if (s_infoFor != w->sectors || s_infoCount != w->count) {
        free(s_info);
        s_info = (RoomInfo *)calloc(w->count ? w->count : 1, sizeof(RoomInfo));
        s_infoFor = s_info ? w->sectors : NULL;
        s_infoCount = s_info ? w->count : 0;
    }
    if (s && s_info && s >= w->sectors && s < w->sectors + (size_t)s_infoCount * w->size
        && (size_t)(s - w->sectors) % w->size == 0) {
        RoomInfo *info;

        index = (int)((size_t)(s - w->sectors) / w->size);
        info = &s_info[index];
        if (!info->done)
            room_Measure(w, s, info);
        enclosure = 0.6f * info->up + 0.25f * info->mid + 0.15f * info->low;
        distance = info->distance;
    }
    s_enclosure += (enclosure - s_enclosure) * ROOM_SMOOTH;
    if (distance > 0.0f)  /* kept while open: the reverb's size doesn't matter there */
        s_distance = s_distance > 0.0f ? s_distance + (distance - s_distance) * ROOM_SMOOTH : distance;
    port_SndRoom(s_enclosure, s_distance);
    if (s_log) {
        if (index >= 0) {
            fprintf(s_log, "%u %d up %.2f mid %.2f low %.2f dist %.0f -> enclosure %.3f distance %.0f", s_tick,
                    index, s_info[index].up, s_info[index].mid, s_info[index].low, s_info[index].distance,
                    s_enclosure, s_distance);
            if (w->logTail)
                w->logTail(s_log, s);
            fputc('\n', s_log);
        } else {
            fprintf(s_log, "%u - -> enclosure %.3f distance %.0f\n", s_tick, s_enclosure, s_distance);
        }
        fflush(s_log);
    }
    s_tick++;
}
