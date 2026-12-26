/* gl_sdl.c - the OpenGL 3.3 core backend behind port_gpu.h (DECOMP_PLAN.md, Phase 6: OpenGL is
 * the fallback renderer, Vulkan the main one; this one came first to prove the interface).
 *
 * It draws what the original's Direct3D 7 driver drew, the way the fixed-function pipeline of the
 * time did:
 *   - Screen-space vertices (D3DTLVERTEX): pixel centres on integer coordinates, z for the depth
 *     buffer, 1/w for perspective-correct texture and colour interpolation.
 *   - One texture stage: texture x diffuse (colour and alpha) when modulating, else the texture
 *     alone; no texture samples as white. Specular is off, as d3d.c sets it, but for the
 *     highlights setting's colour (glide.c), added after the texture stage, before the fog.
 *   - The alpha test (D3D's compare against a 0-255 reference) and table fog, linear in eye
 *     depth between the start and end, in the fragment shader.
 *   - The blend modes and depth test from port_gpu.h; blending is always on (d3d.c enables it once).
 * The game draws in a width x height frame (640x480: its coordinates), into an off-screen target
 * (RGBA8 with a 24-bit depth buffer) of the resolution the player chose (--resolution,
 * port_GpuSetResolution): 640x480 by default, as the original, or larger, the 4:3 frame fitted
 * into the size asked for, or "native", fitted into the window and following it when it is resized.
 * Only the target's size changes: the vertex shader maps the frame's pixel coordinates to clip
 * space whatever it is, so the same triangles cover more pixels. The game reads and writes the
 * frame as 640x480 RGB565 (port_GpuReadFrame/WriteFrame): a read is the target scaled down to it,
 * and a write draws only the rectangle the game changed over the target, scaled up, so a panel
 * blitted over a picture leaves the rest at full resolution. port_GpuPresent scales the target
 * into the window, keeping its aspect; enlarged, with bilinear filtering or sharp-bilinear (the
 * scale-filter setting, port_GpuSetScaleFilter).
 * Widescreen (--aspect, port_GpuSetWide): the target is wider than 4:3 by as many game pixels on
 * each side as d3d_port.c's port_WideSync has widened the game's 3D view (viewport.c, under PORT);
 * the vertex shader maps x from -wide to 640 + wide, so the HUD and the game's pictures, drawn in
 * 0-640, stay in the middle, and frame reads and writes are of those middle 640 columns.
 *
 * Anti-aliasing (--aa smaa, port_GpuSetAA): SMAA 1x (Jimenez et al.; the authors' reference shader
 * and lookup textures, fetched by the build into smaa_data.h) runs over the race's 3D scene when
 * it is finished (port_GpuSceneDone, from race_Draw before the HUD), and the result replaces the
 * target's colour, so the HUD, the lens flare and the fades are drawn over it sharp. Screens
 * without that call (the front end, the loading pictures) are left alone. It works on the target
 * at the resolution drawn at, so it adds to --resolution. Luma edge detection, in the game's
 * gamma space (the target isn't sRGB).
 *
 * The window is created for OpenGL (win_sdl.c); the context is made current before drawing. GL
 * entry points are loaded through SDL_GL_GetProcAddress; the GL types and enums come from SDL's
 * SDL_opengl.h, fetched with SDL by the build.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port_sdl.h"
#include <SDL_opengl.h>

#include "port_gpu.h"
#include "smaa_data.h"  /* s_smaaSource, areaTexBytes, searchTexBytes (cmake/deps.cmake) */

/* The GL functions used, loaded at init. */
#define GL_FUNCS(X) \
    X(void, Enable, (GLenum cap)) \
    X(void, Finish, (void)) \
    X(void, Disable, (GLenum cap)) \
    X(void, BlendFunc, (GLenum s, GLenum d)) \
    X(void, DepthFunc, (GLenum f)) \
    X(void, DepthMask, (GLboolean m)) \
    X(void, Viewport, (GLint x, GLint y, GLsizei w, GLsizei h)) \
    X(void, ClearColor, (GLfloat r, GLfloat g, GLfloat b, GLfloat a)) \
    X(void, ClearDepth, (GLdouble d)) \
    X(void, Clear, (GLbitfield mask)) \
    X(void, PixelStorei, (GLenum p, GLint v)) \
    X(void, ReadPixels, (GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *p)) \
    X(void, GenTextures, (GLsizei n, GLuint *t)) \
    X(void, DeleteTextures, (GLsizei n, const GLuint *t)) \
    X(void, BindTexture, (GLenum target, GLuint t)) \
    X(void, TexImage2D, (GLenum target, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint border, GLenum f, GLenum t, const void *p)) \
    X(void, TexSubImage2D, (GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, const void *p)) \
    X(void, TexParameteri, (GLenum target, GLenum p, GLint v)) \
    X(void, DrawArrays, (GLenum mode, GLint first, GLsizei count)) \
    X(const GLubyte *, GetString, (GLenum name)) \
    X(GLenum, GetError, (void)) \
    X(void, ActiveTexture, (GLenum unit)) \
    X(void, GenBuffers, (GLsizei n, GLuint *b)) \
    X(void, DeleteBuffers, (GLsizei n, const GLuint *b)) \
    X(void, BindBuffer, (GLenum target, GLuint b)) \
    X(void, BufferData, (GLenum target, GLsizeiptr size, const void *data, GLenum usage)) \
    X(void, GenVertexArrays, (GLsizei n, GLuint *a)) \
    X(void, DeleteVertexArrays, (GLsizei n, const GLuint *a)) \
    X(void, BindVertexArray, (GLuint a)) \
    X(void, EnableVertexAttribArray, (GLuint i)) \
    X(void, DisableVertexAttribArray, (GLuint i)) \
    X(void, VertexAttrib2f, (GLuint i, GLfloat x, GLfloat y)) \
    X(void, VertexAttribPointer, (GLuint i, GLint size, GLenum t, GLboolean norm, GLsizei stride, const void *p)) \
    X(GLuint, CreateShader, (GLenum type)) \
    X(void, ShaderSource, (GLuint s, GLsizei n, const GLchar *const *src, const GLint *len)) \
    X(void, CompileShader, (GLuint s)) \
    X(void, GetShaderiv, (GLuint s, GLenum p, GLint *v)) \
    X(void, GetShaderInfoLog, (GLuint s, GLsizei n, GLsizei *len, GLchar *log)) \
    X(void, DeleteShader, (GLuint s)) \
    X(GLuint, CreateProgram, (void)) \
    X(void, AttachShader, (GLuint p, GLuint s)) \
    X(void, BindAttribLocation, (GLuint p, GLuint i, const GLchar *name)) \
    X(void, LinkProgram, (GLuint p)) \
    X(void, GetProgramiv, (GLuint p, GLenum q, GLint *v)) \
    X(void, GetProgramInfoLog, (GLuint p, GLsizei n, GLsizei *len, GLchar *log)) \
    X(void, DeleteProgram, (GLuint p)) \
    X(void, UseProgram, (GLuint p)) \
    X(GLint, GetUniformLocation, (GLuint p, const GLchar *name)) \
    X(void, Uniform1i, (GLint l, GLint v)) \
    X(void, Uniform1f, (GLint l, GLfloat v)) \
    X(void, Uniform1fv, (GLint l, GLsizei n, const GLfloat *v)) \
    X(void, Uniform2f, (GLint l, GLfloat a, GLfloat b)) \
    X(void, Uniform3f, (GLint l, GLfloat a, GLfloat b, GLfloat c)) \
    X(void, Uniform4f, (GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d)) \
    X(void, Uniform3fv, (GLint l, GLsizei n, const GLfloat *v)) \
    X(void, UniformMatrix3fv, (GLint l, GLsizei n, GLboolean t, const GLfloat *v)) \
    X(void, UniformMatrix4fv, (GLint l, GLsizei n, GLboolean t, const GLfloat *v)) \
    X(void, CullFace, (GLenum m)) \
    X(void, GetIntegerv, (GLenum p, GLint *v)) \
    X(void, GenFramebuffers, (GLsizei n, GLuint *f)) \
    X(void, DeleteFramebuffers, (GLsizei n, const GLuint *f)) \
    X(void, BindFramebuffer, (GLenum target, GLuint f)) \
    X(void, FramebufferTexture2D, (GLenum target, GLenum att, GLenum textarget, GLuint t, GLint level)) \
    X(void, FramebufferRenderbuffer, (GLenum target, GLenum att, GLenum rbtarget, GLuint rb)) \
    X(GLenum, CheckFramebufferStatus, (GLenum target)) \
    X(void, GenRenderbuffers, (GLsizei n, GLuint *r)) \
    X(void, DeleteRenderbuffers, (GLsizei n, const GLuint *r)) \
    X(void, BindRenderbuffer, (GLenum target, GLuint r)) \
    X(void, RenderbufferStorage, (GLenum target, GLenum fmt, GLsizei w, GLsizei h)) \
    X(void, BlitFramebuffer, (GLint sx0, GLint sy0, GLint sx1, GLint sy1, GLint dx0, GLint dy0, GLint dx1, GLint dy1, GLbitfield mask, GLenum filter)) \
    X(void, GenSamplers, (GLsizei n, GLuint *s)) \
    X(void, DeleteSamplers, (GLsizei n, const GLuint *s)) \
    X(void, BindSampler, (GLuint unit, GLuint s)) \
    X(void, SamplerParameteri, (GLuint s, GLenum p, GLint v)) \
    X(void, SamplerParameterf, (GLuint s, GLenum p, GLfloat v)) \
    X(void, SamplerParameterfv, (GLuint s, GLenum p, const GLfloat *v)) \
    X(void, GetFloatv, (GLenum p, GLfloat *v)) \
    X(void, GenQueries, (GLsizei n, GLuint *q)) \
    X(void, DeleteQueries, (GLsizei n, const GLuint *q)) \
    X(void, BeginQuery, (GLenum target, GLuint q)) \
    X(void, EndQuery, (GLenum target)) \
    X(void, GetQueryObjectuiv, (GLuint q, GLenum p, GLuint *v)) \
    X(void, Scissor, (GLint x, GLint y, GLsizei w, GLsizei h)) \
    X(GLsync, FenceSync, (GLenum cond, GLbitfield flags)) \
    X(GLenum, ClientWaitSync, (GLsync sync, GLbitfield flags, GLuint64 timeout)) \
    X(void, DeleteSync, (GLsync sync)) \
    X(void, GetBufferSubData, (GLenum target, GLintptr offset, GLsizeiptr size, void *data))

#define GL_DECLARE(ret, name, args) ret(APIENTRY *name) args;
static struct {
    GL_FUNCS(GL_DECLARE)
} gl;
#undef GL_DECLARE

static void gl_depthFree(void);

static SDL_GLContext s_ctx;
static int s_width, s_height;  /* the frame: the game's coordinates */
static int s_tw, s_th;         /* the target: the resolution drawn at */
static int s_resNative;        /* --resolution native: the target follows the window */
static int s_resW = 640, s_resH = 480;  /* otherwise the size the frame is fitted into */
static double s_resScale = 1.0;         /* or with "Nx", N times the frame (0 for WxH) */
/* --aspect: the picture's shape. 0 is the original 4:3; a fixed aspect (width / height); or
   s_aspectAuto, the window's. The game's frame stays 640x480 in its coordinates; a wider aspect
   adds s_wide game pixels on each side of it (port_GpuSetWide, from d3d_port.c's port_WideSync,
   which widens the game's 3D view by as much), so the target is s_fw x s_height of them. */
static float s_aspect;
static int s_aspectAuto;
static float s_wide;            /* game pixels added on each side; 0 at 4:3 */
static float s_fw = 640.0f;     /* the frame's width with them */
static GLuint s_readFbo, s_readTex;     /* the target scaled down to the frame, for reads */
static GLint u_rect, u_span;
static GLuint s_fbo, s_fboColour, s_fboDepth;
static GLuint s_vao, s_vbo, s_blitVao; GLuint s_vbo2;          /* the twin draw's second u, v (port_GpuSetUV2) */ const float *s_uv2;     /* for the next draw, or NULL */ int s_uv2Count;
static GLuint s_prog, s_blitProg;
/* The scale-filter setting: the target enlarged into the window sharp-bilinear (gl_presentSharp)
   rather than bilinear. Its program is made when first needed; s_sharpTried: it was, or failed. */
static int s_sharp, s_sharpTried;
static GLuint s_sharpProg;
static GLint u_sharpAt, u_sharpStep;
/* The fragment shader's uniforms, in each program that has it: the screen triangles' (s_prog) and
   the meshes' (s_meshProg). */
typedef struct FsUniforms {
    GLint hasTex, modulate, fog, fogColour, fogStart, fogEnd, fogTable, alphaTest, alphaFunc, alphaRef,
        mix, twin, sphere, water, depthMul, alphaVertex, colourAdd, constant, zBuffer;
    unsigned char fogTableSent[64];  /* fog 2's densities (port_gpu.h), as last sent */
    int fogTableValid;
} FsUniforms;
static FsUniforms s_fsMain, s_fsMesh;
static GLint u_scale, u_offset;
/* the meshes (port_GpuDrawMesh): their program and its own uniforms, and each mesh's buffer and
   vertex count, by handle - 1 */
static GLuint s_meshProg, s_meshVao;
static GLint u_meshScale, u_meshOffset, u_meshHalf, u_meshWorldView, u_meshNormal, u_meshProj, u_meshAmbient,
    u_meshClip, u_meshWarp, u_meshWarpAngle, u_meshLights, u_meshWeights, u_meshLightPos, u_meshLightColour, u_meshLightRange, u_meshLightAtt;
static GLuint *s_meshBuf;
static unsigned int s_meshUpdates;  /* port_GpuMeshUpdate's calls; and each mesh's last (port_GpuMirror) */
static unsigned int *s_meshUpdated;
static float (*s_meshBox)[6];       /* each mesh's least and greatest x, y, z */
static void mesh_Box(int i, const PortGpuMeshVertex *v, int count);
static int s_meshCap;
static GLuint s_samplers[6];  /* wrap * 2 + filter (wrap 2: transparent border) */
/* The port's own: mipmaps and anisotropic filtering for the bilinear samplers (the mipmaps and
   aniso settings, port_GpuSetMipmaps and port_GpuSetAniso). Every texture gets its whole mip
   chain at upload (gl_uploadMips), so both apply at once. */
static int s_mipmaps;
static int s_aniso;              /* 0 off, else 2-16 */
static float s_anisoMax;         /* the driver's limit; 0 if it can't */
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY 0x84FF
static void gl_applySamplers(void);
static void gl_applyState(FsUniforms *u, const PortGpuState *s, int zBuffer);
static GLuint s_white;
static GLuint s_frameTex;     /* the frame written by the game (port_GpuWriteFrame) */
static GLuint s_tex[PORT_GPU_MAX_TEXTURES];
static unsigned short s_texW[PORT_GPU_MAX_TEXTURES], s_texH[PORT_GPU_MAX_TEXTURES];
static unsigned short *s_scratch;  /* width x height, for frame reads and writes */
static PortGpuState s_state;
static char s_name[160];

/* SMAA: --aa, 0 off or the preset 1-4 (low, medium, high, ultra); the three passes' programs,
   the lookup textures, and the edges, weights and result at the target's size, each with its
   framebuffer. */
static int s_aa;
static int s_aaBuilt;    /* the preset SMAA's programs were built for */
static int s_changed;   /* the Esc menu changed --aa or --resolution: applied at the next present */
static int s_vsync;     /* --fps vsync: present waits for the display */
static int s_smaaOk;
static GLuint s_smaaProg[3];
static GLint u_smaaMetrics[3];
static GLuint s_smaaArea, s_smaaSearch;
static GLuint s_smaaTex[3], s_smaaFbo[3];
enum { SMAA_EDGES, SMAA_WEIGHTS, SMAA_OUT };

/* --fps vsync: each present waits for the display's next refresh */
void port_GpuSetVsync(int on)
{
    s_vsync = on != 0;
}

/* --aa off | smaa | smaa-low | smaa-medium | smaa-high | smaa-ultra (smaa is smaa-high). 0 if
   it isn't one of those. */
int port_GpuSetAA(const char *spec)
{
    static const char *const names[] = { "off", "smaa-low", "smaa-medium", "smaa-high", "smaa-ultra" };
    int i;

    if (!strcmp(spec, "smaa")) {
        s_aa = 3;
        s_changed = 1;
        return 1;
    }
    for (i = 0; i < 5; i++) {
        if (!strcmp(spec, names[i])) {
            s_aa = i;
            s_changed = 1;
            return 1;
        }
    }
    return 0;
}

static const GLenum s_cmp[8] = { GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL,
                                 GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS };
static const GLenum s_blendSrc[4] = { GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_DST_COLOR };
static const GLenum s_blendDst[4] = { GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_COLOR, GL_ZERO };

static const char *s_vs =
    "#version 330 core\n"
    "layout(location = 0) in vec4 a_pos;      /* sx, sy, sz, rhw */\n"
    "layout(location = 1) in vec4 a_colour;\n"
    "layout(location = 2) in vec2 a_uv;\n"
    "layout(location = 3) in vec4 a_specular; /* rgb: the highlights setting's (glide.c) */\n"
    "layout(location = 4) in vec2 a_uv2;     /* the twin draw's second u, v (port_GpuSetUV2) */\n"
    "uniform vec2 u_scale;                    /* 2 / width, 2 / height */\n"
    "uniform vec2 u_offset;                   /* gl_setTarget: the target's pixel centres, in NDC */\n"
    "out vec4 v_colour;\n"
    "out vec3 v_specular;\n"
    "out vec2 v_uv;\n"
    "out vec2 v_uv2;\n"
    "out float v_depth;                /* eye depth, for table fog */\n"
    "void main() {\n"
    "    float w = 1.0 / a_pos.w;\n"
    "    vec2 ndc = vec2(a_pos.x * u_scale.x - 1.0 + u_offset.x, 1.0 - a_pos.y * u_scale.y - u_offset.y);\n"
    "    gl_Position = vec4(ndc * w, (2.0 * a_pos.z - 1.0) * w, w);\n"
    "    v_colour = a_colour;\n"
    "    v_specular = a_specular.rgb;\n"
    "    v_uv = a_uv;\n"
    "    v_uv2 = a_uv2;\n"
    "    v_depth = w;\n"
    "}\n";

static const char *s_fs =
    "#version 330 core\n"
    "in vec4 v_colour;\n"
    "in vec3 v_specular;\n"
    "in vec2 v_uv;\n"
    "in vec2 v_uv2;\n"
    "in float v_depth;\n"
    "uniform vec4 u_water;                    /* port_gpu.h's: how much, 0, 1 / the target's size */\n"
    "uniform sampler2D u_tex, u_tex2;\n"
    "uniform int u_hasTex, u_modulate, u_fog, u_alphaTest, u_alphaFunc, u_twin;\n"
    "uniform float u_alphaRef, u_fogStart, u_fogEnd, u_mix;\n"
    "uniform float u_depthMul;                /* 1, or less for a biased decal (port_gpu.h) */\n"
    "uniform int u_sphere;                    /* port_gpu.h: u_tex2 by the normal, x u_tex's alpha */\n"
    "uniform int u_alphaVertex, u_colourAdd, u_zBuffer; /* port_gpu.h's Direct3D 9 modes */\n"
    "uniform vec3 u_constant;\n"
    "uniform vec3 u_fogColour;\n"
    "uniform float u_fogTable[64];            /* fog 2: the arcade's grFogTable, 0-255 */\n"
    "out vec4 o_colour;\n"
    "bool cmp(int f, float a, float b) {\n"
    "    if (f == 0) return false;\n"
    "    if (f == 1) return a < b;\n"
    "    if (f == 2) return a == b;\n"
    "    if (f == 3) return a <= b;\n"
    "    if (f == 4) return a > b;\n"
    "    if (f == 5) return a != b;\n"
    "    if (f == 6) return a >= b;\n"
    "    return true;\n"
    "}\n"
    "void main() {\n"
    "    vec4 t = u_hasTex != 0 ? texture(u_tex, v_uv) : vec4(1.0);\n"
    "    if (u_mix > 0.0)\n"
    "        t = mix(t, texture(u_tex2, v_uv), u_mix);\n"
    "    if (u_twin != 0 && u_hasTex != 0) {\n"
    "        /* the arcade's two texture units, the texture on each: colours multiplied, alphas\n"
    "           added (its waterfall sheet: grTexCombine SCALE_OTHER, LOCAL / SCALE_OTHER_ADD_LOCAL, ONE) */\n"
    "        vec4 t2 = texture(u_tex, v_uv2);\n"
    "        t = vec4(t.rgb * t2.rgb, min(t.a + t2.a, 1.0));\n"
    "    }\n"
    "    if (u_sphere != 0)\n"
    "        t = vec4(texture(u_tex2, v_uv2).rgb * (u_alphaVertex != 0 ? 1.0 : t.a), t.a);\n"
    "    vec4 c = u_modulate != 0 ? t * v_colour : t;\n"
    "    if (u_colourAdd != 0)\n"
    "        c.rgb = min(t.rgb + u_constant, 1.0);\n"
    "    if (u_alphaVertex != 0)\n"
    "        c.a = v_colour.a;\n"
    "    if (u_water.x > 0.0) {                /* the mirrored picture under it, where there is any */\n"
    "        vec4 under = texture(u_tex2, gl_FragCoord.xy * u_water.zw) * ((1.0 - c.a) * u_water.x);\n"
    "        float a = c.a + under.a;\n"
    "        c = vec4((c.rgb * c.a + under.rgb) / max(a, 0.001), a);\n"
    "    } else if (u_water.x < 0.0) {\n"
    "        c.a = 1.0;                       /* in that picture, a solid mesh's: something is there */\n"
    "    }\n"
    "    c.rgb = min(c.rgb + v_specular, 1.0);   /* Direct3D's specular add, before the fog */\n"
    "    if (u_alphaTest != 0 && !cmp(u_alphaFunc, floor(c.a * 255.0 + 0.5), u_alphaRef))\n"
    "        discard;\n"
    "    if (u_fog == 2) {\n"
    "        /* Glide's table fog: entry i at w = 2^(3 + i/4) / (8 - i%4) (guFogTableIndexToW),\n"
    "           so with k = floor(log2 w) the index is 4k + 8(1 - 2^k / w); the Voodoo\n"
    "           interpolated between an entry and the next */\n"
    "        float fi = 0.0;\n"
    "        if (v_depth > 1.0) {\n"
    "            float k = floor(log2(v_depth));\n"
    "            fi = 4.0 * k + 8.0 * (1.0 - exp2(k) / v_depth);\n"
    "        }\n"
    "        fi = clamp(fi, 0.0, 63.0);\n"
    "        int i = int(fi);\n"
    "        float f = mix(u_fogTable[i], u_fogTable[min(i + 1, 63)], fi - float(i)) / 255.0;\n"
    "        c.rgb = mix(c.rgb, u_fogColour, f);\n"
    "    } else if (u_fog != 0) {\n"
    "        float f = u_fogEnd > u_fogStart\n"
    "            ? clamp((u_fogEnd - v_depth) / (u_fogEnd - u_fogStart), 0.0, 1.0)\n"
    "            : (v_depth < u_fogEnd ? 1.0 : 0.0);\n"
    "        c.rgb = mix(u_fogColour, c.rgb, f);\n"
    "    }\n"
    "    /* the depth the vertices carry (w / 65536, d3d_FlushTriangles), but each pixel's own:\n"
    "       w interpolated in perspective, as the arcade's w-buffer had it, where the vertices'\n"
    "       values interpolated straight across the screen put a triangle's middle too far, by\n"
    "       an amount that depends on where it was clipped (original_bugs.md B58) */\n"
    "    gl_FragDepth = u_zBuffer != 0 ? gl_FragCoord.z : clamp(v_depth * u_depthMul * (1.0 / 65536.0), 0.0, 1.0);\n"
    "    o_colour = c;\n"
    "}\n";

/* The meshes (port_GpuDrawMesh): Direct3D 9's fixed-function transform and per-vertex lighting
   (port_gpu.h says which parts), into the same fragment shader. The matrices are Direct3D's, for
   row vectors, sent as they are: GLSL reads them transposed, so M * v here is v * M there. */
static const char *s_meshVs =
    "#version 330 core\n"
    "layout(location = 0) in vec3 a_pos;\n"
    "layout(location = 1) in vec3 a_normal;\n"
    "layout(location = 2) in vec4 a_colour;\n"
    "layout(location = 3) in vec2 a_uv;\n"
    "uniform mat4 u_worldView, u_proj;\n"
    "uniform mat3 u_normal;                   /* worldView's inverse transpose */\n"
    "uniform vec3 u_ambient;\n"
    "uniform int u_lights, u_weights;\n"
    "uniform vec3 u_lightPos[8];              /* in view space */\n"
    "uniform vec3 u_lightColour[8];\n"
    "uniform float u_lightRange[8];\n"
    "uniform vec3 u_lightAtt[8];\n"
    "uniform vec2 u_scale, u_offset;          /* the screen triangles' mapping (gl_setMapping) */\n"
    "uniform vec2 u_half;                     /* half the frame: Direct3D's viewport */\n"
    "out vec4 v_colour;\n"
    "out vec3 v_specular;\n"
    "out vec2 v_uv;\n"
    "out vec2 v_uv2;\n"
    "out float v_depth;\n"
    "uniform vec4 u_clip;                     /* port_GpuMirror's plane, about the mesh */\n"
    "uniform vec4 u_warp;                     /* and its warp: the eye's height over it (0 none), the phase, a pixel */\n"
    "uniform vec4 u_warpAngle;\n"
    "void main() {\n"
    "    gl_ClipDistance[0] = dot(vec4(a_pos, 1.0), u_clip);\n"
    "    vec4 p = u_worldView * vec4(a_pos, 1.0);\n"
    "    vec4 c = u_proj * p;\n"
    "    /* Direct3D's viewport: NDC -1..1 on the frame's 0..640 (times w here); then the frame goes\n"
    "       into the target as the screen triangles do, but for their half-pixel offset */\n"
    "    vec2 g = vec2((c.x + c.w) * u_half.x, (c.w - c.y) * u_half.y);\n"
    "    gl_Position = vec4(g.x * u_scale.x - c.w + u_offset.x * c.w, c.w - g.y * u_scale.y - u_offset.y * c.w,\n"
    "                       2.0 * c.z - c.w, c.w);\n"
    "    if (u_warp.x > 0.0 && gl_ClipDistance[0] >= 1.0) {\n"
    "        /* mesh3d_ReflectWarp: a circle of up to 6 of the game's pixels, less the farther off its place on the\n"
    "           water is, the vertex's place in the world and the time picking the angle */\n"
    "        vec2 q = p.xz * (u_warp.x / (u_warp.x + gl_ClipDistance[0]));\n"
    "        float turn = 6.2831853 * fract(dot(vec4(a_pos, 1.0), u_warpAngle) + u_warp.y);\n"
    "        gl_Position.xy += vec2(sin(turn), -cos(turn)) * u_warp.zw * (min(300000.0 / (dot(q, q) * 6.0 + 50000.0), 6.0) * c.w);\n"
    "    }\n"
    "    vec3 n = u_normal * a_normal;\n"
    "    vec3 lit = vec3(0.0);\n"
    "    for (int i = 0; i < u_lights; i++) {\n"
    "        vec3 d = u_lightPos[i] - p.xyz;\n"
    "        float dist = length(d);\n"
    "        if (dist > u_lightRange[i] || dist <= 0.0)\n"
    "            continue;\n"
    "        float att = 1.0 / (u_lightAtt[i].x + u_lightAtt[i].y * dist + u_lightAtt[i].z * dist * dist);\n"
    "        lit += u_lightColour[i] * (max(dot(n, d / dist), 0.0) * att);\n"
    "    }\n"
    "    v_colour = vec4(clamp(u_ambient + a_colour.rgb * lit, 0.0, 1.0), a_colour.a);\n"
    "    if (u_weights != 0)\n"
    "        v_colour.rgb = u_ambient * a_colour.rgb;\n"
    "    v_specular = vec3(0.0);\n"
    "    v_uv = a_uv;\n"
    "    v_uv2 = dot(n, n) > 0.0 ? normalize(n).xy * 0.5 + 0.5 : vec2(0.5);  /* u_sphere's */\n"
    "    v_depth = c.w;                        /* the eye depth, for the fog */\n"
    "}\n";

/* A rectangle of the game's frame drawn over the target: u_rect is its left, top, right and bottom
   as fractions of the frame, row 0 at the top. */
static const char *s_blitVs =
    "#version 330 core\n"
    "uniform vec4 u_rect;\n"
    "uniform vec2 u_span;                     /* where the frame's left and right lie, 0-1 */\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    vec2 c = vec2((gl_VertexID & 1) != 0 ? 1.0 : 0.0, (gl_VertexID & 2) != 0 ? 1.0 : 0.0);\n"
    "    v_uv = mix(u_rect.xy, u_rect.zw, c);\n"
    "    gl_Position = vec4(mix(u_span.x, u_span.y, v_uv.x) * 2.0 - 1.0, 1.0 - v_uv.y * 2.0, 0.0, 1.0);\n"
    "}\n";

static const char *s_blitFs =
    "#version 330 core\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "out vec4 o_colour;\n"
    "void main() { o_colour = vec4(texture(u_tex, v_uv).rgb, 1.0); }\n";

/* The target enlarged into the window, sharp-bilinear: each of its pixels is flat but for an edge one
   window pixel wide, blended by how much of that pixel each side covers. So pixels are even at any
   size, and at a whole multiple there is no blending at all. One bilinear fetch, moved to where it
   gives that blend; textureLod, as the place jumps between pixels and has no use of derivatives. */
static const char *s_sharpVs =
    "#version 330 core\n"
    "void main() {\n"
    "    gl_Position = vec4((gl_VertexID & 1) != 0 ? 3.0 : -1.0, (gl_VertexID & 2) != 0 ? 3.0 : -1.0, 0.0, 1.0);\n"
    "}\n";

static const char *s_sharpFs =
    "#version 330 core\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec2 u_at;                       /* the picture's corner in the window */\n"
    "uniform vec2 u_step;                     /* target pixels to a window pixel, under 1 */\n"
    "out vec4 o_colour;\n"
    "void main() {\n"
    "    vec2 p = (gl_FragCoord.xy - u_at) * u_step - 0.5;\n"
    "    vec2 base = floor(p);\n"
    "    vec2 f = clamp((p - base - 0.5) / u_step + 0.5, 0.0, 1.0);\n"
    "    o_colour = vec4(textureLod(u_tex, (base + 0.5 + f) / vec2(textureSize(u_tex, 0)), 0.0).rgb, 1.0);\n"
    "}\n";

/* SMAA's passes: each shader is a prologue (the GLSL target, the preset, which half of SMAA.hlsl
   to compile, SMAA_RT_METRICS as a uniform: 1/w, 1/h, w, h of the target), SMAA.hlsl, and one of
   the mains below, which call SMAA's functions the way its own demo's wrappers do. The vertex
   shaders draw one triangle over the target with texture coordinates 0-1 across it. */
static const char *s_smaaPresets[5] = { NULL, "SMAA_PRESET_LOW", "SMAA_PRESET_MEDIUM",
                                        "SMAA_PRESET_HIGH", "SMAA_PRESET_ULTRA" };

#define SMAA_VS_HEAD \
    "out vec2 v_uv;\n" \
    "void smaa_Corner() {\n" \
    "    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n" \
    "    v_uv = p;\n" \
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n" \
    "}\n"

static const char *s_smaaVs[3] = {
    /* edge detection */
    SMAA_VS_HEAD
    "out vec4 v_offset[3];\n"
    "void main() {\n"
    "    vec4 o[3];\n"
    "    smaa_Corner();\n"
    "    SMAAEdgeDetectionVS(v_uv, o);\n"
    "    v_offset = o;\n"
    "}\n",
    /* blending weights */
    SMAA_VS_HEAD
    "out vec2 v_pix;\n"
    "out vec4 v_offset[3];\n"
    "void main() {\n"
    "    vec4 o[3];\n"
    "    vec2 pix;\n"
    "    smaa_Corner();\n"
    "    SMAABlendingWeightCalculationVS(v_uv, pix, o);\n"
    "    v_pix = pix;\n"
    "    v_offset = o;\n"
    "}\n",
    /* neighbourhood blending */
    SMAA_VS_HEAD
    "out vec4 v_offset;\n"
    "void main() {\n"
    "    vec4 o;\n"
    "    smaa_Corner();\n"
    "    SMAANeighborhoodBlendingVS(v_uv, o);\n"
    "    v_offset = o;\n"
    "}\n",
};

static const char *s_smaaFs[3] = {
    "in vec2 v_uv;\n"
    "in vec4 v_offset[3];\n"
    "uniform sampler2D u_colour;\n"
    "out vec4 o_colour;\n"
    "void main() {\n"
    "    o_colour = vec4(SMAALumaEdgeDetectionPS(v_uv, v_offset, u_colour), 0.0, 0.0);\n"
    "}\n",
    "in vec2 v_uv;\n"
    "in vec2 v_pix;\n"
    "in vec4 v_offset[3];\n"
    "uniform sampler2D u_edges, u_area, u_search;\n"
    "out vec4 o_colour;\n"
    "void main() {\n"
    "    o_colour = SMAABlendingWeightCalculationPS(v_uv, v_pix, v_offset, u_edges, u_area,\n"
    "                                               u_search, vec4(0.0));\n"
    "}\n",
    "in vec2 v_uv;\n"
    "in vec4 v_offset;\n"
    "uniform sampler2D u_colour, u_weights;\n"
    "out vec4 o_colour;\n"
    "void main() {\n"
    "    o_colour = SMAANeighborhoodBlendingPS(v_uv, v_offset, u_colour, u_weights);\n"
    "}\n",
};

static int gl_current(void)
{
    if (!s_ctx)
        return 0;
    if (SDL_GL_GetCurrentContext() != s_ctx && SDL_GL_MakeCurrent(port_GetWindow(), s_ctx) != 0)
        return 0;
    return 1;
}

/* Triangles waiting to be drawn: small draws in a row with the same state go to the GPU as one (Offroad's
   renderer hands them over a triangle at a time). Whatever else touches the GPU or the target starts with
   gl_activate, which draws them first. */
#define BATCH_MAX 3072
static PortGpuVertex s_batch[BATCH_MAX];
static PortGpuState s_batchState;
static int s_batchCount;
static int s_skip;  /* port_GpuSkip */
static void gl_drawTriangles(const PortGpuState *s, const PortGpuVertex *v, int count);

static void gl_batchDraw(void)
{
    int n = s_batchCount;

    s_batchCount = 0;
    if (n && gl_current())
        gl_drawTriangles(&s_batchState, s_batch, n);
}

static int gl_activate(void)
{
    if (s_batchCount)
        gl_batchDraw();
    return gl_current();
}

static int gl_load(void)
{
#define GL_LOAD(ret, name, args) \
    gl.name = (ret(APIENTRY *) args)SDL_GL_GetProcAddress("gl" #name); \
    if (!gl.name) { \
        fprintf(stderr, "port: OpenGL: no gl" #name "\n"); \
        return 0; \
    }
    GL_FUNCS(GL_LOAD)
#undef GL_LOAD
    return 1;
}

/* A shader from n pieces of source, in order. */
static GLuint gl_shader(GLenum type, const char *const *src, int n)
{
    GLuint s = gl.CreateShader(type);
    GLint ok = 0;
    char log[1024];

    gl.ShaderSource(s, n, src, NULL);
    gl.CompileShader(s);
    gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        gl.GetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "port: OpenGL shader: %s\n", log);
        gl.DeleteShader(s);
        return 0;
    }
    return s;
}

static GLuint gl_programN(const char *const *vs, int nv, const char *const *fs, int nf)
{
    GLuint v = gl_shader(GL_VERTEX_SHADER, vs, nv);
    GLuint f = gl_shader(GL_FRAGMENT_SHADER, fs, nf);
    GLuint p;
    GLint ok = 0;
    char log[1024];

    if (!v || !f) {
        if (v)
            gl.DeleteShader(v);
        if (f)
            gl.DeleteShader(f);
        return 0;
    }
    p = gl.CreateProgram();
    gl.AttachShader(p, v);
    gl.AttachShader(p, f);
    gl.LinkProgram(p);
    gl.DeleteShader(v);
    gl.DeleteShader(f);
    gl.GetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        gl.GetProgramInfoLog(p, sizeof(log), NULL, log);
        fprintf(stderr, "port: OpenGL program: %s\n", log);
        gl.DeleteProgram(p);
        return 0;
    }
    return p;
}

static GLuint gl_program(const char *vs, const char *fs)
{
    return gl_programN(&vs, 1, &fs, 1);
}

/* SMAA's programs and lookup textures; 0 if a shader doesn't build (the frame is then presented
   without it). The textures at the target's size come with the target (gl_smaaResize). */
static int gl_smaaInit(void)
{
    static const char *const units[3][3] = {
        { "u_colour", NULL, NULL },
        { "u_edges", "u_area", "u_search" },
        { "u_colour", "u_weights", NULL },
    };
    char vsHead[256], fsHead[256];
    const char *vs[3], *fs[3];
    int i, k;

    snprintf(vsHead, sizeof(vsHead),
             "#version 330 core\n#define SMAA_GLSL_3\n#define %s\n#define SMAA_RT_METRICS u_metrics\n"
             "#define SMAA_INCLUDE_PS 0\nuniform vec4 u_metrics;\n", s_smaaPresets[s_aa]);
    snprintf(fsHead, sizeof(fsHead),
             "#version 330 core\n#define SMAA_GLSL_3\n#define %s\n#define SMAA_RT_METRICS u_metrics\n"
             "#define SMAA_INCLUDE_VS 0\nuniform vec4 u_metrics;\n", s_smaaPresets[s_aa]);
    vs[0] = vsHead;
    fs[0] = fsHead;
    vs[1] = fs[1] = s_smaaSource;
    for (i = 0; i < 3; i++) {
        vs[2] = s_smaaVs[i];
        fs[2] = s_smaaFs[i];
        s_smaaProg[i] = gl_programN(vs, 3, fs, 3);
        if (!s_smaaProg[i])
            return 0;
        gl.UseProgram(s_smaaProg[i]);
        u_smaaMetrics[i] = gl.GetUniformLocation(s_smaaProg[i], "u_metrics");
        for (k = 0; k < 3; k++)
            if (units[i][k])
                gl.Uniform1i(gl.GetUniformLocation(s_smaaProg[i], units[i][k]), k);
    }

    /* the textures as the authors made them, rows in memory order: SMAA reads them by
       coordinates it works out itself, not by the frame's orientation */
    gl.ActiveTexture(GL_TEXTURE0);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.GenTextures(1, &s_smaaArea);
    gl.BindTexture(GL_TEXTURE_2D, s_smaaArea);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RG8, AREATEX_WIDTH, AREATEX_HEIGHT, 0, GL_RG,
                  GL_UNSIGNED_BYTE, areaTexBytes);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    gl.GenTextures(1, &s_smaaSearch);
    gl.BindTexture(GL_TEXTURE_2D, s_smaaSearch);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_R8, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, 0, GL_RED,
                  GL_UNSIGNED_BYTE, searchTexBytes);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl.GenTextures(3, s_smaaTex);
    gl.GenFramebuffers(3, s_smaaFbo);
    return 1;
}

static void gl_smaaFree(void)
{
    int i;

    for (i = 0; i < 3; i++) {
        if (s_smaaProg[i])
            gl.DeleteProgram(s_smaaProg[i]);
        s_smaaProg[i] = 0;
    }
    if (s_smaaTex[0])
        gl.DeleteTextures(3, s_smaaTex);
    if (s_smaaFbo[0])
        gl.DeleteFramebuffers(3, s_smaaFbo);
    if (s_smaaArea)
        gl.DeleteTextures(1, &s_smaaArea);
    if (s_smaaSearch)
        gl.DeleteTextures(1, &s_smaaSearch);
    memset(s_smaaTex, 0, sizeof(s_smaaTex));
    memset(s_smaaFbo, 0, sizeof(s_smaaFbo));
    s_smaaArea = s_smaaSearch = 0;
    s_smaaOk = 0;
}

/* The edges (RG8), weights and result (RGBA8) at the target's size; 0 if a framebuffer is
   incomplete. */
static int gl_smaaResize(int tw, int th)
{
    static const GLint formats[3] = { GL_RG8, GL_RGBA8, GL_RGBA8 };
    int i, ok = 1;

    gl.ActiveTexture(GL_TEXTURE0);
    for (i = 0; i < 3; i++) {
        gl.BindTexture(GL_TEXTURE_2D, s_smaaTex[i]);
        gl.TexImage2D(GL_TEXTURE_2D, 0, formats[i], tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        gl.BindFramebuffer(GL_FRAMEBUFFER, s_smaaFbo[i]);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_smaaTex[i], 0);
        if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            ok = 0;
    }
    return ok;
}

/* SMAA over the target into s_smaaTex[SMAA_OUT]. Every texture is read through the linear,
   clamped sampler, as SMAA's bilinear fetches expect. */
static void gl_smaaRun(void)
{
    GLuint sampler = s_samplers[1];  /* clamp, bilinear */
    float mx = 1.0f / s_tw, my = 1.0f / s_th;
    int i;

    gl.Disable(GL_BLEND);
    gl.Disable(GL_DEPTH_TEST);
    gl.Viewport(0, 0, s_tw, s_th);
    gl.BindVertexArray(s_blitVao);
    for (i = 0; i < 3; i++)
        gl.BindSampler(i, sampler);
    gl.ClearColor(0.0f, 0.0f, 0.0f, 0.0f);

    /* 1: edges, from the luma of the target (pixels without edges are discarded: clear first) */
    gl.BindFramebuffer(GL_FRAMEBUFFER, s_smaaFbo[SMAA_EDGES]);
    gl.Clear(GL_COLOR_BUFFER_BIT);
    gl.UseProgram(s_smaaProg[0]);
    gl.Uniform4f(u_smaaMetrics[0], mx, my, (float)s_tw, (float)s_th);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, s_fboColour);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);

    /* 2: blending weights, from the edges and the lookup textures */
    gl.BindFramebuffer(GL_FRAMEBUFFER, s_smaaFbo[SMAA_WEIGHTS]);
    gl.Clear(GL_COLOR_BUFFER_BIT);
    gl.UseProgram(s_smaaProg[1]);
    gl.Uniform4f(u_smaaMetrics[1], mx, my, (float)s_tw, (float)s_th);
    gl.BindTexture(GL_TEXTURE_2D, s_smaaTex[SMAA_EDGES]);
    gl.ActiveTexture(GL_TEXTURE1);
    gl.BindTexture(GL_TEXTURE_2D, s_smaaArea);
    gl.ActiveTexture(GL_TEXTURE2);
    gl.BindTexture(GL_TEXTURE_2D, s_smaaSearch);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);

    /* 3: the target blended with its neighbours by the weights */
    gl.BindFramebuffer(GL_FRAMEBUFFER, s_smaaFbo[SMAA_OUT]);
    gl.UseProgram(s_smaaProg[2]);
    gl.Uniform4f(u_smaaMetrics[2], mx, my, (float)s_tw, (float)s_th);
    gl.ActiveTexture(GL_TEXTURE1);
    gl.BindTexture(GL_TEXTURE_2D, s_smaaTex[SMAA_WEIGHTS]);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, s_fboColour);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);

    for (i = 0; i < 3; i++)
        gl.BindSampler(i, 0);
}

/* port_GpuMirror: the picture, the target's size; the meshes kept for it */
static GLuint s_mirFbo, s_mirColour, s_mirDepth;
static int s_mirW, s_mirH;
static int s_mirKeep, s_mirroring;
static int s_mirMade;            /* this frame's picture is of s_mirPlane */
static float s_mirPlane[4];
static float s_mirRect[4];       /* and of this part of the frame: left, bottom, right, top, in the game's NDC */
typedef struct MirrorDraw {
    int mesh, strip, first, count;
    unsigned int updated;   /* the mesh's then: one given other vertices since isn't drawn */
    PortGpuState state;
    PortGpuMeshState m;
} MirrorDraw;
static MirrorDraw *s_mirDraw;
static int s_mirCount, s_mirCap;
static float s_mirEye, s_mirPhase;  /* the warp's: the eye's height over the plane, the time in turns */
/* Whether the water was seen when last drawn, by a query around its draw: hidden behind a hill it needs no picture.
   By mesh, a few of them. */
typedef struct WaterSeen {
    int mesh;
    GLuint query;
    int asked, hidden;
} WaterSeen;
static WaterSeen s_seen[16];
static WaterSeen *s_seenNow;     /* the one the next draw is asked of */

static void gl_bindTarget(void)
{
    gl.BindFramebuffer(GL_FRAMEBUFFER, s_mirroring ? s_mirFbo : s_fbo);
    gl.Viewport(0, 0, s_mirroring ? s_mirW : s_tw, s_mirroring ? s_mirH : s_th);
}

/* --resolution: "WxH" (the 4:3 frame fitted into it), "Nx" (N times 640x480; N may have a
   fraction), or "native" (fitted into the window). 0 if it isn't one of those. */
int port_GpuSetResolution(const char *spec)
{
    char *end;
    double n;
    long w, h;

    if (!strcmp(spec, "native")) {
        s_resNative = 1;
        s_changed = 1;
        return 1;
    }
    n = strtod(spec, &end);
    if (end != spec && (*end == 'x' || *end == 'X') && end[1] == 0 && n >= 0.25 && n <= 16.0) {
        s_resNative = 0;
        s_resScale = n;  /* of the frame as wide as --aspect makes it */
        s_resW = (int)(640 * n + 0.5);
        s_resH = (int)(480 * n + 0.5);
        s_changed = 1;
        return 1;
    }
    w = strtol(spec, &end, 10);
    if (end == spec || (*end != 'x' && *end != 'X'))
        return 0;
    h = strtol(end + 1, &end, 10);
    if (*end || w < 160 || h < 120 || w > 16384 || h > 16384)
        return 0;
    s_resNative = 0;
    s_resScale = 0.0;
    s_resW = (int)w;
    s_resH = (int)h;
    s_changed = 1;
    return 1;
}

/* The target for an area of w x h: the frame's aspect, as large as fits, within GL's limits. */
static void gl_fitTarget(int w, int h, int *tw, int *th)
{
    GLint max = 0;

    gl.GetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &max);
    if (max > 0) {
        if (w > max)
            w = max;
        if (h > max)
            h = max;
    }
    if ((double)w * s_height > (double)h * s_fw) {
        *th = h;
        *tw = (int)((double)h * s_fw / s_height + 0.5);
    } else {
        *tw = w;
        *th = (int)((double)w * s_height / s_fw + 0.5);
    }
    if (*tw < 1)
        *tw = 1;
    if (*th < 1)
        *th = 1;
}

/* The target the player's choice asks for now. */
static void gl_wantedTarget(int *tw, int *th)
{
    int ww = 0, wh = 0;

    if (s_resNative) {
        SDL_GL_GetDrawableSize(port_GetWindow(), &ww, &wh);
        if (ww < 1 || wh < 1) {  /* minimised: keep what there is */
            *tw = s_tw ? s_tw : s_width;
            *th = s_th ? s_th : s_height;
            return;
        }
        gl_fitTarget(ww, wh, tw, th);
    } else if (s_resScale > 0.0) {
        gl_fitTarget((int)(s_fw * s_resScale + 0.5), (int)(s_height * s_resScale + 0.5), tw, th);
    } else {
        gl_fitTarget(s_resW, s_resH, tw, th);
    }
}

/* --aspect 4:3 | 16:9 | 16:10 | 21:9 | 32:9 | auto (the window's), or any W:H from 4:3 to 4:1.
   0 if it isn't one of those. */
int port_GpuSetAspect(const char *spec)
{
    char *end;
    double w, h;

    if (!strcmp(spec, "auto")) {
        s_aspectAuto = 1;
        s_aspect = 0.0f;
        return 1;
    }
    w = strtod(spec, &end);
    if (end == spec || *end != ':')
        return 0;
    spec = end + 1;
    h = strtod(spec, &end);
    if (end == spec || *end || w <= 0.0 || h <= 0.0 || w / h < 4.0 / 3.0 - 1e-6 || w / h > 4.0 + 1e-6)
        return 0;
    s_aspectAuto = 0;
    s_aspect = w / h > 4.0 / 3.0 + 1e-6 ? (float)(w / h) : 0.0f;
    return 1;
}

/* The game pixels --aspect adds on each side of the 640x480 frame: 0 at 4:3. With auto, the
   window's shape (its drawable), within 4:3 and 4:1. */
float port_GpuWideExtra(void)
{
    static float last;
    float a = s_aspect;
    int ww = 0, wh = 0;

    if (s_aspectAuto) {
        SDL_Window *window = port_GetWindow();

        if (window)
            SDL_GL_GetDrawableSize(window, &ww, &wh);
        if (ww < 1 || wh < 1)  /* minimised: keep what there is */
            return last;
        a = (float)ww / (float)wh;
        if (a > 4.0f)
            a = 4.0f;
    }
    if (a <= 4.0f / 3.0f + 1e-4f)
        return last = 0.0f;
    last = (480.0f * a - 640.0f) * 0.5f;
    return last;
}

/* Where the game's coordinates land in the target: x across s_fw (the frame and s_wide on each
   side of it), y down 480, the game's (0, 0) the centre of the target's first pixel (gl_setTarget
   says why), and the frame's own 640 columns for its pictures (port_GpuWriteFrame). */
static void gl_setMapping(void)
{
    if (!s_prog || !s_meshProg || !s_tw || !s_th)
        return;
    gl.UseProgram(s_prog);
    gl.Uniform2f(u_scale, 2.0f / s_fw, 2.0f / s_height);
    gl.Uniform2f(u_offset, 1.0f / s_tw + 2.0f * s_wide / s_fw, (1.0f - 2.0f / 64.0f) / s_th);
    gl.UseProgram(s_meshProg);
    gl.Uniform2f(u_meshScale, 2.0f / s_fw, 2.0f / s_height);
    /* no half-pixel offset: Direct3D's viewport, unlike its pretransformed vertices, puts NDC -1 on
       the frame's edge as GL does */
    gl.Uniform2f(u_meshOffset, 2.0f * s_wide / s_fw, 0.0f);
    gl.Uniform2f(u_meshHalf, s_width * 0.5f, s_height * 0.5f);
    gl.UseProgram(s_blitProg);
    gl.Uniform2f(u_span, s_wide / s_fw, (s_wide + s_width) / s_fw);
}

static int gl_setTarget(int tw, int th);

/* d3d_port.c (port_WideSync): the game's 3D view now reaches wide game pixels past each side of
   the frame. The target takes the new shape at once, before anything is drawn at it: left for the
   next present, the frame drawn first (the Midway logo after the high-score screen, 2026-11-22)
   went into the old shape with the new mapping, stretched. gl_setTarget carries the old picture
   over, so it is safe between a frame's work and its draw. */
void port_GpuSetWide(float wide)
{
    int tw, th;

    if (wide == s_wide)
        return;
    s_wide = wide;
    s_fw = (float)(s_width ? s_width : 640) + 2.0f * wide;
    s_changed = 1;
    if (s_ctx && gl_activate()) {
        gl_setMapping();
        if (s_tw && s_th) {
            gl_wantedTarget(&tw, &th);
            if (tw != s_tw || th != s_th)
                gl_setTarget(tw, th);
        }
    }
}

/* (Re)make the target at tw x th. What it held is scaled into the new one, so a resize in the
   middle of a still picture (a loading screen) keeps it; the depth buffer starts cleared. */
static int gl_setTarget(int tw, int th)
{
    GLuint colour = 0, depth = 0, copy = 0;
    GLint filter;
    int ok;

    gl.ActiveTexture(GL_TEXTURE0);
    gl.GenTextures(1, &colour);
    gl.BindTexture(GL_TEXTURE_2D, colour);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    gl.GenRenderbuffers(1, &depth);
    gl.BindRenderbuffer(GL_RENDERBUFFER, depth);
    gl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, tw, th);
    if (s_fbo) {
        gl.GenFramebuffers(1, &copy);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, copy);
        gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colour, 0);
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER, s_fbo);
        gl.BlitFramebuffer(0, 0, s_tw, s_th, 0, 0, tw, th, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
        gl.DeleteFramebuffers(1, &copy);
    } else {
        gl.GenFramebuffers(1, &s_fbo);
    }
    gl.BindFramebuffer(GL_FRAMEBUFFER, s_fbo);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colour, 0);
    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    ok = gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (s_fboColour)
        gl.DeleteTextures(1, &s_fboColour);
    if (s_fboDepth)
        gl.DeleteRenderbuffers(1, &s_fboDepth);
    s_fboColour = colour;
    s_fboDepth = depth;
    s_tw = tw;
    s_th = th;
    if (!ok) {
        fprintf(stderr, "port: OpenGL: the %dx%d frame target is incomplete\n", tw, th);
        return 0;
    }
    if (s_smaaOk && !gl_smaaResize(tw, th)) {
        fprintf(stderr, "port: OpenGL: SMAA's %dx%d targets are incomplete; presenting without it\n",
                tw, th);
        s_smaaOk = 0;
    }
    gl_bindTarget();
    gl.DepthMask(GL_TRUE);
    gl.ClearDepth(1.0);
    gl.Clear(GL_DEPTH_BUFFER_BIT);
    /* Where the game's coordinates land. Direct3D puts pixel centres on whole coordinates, so the
       game's (0, 0) is the middle of the target's first pixel: half a pixel of the target in from
       its corner, at every resolution. (Half a pixel of the 640x480 frame instead left a strip
       half a game pixel tall along the top undrawn above 1x, showing the clear colour.)
       Direct3D also draws a pixel whose centre is exactly on a triangle's top edge, and not one
       on its bottom edge. The target's rows go bottom up, so the GPU's rule falls the other way in
       y; a 1/64-pixel nudge upwards puts those centres on Direct3D's side (left edges agree
       already). Without it the top row stayed undrawn at 1x too. Shots at 1x before and after
       differ only where an edge falls exactly on a pixel centre (mean 0.3-0.5 of 255). */
    gl_setMapping();
    /* the game's 640x480 pictures: sharp at a whole multiple, smoothed otherwise */
    filter = th % s_height == 0 && (s_wide > 0.0f || tw % s_width == 0) ? GL_NEAREST : GL_LINEAR;
    gl.BindTexture(GL_TEXTURE_2D, s_frameTex);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    printf("port: drawing at %dx%d\n", tw, th);
    return 1;
}

/* the fragment shader's uniforms in prog, and its textures' units */
static void gl_fsLocate(GLuint prog, FsUniforms *u)
{
    u->hasTex = gl.GetUniformLocation(prog, "u_hasTex");
    u->modulate = gl.GetUniformLocation(prog, "u_modulate");
    u->fog = gl.GetUniformLocation(prog, "u_fog");
    u->fogColour = gl.GetUniformLocation(prog, "u_fogColour");
    u->fogStart = gl.GetUniformLocation(prog, "u_fogStart");
    u->fogEnd = gl.GetUniformLocation(prog, "u_fogEnd");
    u->fogTable = gl.GetUniformLocation(prog, "u_fogTable");
    u->fogTableValid = 0;
    u->alphaTest = gl.GetUniformLocation(prog, "u_alphaTest");
    u->alphaFunc = gl.GetUniformLocation(prog, "u_alphaFunc");
    u->alphaRef = gl.GetUniformLocation(prog, "u_alphaRef");
    u->mix = gl.GetUniformLocation(prog, "u_mix");
    u->twin = gl.GetUniformLocation(prog, "u_twin");
    u->sphere = gl.GetUniformLocation(prog, "u_sphere");
    u->water = gl.GetUniformLocation(prog, "u_water");
    u->depthMul = gl.GetUniformLocation(prog, "u_depthMul");
    u->alphaVertex = gl.GetUniformLocation(prog, "u_alphaVertex");
    u->colourAdd = gl.GetUniformLocation(prog, "u_colourAdd");
    u->constant = gl.GetUniformLocation(prog, "u_constant");
    u->zBuffer = gl.GetUniformLocation(prog, "u_zBuffer");
    gl.UseProgram(prog);
    gl.Uniform1i(gl.GetUniformLocation(prog, "u_tex"), 0);
    gl.Uniform1i(gl.GetUniformLocation(prog, "u_tex2"), 1);
    gl.Uniform1f(u->depthMul, 1.0f);
}

static int gl_createObjects(void)
{
    static const unsigned int white = 0xFFFFFFFF;
    int i;

    s_prog = gl_program(s_vs, s_fs);
    s_blitProg = gl_program(s_blitVs, s_blitFs);
    s_meshProg = gl_program(s_meshVs, s_fs);
    if (!s_prog || !s_blitProg || !s_meshProg)
        return 0;
    u_scale = gl.GetUniformLocation(s_prog, "u_scale");
    u_offset = gl.GetUniformLocation(s_prog, "u_offset");
    gl_fsLocate(s_prog, &s_fsMain);
    gl.Uniform2f(u_scale, 2.0f / s_fw, 2.0f / s_height);
    u_meshScale = gl.GetUniformLocation(s_meshProg, "u_scale");
    u_meshOffset = gl.GetUniformLocation(s_meshProg, "u_offset");
    u_meshHalf = gl.GetUniformLocation(s_meshProg, "u_half");
    u_meshWorldView = gl.GetUniformLocation(s_meshProg, "u_worldView");
    u_meshNormal = gl.GetUniformLocation(s_meshProg, "u_normal");
    u_meshProj = gl.GetUniformLocation(s_meshProg, "u_proj");
    u_meshAmbient = gl.GetUniformLocation(s_meshProg, "u_ambient");
    u_meshLights = gl.GetUniformLocation(s_meshProg, "u_lights");
    u_meshClip = gl.GetUniformLocation(s_meshProg, "u_clip");
    u_meshWarp = gl.GetUniformLocation(s_meshProg, "u_warp");
    u_meshWarpAngle = gl.GetUniformLocation(s_meshProg, "u_warpAngle");
    u_meshWeights = gl.GetUniformLocation(s_meshProg, "u_weights");
    u_meshLightPos = gl.GetUniformLocation(s_meshProg, "u_lightPos");
    u_meshLightColour = gl.GetUniformLocation(s_meshProg, "u_lightColour");
    u_meshLightRange = gl.GetUniformLocation(s_meshProg, "u_lightRange");
    u_meshLightAtt = gl.GetUniformLocation(s_meshProg, "u_lightAtt");
    gl_fsLocate(s_meshProg, &s_fsMesh);
    gl.UseProgram(s_prog);
    gl.UseProgram(s_blitProg);
    gl.Uniform1i(gl.GetUniformLocation(s_blitProg, "u_tex"), 0);
    u_rect = gl.GetUniformLocation(s_blitProg, "u_rect");
    u_span = gl.GetUniformLocation(s_blitProg, "u_span");
    gl.Uniform2f(u_span, s_wide / s_fw, (s_wide + s_width) / s_fw);

    gl.GenVertexArrays(1, &s_vao);
    gl.BindVertexArray(s_vao);
    gl.GenBuffers(1, &s_vbo2);
    gl.GenBuffers(1, &s_vbo);
    gl.BindBuffer(GL_ARRAY_BUFFER, s_vbo);
    gl.EnableVertexAttribArray(0);
    gl.VertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(PortGpuVertex), (void *)0);
    /* D3DCOLOR 0xAARRGGBB is B, G, R, A in memory */
    gl.EnableVertexAttribArray(1);
    gl.VertexAttribPointer(1, GL_BGRA, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(PortGpuVertex), (void *)16);
    gl.EnableVertexAttribArray(2);
    gl.VertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(PortGpuVertex), (void *)24);
    gl.EnableVertexAttribArray(3);
    gl.VertexAttribPointer(3, GL_BGRA, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(PortGpuVertex), (void *)20);

    gl.GenVertexArrays(1, &s_blitVao);  /* no attributes: the blit makes its corners */
    gl.GenVertexArrays(1, &s_meshVao);  /* its buffer is each mesh's (port_GpuDrawMesh) */

    gl.GenSamplers(6, s_samplers);
    for (i = 0; i < 6; i++) {
        static const GLint wraps[3] = { GL_CLAMP_TO_EDGE, GL_REPEAT, GL_CLAMP_TO_BORDER };
        static const GLfloat clear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        GLint wrap = wraps[i >> 1];
        GLint filter = (i & 1) ? GL_LINEAR : GL_NEAREST;
        gl.SamplerParameteri(s_samplers[i], GL_TEXTURE_WRAP_S, wrap);
        gl.SamplerParameteri(s_samplers[i], GL_TEXTURE_WRAP_T, wrap);
        gl.SamplerParameterfv(s_samplers[i], GL_TEXTURE_BORDER_COLOR, clear);
        gl.SamplerParameteri(s_samplers[i], GL_TEXTURE_MIN_FILTER, filter);
        gl.SamplerParameteri(s_samplers[i], GL_TEXTURE_MAG_FILTER, filter);
    }
    s_anisoMax = 0.0f;
    if (SDL_GL_ExtensionSupported("GL_EXT_texture_filter_anisotropic")
        || SDL_GL_ExtensionSupported("GL_ARB_texture_filter_anisotropic"))
        gl.GetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &s_anisoMax);
    gl.GetError();
    if (s_anisoMax > 0.0f)
        printf("port: anisotropic filtering up to %gx\n", s_anisoMax);
    else
        printf("port: no anisotropic filtering on this driver\n");
    gl_applySamplers();

    gl.ActiveTexture(GL_TEXTURE0);
    gl.GenTextures(1, &s_white);
    gl.BindTexture(GL_TEXTURE_2D, s_white);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_BGRA, GL_UNSIGNED_BYTE, &white);
    gl.GenTextures(1, &s_frameTex);
    gl.BindTexture(GL_TEXTURE_2D, s_frameTex);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, s_width, s_height, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, NULL);
    /* clamped: smoothed at sizes that aren't whole multiples, a repeating edge would take in the
       opposite one */
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);

    /* the frame-sized copy reads go through */
    gl.GenTextures(1, &s_readTex);
    gl.BindTexture(GL_TEXTURE_2D, s_readTex);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, s_width, s_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    gl.GenFramebuffers(1, &s_readFbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, s_readFbo);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_readTex, 0);

    s_aaBuilt = s_aa;
    if (s_aa) {
        s_smaaOk = gl_smaaInit();
        if (s_smaaOk)
            printf("port: anti-aliasing %s\n", s_smaaPresets[s_aa]);
        else {
            fprintf(stderr, "port: OpenGL: SMAA didn't build; presenting without it\n");
            gl_smaaFree();
        }
    }

    {
        int tw, th;

        gl_wantedTarget(&tw, &th);
        if (!gl_setTarget(tw, th))
            return 0;
    }
    gl.ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    gl.ClearDepth(1.0);
    gl.DepthMask(GL_TRUE);
    gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    return 1;
}

int __cdecl port_GpuInit(int width, int height)
{
    SDL_Window *window = port_GetWindow();
    SDL_GLContext previous = SDL_GL_GetCurrentContext();

    if (s_ctx)
        return 1;
    if (!window || !(SDL_GetWindowFlags(window) & SDL_WINDOW_OPENGL))
        return 0;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    s_ctx = SDL_GL_CreateContext(window);
    if (!s_ctx) {
        fprintf(stderr, "port: OpenGL 3.3: %s\n", SDL_GetError());
        if (previous)
            SDL_GL_MakeCurrent(window, previous);
        return 0;
    }
    s_width = width;
    s_height = height;
    s_fw = (float)width + 2.0f * s_wide;
    s_scratch = malloc((size_t)width * height * sizeof(*s_scratch));
    if (!s_scratch || !gl_load() || !gl_createObjects()) {
        port_GpuShutdown();
        return 0;
    }
    if (s_vsync && SDL_GL_SetSwapInterval(-1) != 0 && SDL_GL_SetSwapInterval(1) != 0)
        fprintf(stderr, "port: vsync: %s\n", SDL_GetError());
    else if (!s_vsync)
        SDL_GL_SetSwapInterval(0);
    if (s_vsync)
        printf("port: vsync: swap interval %d\n", SDL_GL_GetSwapInterval());  /* -1 adaptive */
    snprintf(s_name, sizeof(s_name), "OpenGL %s, %s", (const char *)gl.GetString(GL_VERSION),
             (const char *)gl.GetString(GL_RENDERER));
    printf("port: renderer %s\n", s_name);
    memset(&s_state, 0, sizeof(s_state));
    return 1;
}

static GLsync s_presentFence;  /* gl_frameQueue: the last frame presented */

void __cdecl port_GpuShutdown(void)
{
    int i;

    if (s_ctx && gl_activate()) {
        if (gl.DeleteSync && s_presentFence)
            gl.DeleteSync(s_presentFence);
        s_presentFence = 0;
        if (gl.DeleteSync)
            gl_depthFree();
        for (i = 0; i < PORT_GPU_MAX_TEXTURES; i++) {
            if (s_tex[i])
                gl.DeleteTextures(1, &s_tex[i]);
            s_tex[i] = 0;
        }
        if (gl.DeleteProgram) {
            gl.DeleteProgram(s_prog);
            gl.DeleteProgram(s_blitProg);
            gl.DeleteProgram(s_sharpProg);
            gl.DeleteSamplers(6, s_samplers);
            gl.DeleteTextures(1, &s_white);
            gl.DeleteTextures(1, &s_frameTex);
            gl.DeleteTextures(1, &s_fboColour);
            gl.DeleteRenderbuffers(1, &s_fboDepth);
            gl.DeleteFramebuffers(1, &s_fbo);
            gl.DeleteFramebuffers(1, &s_readFbo);
            gl.DeleteTextures(1, &s_readTex);
            gl.DeleteBuffers(1, &s_vbo);
            gl.DeleteBuffers(1, &s_vbo2);
            gl.DeleteVertexArrays(1, &s_vao);
            gl.DeleteVertexArrays(1, &s_blitVao);
            gl.DeleteProgram(s_meshProg);
            gl.DeleteVertexArrays(1, &s_meshVao);
            gl.DeleteFramebuffers(1, &s_mirFbo);
            gl.DeleteTextures(1, &s_mirColour);
            gl.DeleteRenderbuffers(1, &s_mirDepth);
            for (i = 0; i < 16; i++) {
                if (s_seen[i].query)
                    gl.DeleteQueries(1, &s_seen[i].query);
            }
            for (i = 0; i < s_meshCap; i++) {
                if (s_meshBuf[i])
                    gl.DeleteBuffers(1, &s_meshBuf[i]);
            }
            gl_smaaFree();
        }
    }
    if (s_ctx)
        SDL_GL_DeleteContext(s_ctx);
    s_ctx = NULL;
    s_fbo = s_fboColour = s_fboDepth = s_readFbo = s_readTex = 0;
    s_sharpProg = 0;
    s_sharpTried = 0;
    s_tw = s_th = 0;
    free(s_meshBuf);
    s_meshBuf = NULL;
    free(s_meshUpdated);
    s_meshUpdated = NULL;
    free(s_meshBox);
    s_meshBox = NULL;
    s_meshCap = 0;
    free(s_mirDraw);
    s_mirDraw = NULL;
    s_mirCount = s_mirCap = s_mirMade = 0;
    s_mirFbo = s_mirColour = s_mirDepth = 0;
    memset(s_seen, 0, sizeof(s_seen));
    s_seenNow = NULL;
    s_prog = s_meshProg = 0;
    free(s_scratch);
    s_scratch = NULL;
}

void __cdecl port_GpuSkip(int on)
{
    s_skip = on;
}

void __cdecl port_GpuClear(unsigned int colour, int depth)
{
    GLbitfield mask = 0;

    if (s_skip || !gl_activate())
        return;
    gl_bindTarget();
    if (colour != 0xFFFFFFFF) {
        gl.ClearColor(((colour >> 16) & 0xFF) / 255.0f, ((colour >> 8) & 0xFF) / 255.0f,
                     (colour & 0xFF) / 255.0f, 1.0f);
        mask |= GL_COLOR_BUFFER_BIT;
    }
    if (depth) {
        s_mirCount = s_mirMade = 0;
        gl.DepthMask(GL_TRUE);  /* the depth mask also gates clears */
        mask |= GL_DEPTH_BUFFER_BIT;
    }
    if (mask)
        gl.Clear(mask);
}

void __cdecl port_GpuSetState(const PortGpuState *state)
{
    s_state = *state;
}

void __cdecl port_GpuSetUV2(const float *uv2, int count)
{
    s_uv2 = uv2;
    s_uv2Count = count;
}

void __cdecl port_GpuDrawTriangles(const PortGpuVertex *v, int count)
{
    if (count <= 0)
        return;
    if (s_skip) {
        s_uv2 = NULL;
        return;
    }
    if (count > BATCH_MAX / 8 || (s_state.twin && s_uv2 != NULL)) {
        if (gl_activate())
            gl_drawTriangles(&s_state, v, count);
        return;
    }
    s_uv2 = NULL;
    if (s_batchCount && (s_batchCount + count > BATCH_MAX || memcmp(&s_batchState, &s_state, sizeof(s_state))))
        gl_batchDraw();
    if (!s_batchCount)
        s_batchState = s_state;
    memcpy(s_batch + s_batchCount, v, count * sizeof(*v));
    s_batchCount += count;
}

static void gl_drawTriangles(const PortGpuState *s, const PortGpuVertex *v, int count)
{
    gl_bindTarget();
    gl.UseProgram(s_prog);
    gl.BindVertexArray(s_vao);
    gl.BindBuffer(GL_ARRAY_BUFFER, s_vbo);
    gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)count * sizeof(*v), v, GL_STREAM_DRAW);
    if (s->twin && s_uv2 != NULL && s_uv2Count >= count) {
        gl.BindBuffer(GL_ARRAY_BUFFER, s_vbo2);
        gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)count * 2 * sizeof(float), s_uv2, GL_STREAM_DRAW);
        gl.EnableVertexAttribArray(4);
        gl.VertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void *)0);
        gl.BindBuffer(GL_ARRAY_BUFFER, s_vbo);
        gl.Uniform1i(s_fsMain.twin, 1);
    } else {
        gl.DisableVertexAttribArray(4);
        gl.VertexAttrib2f(4, 0.0f, 0.0f);
        gl.Uniform1i(s_fsMain.twin, 0);
    }
    s_uv2 = NULL;
    gl_applyState(&s_fsMain, s, 0);
    gl.DrawArrays(GL_TRIANGLES, 0, count);
}

/* the state's texture, its fragment shader uniforms in u's program, the blend, the depth and the
   culling; zBuffer also when forced (the meshes) */
static void gl_applyState(FsUniforms *u, const PortGpuState *s, int zBuffer)
{
    int slot = s->texture;

    gl.ActiveTexture(GL_TEXTURE0);
    if (slot > 0 && slot < PORT_GPU_MAX_TEXTURES && s_tex[slot]) {
        gl.BindTexture(GL_TEXTURE_2D, s_tex[slot]);
        gl.Uniform1i(u->hasTex, 1);
    } else {
        gl.BindTexture(GL_TEXTURE_2D, s_white);
        gl.Uniform1i(u->hasTex, 0);
    }
    gl.BindSampler(0, s_samplers[(s->wrap & 3) * 2 + (s->filter ? 1 : 0)]);
    if (s->mix > 0.0f && slot > 0 && s->texture2 > 0 && s->texture2 < PORT_GPU_MAX_TEXTURES && s_tex[s->texture2]) {
        /* --fps: a flipbook's next frame cross-faded in (d3d_port.c) */
        gl.ActiveTexture(GL_TEXTURE1);
        gl.BindTexture(GL_TEXTURE_2D, s_tex[s->texture2]);
        gl.BindSampler(1, s_samplers[(s->wrap & 3) * 2 + (s->filter ? 1 : 0)]);
        gl.ActiveTexture(GL_TEXTURE0);
        gl.Uniform1f(u->mix, s->mix);
    } else {
        gl.Uniform1f(u->mix, 0.0f);
    }
    if (s->sphere) {
        int all = s->texture2;

        gl.ActiveTexture(GL_TEXTURE1);
        gl.BindTexture(GL_TEXTURE_2D, all > 0 && all < PORT_GPU_MAX_TEXTURES && s_tex[all] ? s_tex[all] : s_white);
        gl.BindSampler(1, s_samplers[1]);  /* clamped, bilinear */
        gl.ActiveTexture(GL_TEXTURE0);
    }
    gl.Uniform1i(u->sphere, s->sphere);
    if (s->water > 0.0f && s_mirMade && !s_mirroring) {
        gl.ActiveTexture(GL_TEXTURE1);
        gl.BindTexture(GL_TEXTURE_2D, s_mirColour);
        gl.BindSampler(1, 0);  /* the picture's own: clamped, bilinear */
        gl.ActiveTexture(GL_TEXTURE0);
        gl.Uniform4f(u->water, s->water, 0.0f, 1.0f / s_tw, 1.0f / s_th);
    } else {
        gl.Uniform4f(u->water, s_mirroring && s->opaque ? -1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
    }
    gl.Uniform1i(u->modulate, s->modulate);
    gl.Uniform1i(u->fog, s->fog);
    gl.Uniform3f(u->fogColour, ((s->fogColour >> 16) & 0xFF) / 255.0f,
                ((s->fogColour >> 8) & 0xFF) / 255.0f, (s->fogColour & 0xFF) / 255.0f);
    gl.Uniform1f(u->fogStart, s->fogStart);
    gl.Uniform1f(u->fogEnd, s->fogEnd);
    if (s->fog == 2 && (!u->fogTableValid || memcmp(u->fogTableSent, s->fogTable, 64))) {
        GLfloat t[64];
        int i;

        for (i = 0; i < 64; i++)
            t[i] = (GLfloat)s->fogTable[i];
        gl.Uniform1fv(u->fogTable, 64, t);
        memcpy(u->fogTableSent, s->fogTable, 64);
        u->fogTableValid = 1;
    }
    gl.Uniform1i(u->alphaTest, s->alphaTest);
    gl.Uniform1i(u->alphaFunc, s->alphaFunc & 7);
    gl.Uniform1f(u->alphaRef, (float)s->alphaRef);

    gl.Uniform1f(u->depthMul, s->depthBias ? 1.0f - 1.0f / 1024.0f : 1.0f);
    gl.Uniform1i(u->alphaVertex, s->alphaVertex);
    gl.Uniform1i(u->colourAdd, s->colourAdd);
    gl.Uniform3f(u->constant, ((s->constant >> 16) & 0xFF) / 255.0f, ((s->constant >> 8) & 0xFF) / 255.0f,
                 (s->constant & 0xFF) / 255.0f);
    gl.Uniform1i(u->zBuffer, s->zBuffer || zBuffer);
    if (s->opaque) {
        gl.Disable(GL_BLEND);
    } else {
        gl.Enable(GL_BLEND);
        gl.BlendFunc(s_blendSrc[s->blend & 3], s_blendDst[s->blend & 3]);
    }
    if (s->zEnable) {
        /* Direct3D's z-enable gates the test and the write together, as GL's depth test does */
        gl.Enable(GL_DEPTH_TEST);
        gl.DepthFunc(s_cmp[s->zFunc & 7]);
        gl.DepthMask(s->zWrite ? GL_TRUE : GL_FALSE);
    } else {
        gl.Disable(GL_DEPTH_TEST);
    }
    /* the target's rows go up, so a winding clockwise on the screen is anticlockwise to GL: its
       front face */
    if (s->cull == PORT_CULL_CW || s->cull == PORT_CULL_CCW) {
        gl.Enable(GL_CULL_FACE);
        gl.CullFace(s->cull == PORT_CULL_CW ? GL_FRONT : GL_BACK);
    } else {
        gl.Disable(GL_CULL_FACE);
    }
}

/* --- meshes */

static void mirror_Keep(int mesh, int strip, int first, int count, const PortGpuMeshState *m);

static GLuint *gl_mesh(int mesh)
{
    return mesh > 0 && mesh <= s_meshCap && s_meshBuf[mesh - 1] ? &s_meshBuf[mesh - 1] : NULL;
}

static void mesh_Box(int i, const PortGpuMeshVertex *v, int count)
{
    float *b = s_meshBox[i];
    int k;

    memset(b, 0, sizeof(s_meshBox[i]));
    for (k = 0; k < count; k++) {
        const float *p = &v[k].x;
        int j;

        for (j = 0; j < 3; j++) {
            if (k == 0 || p[j] < b[j])
                b[j] = p[j];
            if (k == 0 || p[j] > b[j + 3])
                b[j + 3] = p[j];
        }
    }
}

int __cdecl port_GpuMeshCreate(const PortGpuMeshVertex *v, int count)
{
    int i;

    if (!gl_activate())
        return 0;
    for (i = 0; i < s_meshCap && s_meshBuf[i]; i++)
        ;
    if (i == s_meshCap) {
        int cap = s_meshCap ? s_meshCap * 2 : 1024;
        GLuint *grown = realloc(s_meshBuf, cap * sizeof(*grown));
        unsigned int *updated;
        float (*box)[6];

        if (!grown)
            return 0;
        memset(grown + s_meshCap, 0, (cap - s_meshCap) * sizeof(*grown));
        s_meshBuf = grown;
        updated = realloc(s_meshUpdated, cap * sizeof(*updated));
        if (!updated)
            return 0;
        memset(updated + s_meshCap, 0, (cap - s_meshCap) * sizeof(*updated));
        s_meshUpdated = updated;
        box = realloc(s_meshBox, cap * sizeof(*box));
        if (!box)
            return 0;
        s_meshBox = box;
        s_meshCap = cap;
    }
    mesh_Box(i, v, count);
    gl.GenBuffers(1, &s_meshBuf[i]);
    gl.BindBuffer(GL_ARRAY_BUFFER, s_meshBuf[i]);
    gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(count > 0 ? count : 0) * sizeof(*v), v, GL_STATIC_DRAW);
    return i + 1;
}

void __cdecl port_GpuMeshUpdate(int mesh, const PortGpuMeshVertex *v, int count)
{
    GLuint *buf = gl_mesh(mesh);

    if (!buf || count < 0 || !gl_activate())
        return;
    s_meshUpdated[mesh - 1] = ++s_meshUpdates;
    mesh_Box(mesh - 1, v, count);
    gl.BindBuffer(GL_ARRAY_BUFFER, *buf);
    gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)count * sizeof(*v), v, GL_DYNAMIC_DRAW);
}

void __cdecl port_GpuMeshFree(int mesh)
{
    GLuint *buf = gl_mesh(mesh);

    if (!buf || !gl_activate())
        return;
    gl.DeleteBuffers(1, buf);
    *buf = 0;
}

/* a x b for Direct3D's row-vector matrices */
static void mat_Mul(float o[4][4], const float a[4][4], const float b[4][4])
{
    int i, j;

    for (i = 0; i < 4; i++)
        for (j = 0; j < 4; j++)
            o[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j] + a[i][3] * b[3][j];
}

void __cdecl port_GpuMirrorKeep(int on)
{
    s_mirKeep = on;
    if (!on)
        s_mirCount = s_mirMade = 0;
}

static void mirror_Keep(int mesh, int strip, int first, int count, const PortGpuMeshState *m)
{
    MirrorDraw *d;

    if (s_mirCount == s_mirCap) {
        int cap = s_mirCap ? s_mirCap * 2 : 512;

        d = realloc(s_mirDraw, cap * sizeof(*d));
        if (!d)
            return;
        s_mirDraw = d;
        s_mirCap = cap;
    }
    d = &s_mirDraw[s_mirCount++];
    d->mesh = mesh;
    d->strip = strip;
    d->first = first;
    d->count = count;
    d->updated = s_meshUpdated[mesh - 1];
    d->state = s_state;
    d->m = *m;
}

/* the picture at the target's size; 0 if it can't be */
static int mirror_Target(void)
{
    int w = s_tw, h = s_th;

    if (s_mirFbo && s_mirW == w && s_mirH == h)
        return 1;
    if (s_mirFbo) {
        gl.DeleteFramebuffers(1, &s_mirFbo);
        gl.DeleteTextures(1, &s_mirColour);
        gl.DeleteRenderbuffers(1, &s_mirDepth);
    }
    gl.ActiveTexture(GL_TEXTURE0);
    gl.GenTextures(1, &s_mirColour);
    gl.BindTexture(GL_TEXTURE_2D, s_mirColour);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    gl.GenRenderbuffers(1, &s_mirDepth);
    gl.BindRenderbuffer(GL_RENDERBUFFER, s_mirDepth);
    gl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    gl.GenFramebuffers(1, &s_mirFbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, s_mirFbo);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_mirColour, 0);
    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, s_mirDepth);
    s_mirW = w;
    s_mirH = h;
    return gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

/* The part of the frame the mesh covers, in the game's NDC (its -1..1 is the 640 columns; a wide view goes past
   them), from its box's edges cut at the eye. 0 if it is off the screen. */
static int mirror_Rect(int mesh, const PortGpuMeshState *m, float r[4])
{
    const float *b = s_meshBox[mesh - 1], wide = s_fw / s_width, pad = 0.04f;  /* the ripples reach past it */
    float wv[4][4], c[4][4], q[8][4];
    int i, j, k, any = 0;

    mat_Mul(wv, m->world, m->view);
    mat_Mul(c, wv, m->proj);
    for (i = 0; i < 8; i++)
        for (j = 0; j < 4; j++)
            q[i][j] = b[i & 1 ? 3 : 0] * c[0][j] + b[i & 2 ? 4 : 1] * c[1][j] + b[i & 4 ? 5 : 2] * c[2][j] + c[3][j];
    for (i = 0; i < 8; i++) {
        for (k = 1; k < 8; k <<= 1) {
            const float *e = q[i], *f = q[i ^ k];
            float t, w, x, y;

            if (e[3] < 1.0f) {
                if (f[3] < 1.0f)
                    continue;
                t = (1.0f - e[3]) / (f[3] - e[3]);
            } else {
                t = 0.0f;
            }
            w = e[3] + (f[3] - e[3]) * t;
            x = (e[0] + (f[0] - e[0]) * t) / w;
            y = (e[1] + (f[1] - e[1]) * t) / w;
            if (!any || x < r[0])
                r[0] = x;
            if (!any || y < r[1])
                r[1] = y;
            if (!any || x > r[2])
                r[2] = x;
            if (!any || y > r[3])
                r[3] = y;
            any = 1;
        }
    }
    if (!any)
        return 0;
    r[0] = r[0] - pad < -wide ? -wide : r[0] - pad;
    r[1] = r[1] - pad < -1.0f ? -1.0f : r[1] - pad;
    r[2] = r[2] + pad > wide ? wide : r[2] + pad;
    r[3] = r[3] + pad > 1.0f ? 1.0f : r[3] + pad;
    return r[0] < r[2] && r[1] < r[3];
}

/* whether any of a kept mesh can be in the picture: above the plane, and in the rectangle seen by view */
static int mirror_Sees(const MirrorDraw *d, const float view[4][4])
{
    const float *b = s_meshBox[d->mesh - 1];
    float c[3], w[3], v[3], radius = 0.0f, scale = 0.0f;
    int i, k;

    for (i = 0; i < 3; i++) {
        const float *row = d->m.world[i];
        float s = row[0] * row[0] + row[1] * row[1] + row[2] * row[2], h = (b[i + 3] - b[i]) * 0.5f;

        c[i] = (b[i] + b[i + 3]) * 0.5f;
        radius += h * h;
        if (s > scale)
            scale = s;
    }
    radius = sqrtf(radius * scale);
    for (k = 0; k < 3; k++)
        w[k] = c[0] * d->m.world[0][k] + c[1] * d->m.world[1][k] + c[2] * d->m.world[2][k] + d->m.world[3][k];
    if (w[0] * s_mirPlane[0] + w[1] * s_mirPlane[1] + w[2] * s_mirPlane[2] + s_mirPlane[3] < -radius)
        return 0;
    for (k = 0; k < 3; k++)
        v[k] = w[0] * view[0][k] + w[1] * view[1][k] + w[2] * view[2][k] + view[3][k];
    for (i = 0; i < 4; i++) {  /* x - left w >= 0, y - bottom w >= 0, right w - x >= 0, top w - y >= 0 */
        const float sign = i < 2 ? 1.0f : -1.0f;
        float n[4];

        for (k = 0; k < 4; k++)
            n[k] = sign * (d->m.proj[k][i & 1] - s_mirRect[i] * d->m.proj[k][3]);
        if (v[0] * n[0] + v[1] * n[1] + v[2] * n[2] + n[3]
            < -radius * sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]))
            return 0;
    }
    return 1;
}

static WaterSeen *water_Seen(int mesh)
{
    static int next;
    WaterSeen *w;
    int i;

    for (i = 0; i < 16 && s_seen[i].mesh != mesh; i++)
        ;
    if (i == 16) {
        i = next++ % 16;
        s_seen[i].mesh = mesh;
        s_seen[i].asked = s_seen[i].hidden = 0;
    }
    w = &s_seen[i];
    if (!w->query)
        gl.GenQueries(1, &w->query);
    if (w->asked) {
        GLuint done = 0, any = 1;

        gl.GetQueryObjectuiv(w->query, GL_QUERY_RESULT_AVAILABLE, &done);
        if (done) {
            gl.GetQueryObjectuiv(w->query, GL_QUERY_RESULT, &any);
            w->hidden = !any;
            w->asked = 0;
        }
    }
    return w;
}

int __cdecl port_GpuMirror(const float p[4], int mesh, const PortGpuMeshState *water, float steps)
{
    const PortGpuState was = s_state;
    float m[4][4], r[4];
    int i, j, x, y;

    if (s_skip || !s_mirCount || !gl_mesh(mesh) || !gl_activate() || !mirror_Rect(mesh, water, r))
        return 0;
    s_seenNow = water_Seen(mesh);
    if (s_seenNow->hidden)
        return 0;
    if (s_mirMade && fabsf(p[0] - s_mirPlane[0]) + fabsf(p[1] - s_mirPlane[1]) + fabsf(p[2] - s_mirPlane[2]) < 0.001f
        && fabsf(p[3] - s_mirPlane[3]) < 0.5f) {
        if (r[0] >= s_mirRect[0] && r[1] >= s_mirRect[1] && r[2] <= s_mirRect[2] && r[3] <= s_mirRect[3])
            return 1;
    }
    if (!mirror_Target())
        return 0;
    memcpy(s_mirPlane, p, sizeof(s_mirPlane));
    memcpy(s_mirRect, r, sizeof(s_mirRect));
    s_mirEye = p[3];                /* the eye, -t x R' of the view's rotation and move */
    for (i = 0; i < 3; i++)
        s_mirEye -= p[i] * (water->view[3][0] * water->view[i][0] + water->view[3][1] * water->view[i][1]
                            + water->view[3][2] * water->view[i][2]);
    s_mirPhase = fmodf(steps, 16.0f) / 16.0f;  /* 4096 a step */
    for (i = 0; i < 4; i++)  /* a point p goes to p - 2 (p . plane) n */
        for (j = 0; j < 4; j++)
            m[i][j] = (i == j) - (j < 3 ? 2.0f * p[i] * p[j] : 0.0f);
    s_mirroring = 1;
    gl_bindTarget();
    x = (int)((r[0] * s_width / s_fw + 1.0f) * 0.5f * s_mirW);
    y = (int)((r[1] + 1.0f) * 0.5f * s_mirH);
    gl.Enable(GL_SCISSOR_TEST);
    gl.Scissor(x, y, (int)((r[2] * s_width / s_fw + 1.0f) * 0.5f * s_mirW) + 1 - x,
               (int)((r[3] + 1.0f) * 0.5f * s_mirH) + 1 - y);
    gl.DepthMask(GL_TRUE);
    gl.ClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    gl.Enable(GL_CLIP_DISTANCE0);
    for (i = 0; i < s_mirCount; i++) {
        MirrorDraw *d = &s_mirDraw[i];
        PortGpuMeshState ms = d->m;

        if (!gl_mesh(d->mesh) || s_meshUpdated[d->mesh - 1] != d->updated)
            continue;
        mat_Mul(ms.view, m, d->m.view);
        if (!mirror_Sees(d, ms.view))
            continue;
        s_state = d->state;
        /* mirrored, a triangle winds the other way */
        s_state.cull = s_state.cull == PORT_CULL_CW ? PORT_CULL_CCW : s_state.cull == PORT_CULL_CCW ? PORT_CULL_CW : 0;
        port_GpuDrawMesh(d->mesh, d->strip, d->first, d->count, &ms);
    }
    gl.Disable(GL_CLIP_DISTANCE0);
    gl.Disable(GL_SCISSOR_TEST);
    s_mirroring = 0;
    s_mirMade = 1;
    s_state = was;
    gl_bindTarget();
    return 1;
}

void __cdecl port_GpuDrawMesh(int mesh, int strip, int first, int count, const PortGpuMeshState *m)
{
    GLuint *buf = gl_mesh(mesh);
    float wv[4][4], n[3][3], det, pos[PORT_GPU_MAX_LIGHTS][3], colour[PORT_GPU_MAX_LIGHTS][3],
        range[PORT_GPU_MAX_LIGHTS], att[PORT_GPU_MAX_LIGHTS][3];
    int i, lights;

    if (s_skip || !buf || count <= 0 || !gl_activate())
        return;
    if (s_mirKeep && !s_mirroring && s_state.zEnable && s_state.zWrite)
        mirror_Keep(mesh, strip, first, count, m);
    gl_bindTarget();
    gl.UseProgram(s_meshProg);
    if (s_mirroring) {      /* the plane as the mesh has it: p x world . plane is p . (world x plane) */
        const float *q = s_mirPlane;
        float clip[4];

        for (i = 0; i < 4; i++)
            clip[i] = m->world[i][0] * q[0] + m->world[i][1] * q[1] + m->world[i][2] * q[2] + m->world[i][3] * q[3];
        gl.Uniform4f(u_meshClip, clip[0], clip[1], clip[2], clip[3]);
        for (i = 0; i < 4; i++)     /* 65536 a turn */
            clip[i] = (m->world[i][0] * 133.0f + m->world[i][2] * 150.0f) / 65536.0f;
        gl.Uniform4f(u_meshWarpAngle, clip[0], clip[1], clip[2], clip[3]);
        gl.Uniform4f(u_meshWarp, s_mirEye, s_mirPhase, 2.0f / s_fw, 2.0f / s_height);
    } else {
        gl.Uniform4f(u_meshWarp, 0.0f, 0.0f, 0.0f, 0.0f);
    }
    gl.BindVertexArray(s_meshVao);
    gl.BindBuffer(GL_ARRAY_BUFFER, *buf);
    gl.EnableVertexAttribArray(0);
    gl.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(PortGpuMeshVertex), (void *)0);
    gl.EnableVertexAttribArray(1);
    gl.VertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(PortGpuMeshVertex), (void *)12);
    gl.EnableVertexAttribArray(2);  /* D3DCOLOR: B, G, R, A in memory */
    gl.VertexAttribPointer(2, GL_BGRA, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(PortGpuMeshVertex), (void *)24);
    gl.EnableVertexAttribArray(3);
    gl.VertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(PortGpuMeshVertex), (void *)28);

    mat_Mul(wv, m->world, m->view);
    gl.UniformMatrix4fv(u_meshWorldView, 1, GL_FALSE, &wv[0][0]);
    gl.UniformMatrix4fv(u_meshProj, 1, GL_FALSE, &m->proj[0][0]);
    /* the normals' matrix N, the inverse transpose of worldView's 3x3, for row vectors (normal x N):
       inverse[i][j] is cofactor[j][i] / det, so N[i][j] is cofactor[i][j] / det. Sent as it is,
       like the others. */
    det = wv[0][0] * (wv[1][1] * wv[2][2] - wv[1][2] * wv[2][1])
        - wv[0][1] * (wv[1][0] * wv[2][2] - wv[1][2] * wv[2][0])
        + wv[0][2] * (wv[1][0] * wv[2][1] - wv[1][1] * wv[2][0]);
    det = det != 0.0f ? 1.0f / det : 0.0f;
    n[0][0] = (wv[1][1] * wv[2][2] - wv[1][2] * wv[2][1]) * det;
    n[0][1] = -(wv[1][0] * wv[2][2] - wv[1][2] * wv[2][0]) * det;
    n[0][2] = (wv[1][0] * wv[2][1] - wv[1][1] * wv[2][0]) * det;
    n[1][0] = -(wv[0][1] * wv[2][2] - wv[0][2] * wv[2][1]) * det;
    n[1][1] = (wv[0][0] * wv[2][2] - wv[0][2] * wv[2][0]) * det;
    n[1][2] = -(wv[0][0] * wv[2][1] - wv[0][1] * wv[2][0]) * det;
    n[2][0] = (wv[0][1] * wv[1][2] - wv[0][2] * wv[1][1]) * det;
    n[2][1] = -(wv[0][0] * wv[1][2] - wv[0][2] * wv[1][0]) * det;
    n[2][2] = (wv[0][0] * wv[1][1] - wv[0][1] * wv[1][0]) * det;
    gl.UniformMatrix3fv(u_meshNormal, 1, GL_FALSE, &n[0][0]);
    gl.Uniform3f(u_meshAmbient, m->ambient[0], m->ambient[1], m->ambient[2]);
    lights = m->lights < 0 ? 0 : m->lights > PORT_GPU_MAX_LIGHTS ? PORT_GPU_MAX_LIGHTS : m->lights;
    for (i = 0; i < lights; i++) {
        const PortGpuLight *l = &m->light[i];
        int k;

        for (k = 0; k < 3; k++) {
            pos[i][k] = l->pos[0] * m->view[0][k] + l->pos[1] * m->view[1][k] + l->pos[2] * m->view[2][k]
                      + m->view[3][k];
            colour[i][k] = l->colour[k];
            att[i][k] = l->att[k];
        }
        range[i] = l->range;
    }
    gl.Uniform1i(u_meshLights, lights);
    gl.Uniform1i(u_meshWeights, m->weights);
    if (lights) {
        gl.Uniform3fv(u_meshLightPos, lights, &pos[0][0]);
        gl.Uniform3fv(u_meshLightColour, lights, &colour[0][0]);
        gl.Uniform1fv(u_meshLightRange, lights, range);
        gl.Uniform3fv(u_meshLightAtt, lights, &att[0][0]);
    }
    gl_applyState(&s_fsMesh, &s_state, 1);
    if (s_seenNow && !s_mirroring && !s_seenNow->asked) {
        gl.BeginQuery(GL_ANY_SAMPLES_PASSED, s_seenNow->query);
        gl.DrawArrays(strip ? GL_TRIANGLE_STRIP : GL_TRIANGLES, first, count);
        gl.EndQuery(GL_ANY_SAMPLES_PASSED);
        s_seenNow->asked = 1;
    } else {
        gl.DrawArrays(strip ? GL_TRIANGLE_STRIP : GL_TRIANGLES, first, count);
    }
    if (!s_mirroring)
        s_seenNow = NULL;
    gl.BindVertexArray(s_vao);
}

/* The bilinear samplers' minification and anisotropy, from the settings. Point sampling (the
   game's filter off) stays as it is. */
static void gl_applySamplers(void)
{
    int i;

    for (i = 1; i < 6; i += 2) {
        gl.SamplerParameteri(s_samplers[i], GL_TEXTURE_MIN_FILTER,
                             s_mipmaps ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
        if (s_anisoMax > 0.0f) {
            float a = s_aniso > 1 ? (float)s_aniso : 1.0f;

            gl.SamplerParameterf(s_samplers[i], GL_TEXTURE_MAX_ANISOTROPY, a < s_anisoMax ? a : s_anisoMax);
        }
    }
    gl.GetError();
}

void __cdecl port_GpuSetMipmaps(int on)
{
    s_mipmaps = on;
    if (s_ctx != NULL && s_samplers[1] && gl_activate())
        gl_applySamplers();
}

void __cdecl port_GpuSetAniso(int n)
{
    s_aniso = n;
    if (s_ctx != NULL && s_samplers[1] && gl_activate())
        gl_applySamplers();
}

/* Upload w x h texels (0xAARRGGBB) to the bound texture as level 0 and its whole mip chain, each
   level a 2x2 box of the one above. The colour is averaged weighted by alpha, so the colour under
   transparent texels (often black) doesn't darken the edges of cutouts at a distance; the alpha
   is the plain average. */
static void gl_uploadMips(const unsigned int *texels, int w, int h)
{
    static unsigned int buf[2][512 * 512];
    const unsigned int *src = texels;
    unsigned int *dst;
    int level = 0, nw, nh, x, y, i, k, sx, sy;
    unsigned int sum[4], wsum, c;

    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, texels);
    while ((w > 1 || h > 1) && level < 15) {
        nw = w > 1 ? w / 2 : 1;
        nh = h > 1 ? h / 2 : 1;
        if (nw * nh > 512 * 512)
            break;
        dst = buf[level & 1];
        for (y = 0; y < nh; y++) {
            for (x = 0; x < nw; x++) {
                sum[0] = sum[1] = sum[2] = sum[3] = 0;
                wsum = 0;
                for (i = 0; i < 4; i++) {
                    sx = x * 2 + (i & 1);
                    sy = y * 2 + (i >> 1);
                    c = src[(sy < h ? sy : h - 1) * w + (sx < w ? sx : w - 1)];
                    k = c >> 24;
                    sum[3] += k;
                    sum[0] += ((c >> 16) & 255) * k;
                    sum[1] += ((c >> 8) & 255) * k;
                    sum[2] += (c & 255) * k;
                    wsum += k;
                }
                if (wsum == 0) {
                    /* fully transparent: the plain average */
                    sum[0] = sum[1] = sum[2] = 0;
                    for (i = 0; i < 4; i++) {
                        sx = x * 2 + (i & 1);
                        sy = y * 2 + (i >> 1);
                        c = src[(sy < h ? sy : h - 1) * w + (sx < w ? sx : w - 1)];
                        sum[0] += (c >> 16) & 255;
                        sum[1] += (c >> 8) & 255;
                        sum[2] += c & 255;
                    }
                    wsum = 4;
                }
                dst[y * nw + x] = ((sum[3] + 2) / 4) << 24 | ((sum[0] + wsum / 2) / wsum) << 16
                                  | ((sum[1] + wsum / 2) / wsum) << 8 | ((sum[2] + wsum / 2) / wsum);
            }
        }
        level++;
        gl.TexImage2D(GL_TEXTURE_2D, level, GL_RGBA8, nw, nh, 0, GL_BGRA, GL_UNSIGNED_BYTE, dst);
        src = dst;
        w = nw;
        h = nh;
    }
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, level);
}

int __cdecl port_GpuCreateTexture(int slot, int w, int h)
{
    if (slot <= 0 || slot >= PORT_GPU_MAX_TEXTURES || !gl_activate())
        return 0;
    if (!s_tex[slot])
        gl.GenTextures(1, &s_tex[slot]);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, s_tex[slot]);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_SHORT_1_5_5_5_REV, NULL);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);  /* one level, as d3d.c's */
    s_texW[slot] = (unsigned short)w;
    s_texH[slot] = (unsigned short)h;
    return gl.GetError() == GL_NO_ERROR;
}

void __cdecl port_GpuFreeTexture(int slot)
{
    if (slot <= 0 || slot >= PORT_GPU_MAX_TEXTURES || !s_tex[slot] || !gl_activate())
        return;
    gl.DeleteTextures(1, &s_tex[slot]);
    s_tex[slot] = 0;
}

void __cdecl port_GpuUploadTexture(int slot, const unsigned short *pixels, int pitch, int argb4444)
{
    if (slot <= 0 || slot >= PORT_GPU_MAX_TEXTURES || !s_tex[slot] || !pixels || !gl_activate())
        return;
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, s_tex[slot]);
    {
        /* to 8 bits a channel (as GL widens them: v * 255 / 31, v * 17) and up with its mips */
        static unsigned int conv[256 * 256];
        int w = s_texW[slot], h = s_texH[slot], x, y;
        unsigned int v;

        if (w > 256 || h > 256)
            return;
        for (y = 0; y < h; y++) {
            const unsigned short *row = (const unsigned short *)((const char *)pixels + (size_t)y * pitch);

            for (x = 0; x < w; x++) {
                v = row[x];
                conv[y * w + x] = argb4444
                    ? (v >> 12) * 17u << 24 | ((v >> 8) & 15) * 17 << 16 | ((v >> 4) & 15) * 17 << 8 | (v & 15) * 17
                    : (v & 0x8000 ? 0xFF000000u : 0) | ((v >> 10) & 31) * 255 / 31 << 16
                      | ((v >> 5) & 31) * 255 / 31 << 8 | (v & 31) * 255 / 31;
            }
        }
        gl_uploadMips(conv, w, h);
    }
}

extern double port_gpuTexMs, port_gpuSwapMs, port_gpuWaitMs;  /* below */
extern int port_gpuTexCount;

static double gl_ms(Uint64 since)
{
    return (double)(SDL_GetPerformanceCounter() - since) * 1000.0 / (double)SDL_GetPerformanceFrequency();
}

int __cdecl port_GpuUploadTextureARGB(int slot, const unsigned int *texels, int w, int h)
{
    Uint64 t0 = SDL_GetPerformanceCounter();

    if (slot <= 0 || slot >= PORT_GPU_MAX_TEXTURES || !s_tex[slot] || !texels || !gl_activate())
        return 0;
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, s_tex[slot]);
    gl_uploadMips(texels, w, h);
    port_gpuTexMs += gl_ms(t0);
    port_gpuTexCount++;
    s_texW[slot] = (unsigned short)w;
    s_texH[slot] = (unsigned short)h;
    return gl.GetError() == GL_NO_ERROR;
}

void __cdecl port_GpuSceneDone(void)
{
    if (s_skip || !s_smaaOk || !gl_activate())
        return;
    gl_smaaRun();
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, s_smaaFbo[SMAA_OUT]);
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, s_fbo);
    gl.BlitFramebuffer(0, 0, s_tw, s_th, 0, 0, s_tw, s_th, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    gl_bindTarget();
}

void __cdecl port_GpuReadFrame(unsigned short *pixels, int pitch)
{
    int y;

    if (!gl_activate())
        return;
    if (s_tw == s_width && s_th == s_height && s_wide == 0.0f) {
        gl_bindTarget();
    } else {
        /* the frame's part of the target (all of it at 4:3), scaled down to the frame first */
        int x0 = (int)(s_wide * s_tw / s_fw + 0.5f), x1 = (int)((s_wide + s_width) * s_tw / s_fw + 0.5f);

        gl.BindFramebuffer(GL_READ_FRAMEBUFFER, s_fbo);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, s_readFbo);
        gl.BlitFramebuffer(x0, 0, x1, s_th, 0, 0, s_width, s_height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        gl.BindFramebuffer(GL_FRAMEBUFFER, s_readFbo);
    }
    gl.PixelStorei(GL_PACK_ALIGNMENT, 2);
    gl.ReadPixels(0, 0, s_width, s_height, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, s_scratch);
    /* GL's rows run bottom up */
    for (y = 0; y < s_height; y++)
        memcpy((char *)pixels + (size_t)y * pitch, s_scratch + (size_t)(s_height - 1 - y) * s_width,
               (size_t)s_width * 2);
    gl_bindTarget();
}

/* a game's --frame-times: what a frame spent in the texture uploads, the swap and the wait after it; the
   game clears them */
double port_gpuTexMs, port_gpuSwapMs, port_gpuWaitMs;
int port_gpuTexCount;

double port_gpuReadMs;  /* --frame-times: time in the depth reads, cleared by frame_port.c */

/* The target's pixel at x, y of the game's frame, a point off it the nearest edge; rows bottom up. */
static void gl_depthPixel(float x, float y, int *px, int *py)
{
    x += s_wide;  /* the game's x, from the target's left */
    *px = x <= 0.0f ? 0 : x >= s_fw ? s_tw - 1 : (int)(x * s_tw / s_fw);
    *py = s_th - 1 - (y <= 0.0f ? 0 : y >= (float)s_height ? s_th - 1 : (int)(y * s_th / s_height));
}

float __cdecl port_GpuReadDepth(float x, float y)
{
    GLfloat d = 1.0f;
    int px, py;
    Uint64 t0 = SDL_GetPerformanceCounter();

    if (!gl_activate() || !s_fbo)
        return -1.0f;
    gl_depthPixel(x, y, &px, &py);
    gl_bindTarget();
    gl.ReadPixels(px, py, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &d);
    port_gpuReadMs += (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency();
    return d;
}

/* port_GpuReadDepthLater's reads: per slot, up to DEPTH_RING in flight, each a pixel buffer the
   read goes to and a fence that says when it's there. */
#define DEPTH_SLOTS 8
#define DEPTH_RING 3

typedef struct DepthSlot {
    GLuint pbo[DEPTH_RING];
    GLsync fence[DEPTH_RING];
    int first, count;  /* the reads in flight, oldest first */
    float last;        /* the newest that has arrived */
    int have;
} DepthSlot;

static DepthSlot s_depth[DEPTH_SLOTS];

static void gl_depthFree(void)
{
    int i, k;

    for (i = 0; i < DEPTH_SLOTS; i++) {
        for (k = 0; k < DEPTH_RING; k++) {
            if (s_depth[i].fence[k])
                gl.DeleteSync(s_depth[i].fence[k]);
            if (s_depth[i].pbo[k])
                gl.DeleteBuffers(1, &s_depth[i].pbo[k]);
        }
    }
    memset(s_depth, 0, sizeof(s_depth));
}

float __cdecl port_GpuReadDepthLater(int slot, float x, float y, int issue)
{
    DepthSlot *d;
    Uint64 t0 = SDL_GetPerformanceCounter();
    int px, py, k;

    if (slot < 0 || slot >= DEPTH_SLOTS || !gl_activate() || !s_fbo)
        return -1.0f;
    d = &s_depth[slot];
    while (d->count > 0) {
        GLenum r;

        k = d->first;
        r = gl.ClientWaitSync(d->fence[k], 0, 0);
        if (r != GL_ALREADY_SIGNALED && r != GL_CONDITION_SATISFIED)
            break;  /* not there yet: the GPU hasn't reached it */
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, d->pbo[k]);
        gl.GetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, sizeof(GLfloat), &d->last);
        gl.DeleteSync(d->fence[k]);
        d->fence[k] = NULL;
        d->have = 1;
        d->first = (k + 1) % DEPTH_RING;
        d->count--;
    }
    if (issue && d->count < DEPTH_RING) {
        k = (d->first + d->count) % DEPTH_RING;
        if (!d->pbo[k]) {
            gl.GenBuffers(1, &d->pbo[k]);
            gl.BindBuffer(GL_PIXEL_PACK_BUFFER, d->pbo[k]);
            gl.BufferData(GL_PIXEL_PACK_BUFFER, sizeof(GLfloat), NULL, GL_STREAM_READ);
        }
        gl_depthPixel(x, y, &px, &py);
        gl_bindTarget();
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, d->pbo[k]);
        gl.ReadPixels(px, py, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, (void *)0);  /* into the buffer, later */
        d->fence[k] = gl.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        d->count++;
    }
    gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);  /* the frame reads go to memory */
    port_gpuReadMs += (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency();
    return d->have ? d->last : -1.0f;
}

void __cdecl port_GpuWriteFrame(const unsigned short *pixels, int pitch, int x, int y, int w, int h)
{
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > s_width)
        w = s_width - x;
    if (y + h > s_height)
        h = s_height - y;
    if (w <= 0 || h <= 0 || !gl_activate())
        return;
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, s_frameTex);
    gl.BindSampler(0, 0);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 2);
    gl.PixelStorei(GL_UNPACK_ROW_LENGTH, pitch / 2);
    gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, s_width, s_height, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, pixels);
    gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    gl_bindTarget();
    gl.UseProgram(s_blitProg);
    gl.BindVertexArray(s_blitVao);
    gl.Uniform4f(u_rect, (float)x / s_width, (float)y / s_height, (float)(x + w) / s_width,
                (float)(y + h) / s_height);
    gl.Disable(GL_BLEND);
    gl.Disable(GL_DEPTH_TEST);
    gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

/* The port's own: as port_GpuWriteFrame, for a picture upscaled 2x, 3x or 4x (fsr.c's
   port_FsrUpscaleFrame, the tex-upscale setting). The rectangle ux, uy, uw, uh (in the frame's
   pixels) of argb, the frame at scale times its size (0xAARRGGBB, rows scale * width apart), goes
   up into the upscaled frame texture (nothing if argb is NULL: it holds the picture already), and
   its rectangle x, y, w, h is drawn, smoothed to the target's size. */
static GLuint s_frameTexHi;
static int s_frameTexHiScale;

void __cdecl port_GpuWriteFrameHi(const unsigned int *argb, int scale, int ux, int uy, int uw, int uh, int x,
                                  int y, int w, int h)
{
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > s_width)
        w = s_width - x;
    if (y + h > s_height)
        h = s_height - y;
    if (w <= 0 || h <= 0 || scale < 2 || !gl_activate())
        return;
    gl.ActiveTexture(GL_TEXTURE0);
    if (!s_frameTexHi || s_frameTexHiScale != scale) {
        if (!s_frameTexHi)
            gl.GenTextures(1, &s_frameTexHi);
        s_frameTexHiScale = scale;
        gl.BindTexture(GL_TEXTURE_2D, s_frameTexHi);
        gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, s_width * scale, s_height * scale, 0, GL_BGRA,
                      GL_UNSIGNED_BYTE, NULL);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    }
    gl.BindTexture(GL_TEXTURE_2D, s_frameTexHi);
    gl.BindSampler(0, 0);
    if (argb != NULL && uw > 0 && uh > 0 && ux >= 0 && uy >= 0 && ux + uw <= s_width && uy + uh <= s_height) {
        gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
        gl.PixelStorei(GL_UNPACK_ROW_LENGTH, s_width * scale);
        gl.TexSubImage2D(GL_TEXTURE_2D, 0, ux * scale, uy * scale, uw * scale, uh * scale, GL_BGRA,
                         GL_UNSIGNED_BYTE, argb + (size_t)uy * scale * s_width * scale + ux * scale);
        gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    }
    gl_bindTarget();
    gl.UseProgram(s_blitProg);
    gl.BindVertexArray(s_blitVao);
    gl.Uniform4f(u_rect, (float)x / s_width, (float)y / s_height, (float)(x + w) / s_width,
                (float)(y + h) / s_height);
    gl.Disable(GL_BLEND);
    gl.Disable(GL_DEPTH_TEST);
    gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

/* --shot: the target as it is presented, at the resolution drawn at, as a 24-bit BMP. */
static char s_shotPath[260];

void port_GpuShot(const char *path)
{
    SDL_strlcpy(s_shotPath, path, sizeof(s_shotPath));
}

static void gl_saveShotFrom(GLuint fbo, int x0, int y0, int s_tw, int s_th);

static void gl_saveShot(void)
{
    gl_saveShotFrom(s_fbo, 0, 0, s_tw, s_th);
}

/* the w x h pixels at x0, y0 of framebuffer fbo (its own names keep the target's, s_tw and s_th) */
static void gl_saveShotFrom(GLuint fbo, int x0, int y0, int s_tw, int s_th)
{
    unsigned char *rgba = malloc((size_t)s_tw * s_th * 4);
    int stride = (s_tw * 3 + 3) & ~3;
    unsigned char *row = calloc(1, (size_t)stride);
    unsigned int h[14];
    FILE *f;
    int x, y;

    if (!rgba || !row || !(f = fopen(s_shotPath, "wb"))) {
        fprintf(stderr, "port: can't write %s\n", s_shotPath);
        free(rgba);
        free(row);
        s_shotPath[0] = 0;
        return;
    }
    gl.BindFramebuffer(GL_FRAMEBUFFER, fbo);
    gl.PixelStorei(GL_PACK_ALIGNMENT, 4);
    gl.ReadPixels(x0, y0, s_tw, s_th, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    /* BITMAPFILEHEADER (from its third byte) and BITMAPINFOHEADER; rows bottom up, as GL's */
    memset(h, 0, sizeof(h));
    h[0] = 14 + 40 + (unsigned int)stride * s_th;  /* file size */
    h[2] = 14 + 40;                                 /* pixel data offset */
    h[3] = 40;
    h[4] = (unsigned int)s_tw;
    h[5] = (unsigned int)s_th;
    h[6] = 1 | (24 << 16);
    fwrite("BM", 1, 2, f);
    fwrite(h, 4, 13, f);
    for (y = 0; y < s_th; y++) {
        const unsigned char *p = rgba + (size_t)y * s_tw * 4;

        for (x = 0; x < s_tw; x++) {
            row[3 * x] = p[4 * x + 2];
            row[3 * x + 1] = p[4 * x + 1];
            row[3 * x + 2] = p[4 * x];
        }
        fwrite(row, 1, (size_t)stride, f);
    }
    fclose(f);
    printf("port: wrote %s (%dx%d)\n", s_shotPath, s_tw, s_th);
    free(rgba);
    free(row);
    s_shotPath[0] = 0;
}

/* A picture presented once gets no second present to take a new shape at. */
void __cdecl port_GpuPictureStart(void)
{
    int tw, th;

    if (!gl_activate())
        return;
    gl_wantedTarget(&tw, &th);
    if (tw != s_tw || th != s_th)
        gl_setTarget(tw, th);
    port_GpuClear(0, 0);
}

/* A held picture is presented over and over: full screen, a swap can stay queued, unseen, for as
   long as no GL work or present follows it. Nothing draws into the target meanwhile. */
static int s_held;
static Uint32 s_heldAt, s_heldGap;

void __cdecl port_GpuPictureShow(void)
{
    if (!gl_activate())
        return;
    port_GpuPresent();
    gl.Finish();
    if (!s_held)
        s_heldGap = 0;
    else if (SDL_GetTicks() - s_heldAt > s_heldGap)
        s_heldGap = SDL_GetTicks() - s_heldAt;
    s_held = 1;
    s_heldAt = SDL_GetTicks();
}

void __cdecl port_GpuPictureKeep(void)
{
    if (s_held && SDL_GetTicks() - s_heldAt >= 15)
        port_GpuPictureShow();
}

unsigned int __cdecl port_GpuPictureEnd(void)
{
    s_held = 0;
    return s_heldGap;
}

/* After each present: wait until the GPU has done the frame before it, so that at most one frame
   is queued between the game and the display. Drivers let the CPU run up to three frames ahead,
   and with vsync each queued frame adds a display refresh between a control and the picture that
   shows it; this keeps it to one (2026-12-02, docs/port.md, "Latency"). */
static void gl_frameQueue(void)
{
    GLsync fence;

    if (!gl.FenceSync || !gl.ClientWaitSync || !gl.DeleteSync)
        return;
    fence = gl.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (s_presentFence) {
        gl.ClientWaitSync(s_presentFence, GL_SYNC_FLUSH_COMMANDS_BIT, 100000000);  /* at most 100 ms */
        gl.DeleteSync(s_presentFence);
    }
    s_presentFence = fence;
}

/* The frame into the window, as large as fits with its aspect kept. */
/* the picture's place in the window, in window coordinates: port_GpuPresent's letterbox */
static void gl_picture(int *x, int *y, int *w, int *h)
{
    int ww = 0, wh = 0;

    SDL_GetWindowSize(port_GetWindow(), &ww, &wh);
    if (ww <= 0 || wh <= 0 || s_tw <= 0 || s_th <= 0) {
        *x = *y = 0;
        *w = s_width;
        *h = s_height;
        return;
    }
    if ((long long)ww * s_th > (long long)wh * s_tw) {
        *h = wh;
        *w = (int)((long long)wh * s_tw / s_th);
    } else {
        *w = ww;
        *h = (int)((long long)ww * s_th / s_tw);
    }
    *x = (ww - *w) / 2;
    *y = (wh - *h) / 2;
}

void __cdecl port_GpuWindowToFrame(int wx, int wy, int *fx, int *fy)
{
    int x, y, w, h;

    gl_picture(&x, &y, &w, &h);
    *fx = (int)floorf((wx - x + 0.5f) * s_width / (float)(w > 0 ? w : 1));
    *fy = (int)floorf((wy - y + 0.5f) * s_height / (float)(h > 0 ? h : 1));
}

void __cdecl port_GpuFrameToWindow(int fx, int fy, int *wx, int *wy)
{
    int x, y, w, h;

    gl_picture(&x, &y, &w, &h);
    *wx = x + (int)floorf((fx + 0.5f) * w / (float)(s_width > 0 ? s_width : 1));
    *wy = y + (int)floorf((fy + 0.5f) * h / (float)(s_height > 0 ? s_height : 1));
}

/* ---- the overlay: the platform's menu (menu.c), drawn on the window over the presented frame, at
   the window's own pixels, so its text is sharp whatever the target's resolution. Its own textures
   (port_GpuOverlayTexture) and a small program of its own; nothing of the game's state changes. */

static PortOverlayFn s_overlay;
static GLuint s_ovProgram, s_ovVao, s_ovVbo, s_ovWhite;
static GLint s_ovSize, s_ovTex;

void port_GpuSetOverlay(PortOverlayFn fn)
{
    s_overlay = fn;
}

static int gl_overlayInit(void)
{
    static const char *vs =
        "#version 330 core\n"
        "layout(location = 0) in vec2 a_pos;\n"
        "layout(location = 1) in vec2 a_uv;\n"
        "layout(location = 2) in vec4 a_colour;\n"
        "uniform vec2 u_size;\n"
        "out vec2 v_uv;\n"
        "out vec4 v_colour;\n"
        "void main() {\n"
        "    gl_Position = vec4(a_pos.x / u_size.x * 2.0 - 1.0, 1.0 - a_pos.y / u_size.y * 2.0, 0.0, 1.0);\n"
        "    v_uv = a_uv;\n"
        "    v_colour = a_colour;\n"
        "}\n";
    static const char *fs =
        "#version 330 core\n"
        "in vec2 v_uv;\n"
        "in vec4 v_colour;\n"
        "uniform sampler2D u_tex;\n"
        "out vec4 o_colour;\n"
        "void main() { o_colour = v_colour * texture(u_tex, v_uv); }\n";
    static const unsigned char white[4] = { 255, 255, 255, 255 };

    if (s_ovProgram)
        return 1;
    s_ovProgram = gl_program(vs, fs);
    if (!s_ovProgram)
        return 0;
    s_ovSize = gl.GetUniformLocation(s_ovProgram, "u_size");
    s_ovTex = gl.GetUniformLocation(s_ovProgram, "u_tex");
    gl.GenVertexArrays(1, &s_ovVao);
    gl.GenBuffers(1, &s_ovVbo);
    gl.BindVertexArray(s_ovVao);
    gl.BindBuffer(GL_ARRAY_BUFFER, s_ovVbo);
    gl.EnableVertexAttribArray(0);
    gl.EnableVertexAttribArray(1);
    gl.EnableVertexAttribArray(2);
    gl.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)0);
    gl.VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)(2 * sizeof(float)));
    gl.VertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)(4 * sizeof(float)));
    gl.BindVertexArray(0);
    s_ovWhite = (GLuint)port_GpuOverlayTexture(0, 1, 1, white);
    return 1;
}

int port_GpuOverlayTexture(int tex, int w, int h, const unsigned char *rgba)
{
    GLuint t = (GLuint)tex;

    if (!gl_activate())
        return 0;
    if (!t)
        gl.GenTextures(1, &t);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, t);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return (int)t;
}

void port_GpuOverlayFreeTexture(int tex)
{
    GLuint t = (GLuint)tex;

    if (t && gl_activate())
        gl.DeleteTextures(1, &t);
}

static int s_ovW, s_ovH;  /* the window's drawable size while the overlay draws */

void port_GpuOverlayDraw(int tex, const PortOverlayVertex *v, int n)
{
    if (!s_ovProgram || n <= 0)
        return;
    gl.UseProgram(s_ovProgram);
    gl.Uniform2f(s_ovSize, (float)s_ovW, (float)s_ovH);
    gl.Uniform1i(s_ovTex, 0);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, tex ? (GLuint)tex : s_ovWhite);
    gl.BindSampler(0, 0);
    gl.BindVertexArray(s_ovVao);
    gl.BindBuffer(GL_ARRAY_BUFFER, s_ovVbo);
    gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)n * sizeof(*v), v, GL_STREAM_DRAW);
    gl.DrawArrays(GL_TRIANGLES, 0, n);
    gl.BindVertexArray(0);
}

/* the overlay over the picture at x, y (from the top), dw x dh, in a window ww x wh */
static void gl_drawOverlay(int ww, int wh, int x, int y, int dw, int dh)
{
    if (!s_overlay || !gl_overlayInit())
        return;
    s_ovW = ww;
    s_ovH = wh;
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.Viewport(0, 0, ww, wh);
    gl.Disable(GL_DEPTH_TEST);
    gl.Disable(GL_CULL_FACE);
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    s_overlay(x, y, dw, dh);
    gl.Disable(GL_BLEND);
    gl.UseProgram(0);  /* the game's draws bind all of theirs again */
}

void __cdecl port_GpuSetScaleFilter(int sharp)
{
    s_sharp = sharp != 0;
}

/* The target into the window's framebuffer (bound) at x, y (from the bottom), dw x dh, larger than it
   is, sharp-bilinear. 0 if the shader doesn't build: it is then for the blit. */
static int gl_presentSharp(int x, int y, int dw, int dh)
{
    if (!s_sharpTried) {
        s_sharpTried = 1;
        s_sharpProg = gl_program(s_sharpVs, s_sharpFs);
        if (s_sharpProg) {
            gl.UseProgram(s_sharpProg);
            gl.Uniform1i(gl.GetUniformLocation(s_sharpProg, "u_tex"), 0);
            u_sharpAt = gl.GetUniformLocation(s_sharpProg, "u_at");
            u_sharpStep = gl.GetUniformLocation(s_sharpProg, "u_step");
        } else {
            fprintf(stderr, "port: OpenGL: the sharp scale filter didn't build; scaling with the linear one\n");
        }
    }
    if (!s_sharpProg)
        return 0;
    gl.Viewport(x, y, dw, dh);
    gl.Disable(GL_BLEND);
    gl.Disable(GL_DEPTH_TEST);
    gl.Disable(GL_CULL_FACE);
    gl.UseProgram(s_sharpProg);
    gl.Uniform2f(u_sharpAt, (float)x, (float)y);
    gl.Uniform2f(u_sharpStep, (float)s_tw / dw, (float)s_th / dh);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, s_fboColour);
    gl.BindSampler(0, s_samplers[1]);  /* clamped, bilinear */
    gl.BindVertexArray(s_blitVao);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);
    gl.BindSampler(0, 0);
    gl.BindVertexArray(0);
    gl.UseProgram(0);  /* the game's draws bind all of theirs again */
    return 1;
}

void __cdecl port_GpuPresent(void)
{
    SDL_Window *window = port_GetWindow();
    int ww, wh, dw, dh, x, y;
    int overlayShot;
    Uint64 t0;

    if (!gl_activate())
        return;
    s_mirCount = s_mirMade = 0;
    overlayShot = s_shotPath[0] && s_overlay;  /* with the menu up, the shot is the window's */
    if (s_shotPath[0] && !overlayShot)
        gl_saveShot();
    SDL_GL_GetDrawableSize(window, &ww, &wh);
    if ((long long)ww * s_th > (long long)wh * s_tw) {
        dh = wh;
        dw = (int)((long long)wh * s_tw / s_th);
    } else {
        dw = ww;
        dh = (int)((long long)ww * s_th / s_tw);
    }
    x = (ww - dw) / 2;
    y = (wh - dh) / 2;
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.Viewport(0, 0, ww, wh);
    gl.ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    gl.Clear(GL_COLOR_BUFFER_BIT);
    if (!s_sharp || dw <= s_tw || dh <= s_th || !gl_presentSharp(x, y, dw, dh)) {
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER, s_fbo);
        gl.BlitFramebuffer(0, 0, s_tw, s_th, x, y, x + dw, y + dh, GL_COLOR_BUFFER_BIT,
                          dw == s_tw && dh == s_th ? GL_NEAREST : GL_LINEAR);
    }
    gl_drawOverlay(ww, wh, x, wh - y - dh, dw, dh);
    if (overlayShot)
        gl_saveShotFrom(0, x, y, dw, dh);
    /* The window's framebuffer for reading too before the swap: OBS's game capture copies the
       frame from the read framebuffer bound at the swap, at the window's size. Left on the
       target, it captured the target instead (a 4:3 frame at the left of a wide window, the
       rest old pixels; found in play 2026-11-24). */
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    t0 = SDL_GetPerformanceCounter();
    SDL_GL_SwapWindow(window);
    port_gpuSwapMs += gl_ms(t0);
    t0 = SDL_GetPerformanceCounter();
    gl_frameQueue();
    port_gpuWaitMs += gl_ms(t0);
    if (s_changed && s_aa != s_aaBuilt) {
        /* the Esc menu chose another anti-aliasing: SMAA is built again for it, between frames */
        gl_smaaFree();
        s_aaBuilt = s_aa;
        if (s_aa) {
            s_smaaOk = gl_smaaInit() && gl_smaaResize(s_tw, s_th);
            if (s_smaaOk)
                printf("port: anti-aliasing %s\n", s_smaaPresets[s_aa]);
            else {
                fprintf(stderr, "port: OpenGL: SMAA didn't build; presenting without it\n");
                gl_smaaFree();
            }
        } else {
            printf("port: anti-aliasing off\n");
        }
    }
    if (s_resNative || s_changed) {
        /* the window changed size, or the Esc menu the resolution: the target follows, between
           frames */
        int tw, th;

        gl_wantedTarget(&tw, &th);
        if (tw != s_tw || th != s_th)
            gl_setTarget(tw, th);
    }
    s_changed = 0;
    gl_bindTarget();
}
