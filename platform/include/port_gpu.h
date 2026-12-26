/* port_gpu.h - the GPU backend (platform/gl_sdl.c) as each game's d3d_port.c sees it
 * (port_hydro/glue/, port_offroad/glue/; docs/engine.md).
 *
 * This is the layer Hydro's Direct3D 7 driver (its src/d3d.c) drew through: screen-space
 * triangles in D3DTLVERTEX form, a small render state, 16-bit textures in numbered slots, and a
 * 640x480 frame the game can lock to read or write; and, for Offroad's Direct3D 9 renderer, meshes
 * kept on the GPU and drawn with a world matrix, the view and fixed-function lights (port_GpuMesh*).
 * Each d3d_port.c keeps its original's game-facing logic and calls these; a backend (OpenGL 3.3 now,
 * Vulkan later) draws.
 *
 * Shared by both sides, so every function carries its convention: Hydro's glue is compiled with the
 * fastcall default, Offroad's and platform/ with the normal one.
 */
#ifndef PORT_GPU_H
#define PORT_GPU_H

/* The backend's texture slots, 0 being "no texture": room for each game's own table (Hydro's d3d.c
   has 0x400, Offroad's xbox_d3d.cpp 0x1000, put one up as slot id + 1). */
#define PORT_GPU_MAX_TEXTURES 0x1001

/* d3d.c's D3DTLVERTEX, as render.c fills it and d3d_FlushTriangles finishes it: screen x and y in
   pixels (pixel centres on integers, as in Direct3D), z for the depth buffer (0..1), 1/w,
   colour and specular as D3DCOLOR (0xAARRGGBB), texture coordinates. */
typedef struct PortGpuVertex {
    float sx, sy, sz, rhw;
    unsigned int colour;
    unsigned int specular;
    float tu, tv;
} PortGpuVertex;

/* Comparison functions, in d3d.c's g_d3dCmpFunc order. */
enum { PORT_CMP_NEVER, PORT_CMP_LESS, PORT_CMP_EQUAL, PORT_CMP_LEQUAL, PORT_CMP_GREATER,
       PORT_CMP_NOTEQUAL, PORT_CMP_GEQUAL, PORT_CMP_ALWAYS };

/* Blend modes, in d3d.c's g_d3dSrcBlend/g_d3dDestBlend order (blending is always on):
   0 SRCALPHA/INVSRCALPHA, 1 ONE/ONE, 2 ZERO/INVSRCCOLOR, 3 DESTCOLOR/ZERO. */

typedef struct PortGpuState {
    int texture;       /* slot, 0 = none (samples as white) */
    int blend;         /* 0-3, above */
    int wrap;          /* 1 = repeat, 0 = clamp, 2 = transparent black outside 0-1 */
    int filter;        /* 1 = bilinear, 0 = point */
    int modulate;      /* 1 = texture x diffuse (colour and alpha), 0 = texture only */
    int fog;           /* 1 = table fog: linear in eye depth (1/rhw) from fogStart to fogEnd;
                          2 = the arcade's Glide table fog: fogTable's densities by eye depth */
    unsigned int fogColour;  /* 0xRRGGBB */
    float fogStart, fogEnd;
    /* fog 2: grFogTable's 64 densities (0-255), entry i at eye depth guFogTableIndexToW(i) =
       2^(3 + i/4) / (8 - i%4), from 1 to 52429, interpolated between entries as the Voodoo did;
       the first below 1 and the last past the end */
    unsigned char fogTable[64];
    int alphaTest;
    int alphaFunc;     /* PORT_CMP_* against alphaRef (0-255) */
    int alphaRef;
    int zEnable;
    int zWrite;
    int zFunc;         /* PORT_CMP_* */
    int texture2;      /* the port's own, --fps: a slot mixed in by mix (0 = none): a texture */
    float mix;         /* flipbook's next frame, cross-faded between steps (d3d_port.c) */
    int twin;          /* the port's own: the arcade's waterfall sheet, the texture sampled twice (at
                          the vertices' u, v and at port_GpuSetUV2's), colours multiplied and alphas
                          added, as its Voodoo2's two texture units combined (waterfall.c) */
    int depthBias;     /* the port's own: the depth pulled 1/1024 toward the eye, for the decals
                          on the arcade's models (material flag 0x40; hqtex.c's port_ArcadeDecal),
                          which the arcade drew with grDepthBiasLevel and the PC never biases */
    /* For games drawn through Direct3D 9's states (Offroad's d3d_port.c); 0 in each is Hydro's way. */
    int cull;          /* PORT_CULL_*: which triangles are dropped, by their winding on the screen */
    int alphaVertex;   /* 1: the alpha is the vertex colour's alone, the texture's unused
                          (D3DTSS_ALPHAOP SELECTARG1 with DIFFUSE) */
    int colourAdd;     /* 1: the colour is the texture's plus constant, the vertex colour unused
                          (D3DTOP_ADD with TFACTOR) */
    unsigned int constant;  /* 0xRRGGBB, for colourAdd (D3DRS_TEXTUREFACTOR) */
    int opaque;        /* 1: no blending (D3DRS_ALPHABLENDENABLE off); blend is then unused */
    int zBuffer;       /* 1: the depth tested and written is the vertices' sz (Direct3D's z-buffer);
                          0: 1/rhw, the w-buffer Hydro's arcade had */
    int sphere;        /* 1, a mesh's: the colour is texture2's (0: white) where the normal points, as a
                          picture of all round (u, v = half the view's normal + a half), x the lit colour
                          x texture's alpha: a pass added over the mesh (port_offroad's truck_port.c) */
    float water;       /* above 0, a mesh's: water, the last port_GpuMirror's picture under it by this much (0-1) */
} PortGpuState;

#define PORT_CULL_NONE 0
#define PORT_CULL_CW 1     /* D3DCULL_CW: clockwise on the screen (y down) */
#define PORT_CULL_CCW 2    /* D3DCULL_CCW */

/* 1 if the backend came up, drawing a width x height frame in the game's window. */
int __cdecl port_GpuInit(int width, int height);
void __cdecl port_GpuShutdown(void);

/* colour 0xRRGGBB, or -1 to keep it; depth to the far plane if depth. */
void __cdecl port_GpuClear(unsigned int colour, int depth);
void __cdecl port_GpuSetState(const PortGpuState *state);
void __cdecl port_GpuDrawTriangles(const PortGpuVertex *v, int count);  /* count vertices */
/* 1: what is drawn from here isn't to be seen (Offroad's steps, with frames drawn between them), so clears
   and draws do nothing; textures and meshes are still made. 0: drawn again. */
void __cdecl port_GpuSkip(int on);
/* With the state's twin: the second u, v of each of the next draw's count vertices (2 floats each),
   before port_GpuDrawTriangles. */
void __cdecl port_GpuSetUV2(const float *uv2, int count);

/* Textures in d3d.c's slots. Pixels are 16-bit, rows pitch bytes apart: ARGB1555, or ARGB4444
   when argb4444. */
int __cdecl port_GpuCreateTexture(int slot, int w, int h);  /* 1 if created */
void __cdecl port_GpuFreeTexture(int slot);
void __cdecl port_GpuUploadTexture(int slot, const unsigned short *pixels, int pitch, int argb4444);
/* A replacement image for a slot (hqtex.c): w x h texels, 0xAARRGGBB, rows packed. The slot
   takes that size until the next port_GpuCreateTexture. 1 if uploaded. */
int __cdecl port_GpuUploadTextureARGB(int slot, const unsigned int *texels, int w, int h);
/* The port's own: every upload also makes the texture's whole mip chain (alpha-weighted 2x2
   boxes). The mipmaps setting has the game's bilinear sampling use it (trilinear), the aniso
   setting adds anisotropic filtering (0 off, 2-16, clamped to the driver's); both at once. */
/* port_GpuWriteFrame for a picture upscaled by scale (2 or 3, fsr.c): the rectangle ux, uy,
   uw, uh of argb, the frame at scale times its size (rows scale times its width apart), goes up
   (nothing if argb is NULL), and the rectangle x, y, w, h is drawn; both in the frame's pixels */
void __cdecl port_GpuWriteFrameHi(const unsigned int *argb, int scale, int ux, int uy, int uw, int uh, int x,
                                  int y, int w, int h);
void __cdecl port_GpuSetMipmaps(int on);
void __cdecl port_GpuSetAniso(int n);
/* The scale-filter setting: how port_GpuPresent enlarges the picture drawn to the window. 0 (the
   default) bilinear; 1 sharp-bilinear: its pixels stay sharp and even at any size. Nothing else is
   filtered by it, and a picture the window's size or larger is presented the same either way. At once. */
void __cdecl port_GpuSetScaleFilter(int sharp);

/* The 3D scene is finished and what follows is the HUD (d3d_port.c's port_SceneDone, from
   race_Draw): the post-process anti-aliasing (--aa) runs over the frame now, so the HUD is drawn
   over it untouched. Nothing without --aa. */
void __cdecl port_GpuSceneDone(void);

/* The frame as 16-bit RGB565, top row first, rows pitch bytes apart: read it into pixels (scaled
   down from the resolution drawn at, if that is larger), or draw the w x h rectangle at x, y of
   pixels (the whole frame) over it (scaled up). */
void __cdecl port_GpuReadFrame(unsigned short *pixels, int pitch);
void __cdecl port_GpuWriteFrame(const unsigned short *pixels, int pitch, int x, int y, int w, int h);

/* The depth drawn at x, y of the 640x480 frame (top row 0; a point off it reads the nearest edge),
   from 0 near to 1 where nothing has been drawn since the clear; -1 with no GPU. */
float __cdecl port_GpuReadDepth(float x, float y);
/* The same without waiting for the GPU: the read is started now (if issue) and the newest of
   slot's earlier reads that has arrived is returned, usually the last frame's; -1 before any has.
   Each slot is one place a frame reads (0-7: the frame's first read, second, ...). */
float __cdecl port_GpuReadDepthLater(int slot, float x, float y, int issue);

/* Meshes: vertex buffers kept on the GPU, drawn through Direct3D 9's fixed-function transform and
   lighting (Offroad's xbox_d3d.cpp drew its packs so). A mesh vertex is Direct3D's FVF
   XYZ | NORMAL | DIFFUSE | TEX1, 0x24 bytes. */
typedef struct PortGpuMeshVertex {
    float x, y, z;
    float nx, ny, nz;
    unsigned int colour;  /* D3DCOLOR 0xAARRGGBB: the diffuse material (D3DMCS_COLOR1) */
    float u, v;
} PortGpuMeshVertex;

/* A handle (above 0), or 0 if it couldn't be made. Update replaces its vertices (a shadow's, each
   frame). */
int __cdecl port_GpuMeshCreate(const PortGpuMeshVertex *v, int count);
void __cdecl port_GpuMeshUpdate(int mesh, const PortGpuMeshVertex *v, int count);
void __cdecl port_GpuMeshFree(int mesh);

#define PORT_GPU_MAX_LIGHTS 8

/* A Direct3D point light: within range of it, its colour x N.L / (att[0] + att[1] d + att[2] d^2),
   N the transformed normal (not normalised, as D3DRS_NORMALIZENORMALS off), L the unit vector to
   the light; nothing beyond range. Position in world space. */
typedef struct PortGpuLight {
    float pos[3];
    float colour[3];
    float range;
    float att[3];
} PortGpuLight;

/* How a mesh is placed and lit. Matrices as Direct3D's, for row vectors: a vertex goes to
   v x world x view x proj, and proj's z / w is the depth (0 near, 1 far), tested as the z-buffer.
   The viewport is the whole 640x480 frame. The lit colour is ambient + the vertex colour x the
   lights, clamped to 0-1 (an ambient material of white, no specular, no emissive); its alpha is the
   vertex colour's. The state's fog (1, linear) goes by the eye depth, w. */
typedef struct PortGpuMeshState {
    float world[4][4], view[4][4], proj[4][4];
    float ambient[3];  /* D3DRS_AMBIENT, 0-1 */
    int lights;        /* how many of light[] are on */
    int weights;       /* 1: the lit colour is ambient x the vertex colour, unclamped by any light: a light
                          the vertices take each by its own share */
    PortGpuLight light[PORT_GPU_MAX_LIGHTS];
} PortGpuMeshState;

/* count vertices of mesh from first, as a triangle list or (strip) a strip, with the last
   port_GpuSetState's texture, blend, tests and fog. */
void __cdecl port_GpuDrawMesh(int mesh, int strip, int first, int count, const PortGpuMeshState *m);

/* Reflections in level water, as Hydro Thunder's. While kept (on), the frame's meshes are remembered as they are
   drawn, until it is presented or its depth cleared. port_GpuMirror draws them again mirrored in the plane (a, b, c, d:
   ax + by + cz + d = 0 in the world, a, b, c of length 1), what is above it only, each vertex moved on the screen as
   the game's reflection warp did at steps (its frame count), into a picture of its own, and of it only what the water's
   mesh, to be drawn next with m, covers: 1 if there is one, for the state's water; 0 when the mesh is off the screen, or
   was hidden when last drawn. Meshes that don't write their depth (a sky, shadows) and screen triangles (smoke, glows)
   aren't in it. */
void __cdecl port_GpuMirrorKeep(int on);
int __cdecl port_GpuMirror(const float plane[4], int mesh, const PortGpuMeshState *m, float steps);

/* Show the frame in the window. */
void __cdecl port_GpuPresent(void);
/* A point in the window (SDL's window coordinates, as its mouse events give them) as a point in
   the frame (the game's coordinates, port_GpuInit's width and height), through the present's
   letterbox; and back. Outside the picture gives a point outside the frame. */
void __cdecl port_GpuWindowToFrame(int wx, int wy, int *fx, int *fy);
void __cdecl port_GpuFrameToWindow(int fx, int fy, int *wx, int *wy);

/* Widescreen (--aspect). port_GpuWideExtra: the game pixels the player's aspect adds on each side
   of the 640x480 frame (0 at 4:3). port_GpuSetWide: the game's 3D view now reaches that far
   (d3d_port.c's port_WideSync); triangles may then lie from -wide to 640 + wide, and the target
   takes that shape at the next present. Frame reads and writes stay the middle 640x480. */
float __cdecl port_GpuWideExtra(void);
void __cdecl port_GpuSetWide(float wide);
/* Before a picture that is presented once and held (statemgr_ShowTitle): the target takes its
   shape now rather than at the next present, and is cleared to black, sides included. */
void __cdecl port_GpuPictureStart(void);
/* That picture, once drawn and while held: port_GpuPictureShow presents it and waits for the GPU
   to have it; port_GpuPictureKeep, from the texture uploads of the load meanwhile, does so every
   15 ms; port_GpuPictureEnd stops that and returns the longest time without a present, in ms. */
void __cdecl port_GpuPictureShow(void);
void __cdecl port_GpuPictureKeep(void);
unsigned int __cdecl port_GpuPictureEnd(void);

/* d3d_port.c, once a frame from win_sdl.c's message loop: widen or narrow the game's 3D view
   (viewport.c, sky.c under PORT) and the GPU's frame to the aspect asked for. g_portWide is the width added on each side. */
extern float g_portWide;
void __cdecl port_WideSync(void);

/* The HUD at the edges of a widescreen view: game code sets g_portHudShift around a HUD element
   that belongs to a side (PORT_HUD_LEFT/RIGHT, PORT_HUD_CENTRE after it), and every triangle
   handed out meanwhile (d3d_AllocTriangle), and text queued (text.c's text_PrintStr), is moved
   across by it. 0 at 4:3. */
extern float g_portHudShift;
#define PORT_HUD_LEFT() (g_portHudShift = -g_portWide)
#define PORT_HUD_RIGHT() (g_portHudShift = g_portWide)
#define PORT_HUD_CENTRE() (g_portHudShift = 0.0f)

/* win_sdl.c: d3d.c's d3d_SetFullscreen. The Direct3D mode asks for full screen (on = 1) when it
   starts and for the window back (0) when it shuts down; the player's choice (--window,
   --fullscreen, Alt+Enter) overrides it. Full screen is the desktop's mode, the frame scaled to
   fit with its aspect kept, rather than a 640x480 display mode. */
void __cdecl port_SetFullscreen(int on);

#endif
