/* R36S (dArkOS / ArkOS, 32-bit armhf) implementation of platform.h.
 *
 *   memory   mmap at the game's fixed address; text is RWX so patches can be
 *            written in place (falls back to mprotect toggling)
 *   video    SDL2 window + GLES2 context (KMSDRM + Mali on the device)
 *   audio    SDL2 audio callback
 *   input    SDL2 game controller (PortMaster hands SDL the mapping)
 *   cursor   the arrow from src/assets/cursor.png (baked to cursor.rgba), drawn over the
 *            frame just before the swap
 *
 * GL entry points are fetched through SDL_GL_GetProcAddress, so the build
 * needs only SDL2 headers: no GLES/EGL headers or libraries.
 */
#define _GNU_SOURCE
#include "platform/platform.h"
#include "platform/log.h"

#include <SDL2/SDL.h>

#include <dlfcn.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

char sf_data_dir[256] = "./data";
char sf_root_dir[256] = ".";
int sf_screen_w = 640, sf_screen_h = 480;

/* ------------------------------------------------------------------ */
/* time, threads, device id                                            */
/* ------------------------------------------------------------------ */

uint64_t sf_plat_time_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)ts.tv_nsec / 1000;
}

void sf_plat_sleep_us(uint32_t us)
{
    struct timespec ts = { us / 1000000, (long)(us % 1000000) * 1000 };
    nanosleep(&ts, NULL);
}

void sf_plat_worker_thread(void)
{
    /* nothing to do: the kernel spreads the four A35 cores well enough */
}

/* A stable per-device id, kept in <data>/device_id. The game treats an empty
 * one as a tampered save. */
const char *sf_plat_device_id(void)
{
    static char id[40];
    char path[300];
    FILE *f;
    int i;

    if (id[0])
        return id;
    snprintf(path, sizeof(path), "%s/device_id", sf_data_dir);
    if ((f = fopen(path, "r"))) {
        if (fscanf(f, "%32s", id) != 1)
            id[0] = 0;
        fclose(f);
    }
    if (strlen(id) != 32) {
        unsigned char rnd[16];
        int fd = open("/dev/urandom", O_RDONLY);
        memset(rnd, 0x5a, sizeof(rnd));
        if (fd >= 0) {
            if (read(fd, rnd, sizeof(rnd)) < 0)
                memset(rnd, 0x5a, sizeof(rnd));
            close(fd);
        }
        for (i = 0; i < 16; i++)
            snprintf(id + i * 2, 3, "%02x", rnd[i]);
        {
            /* A lost or half-written device_id means a new id on the next launch, and the game
             * then rejects the existing profile as tampered, so this one must reach the card. */
            char line[48];
            snprintf(line, sizeof(line), "%s\n", id);
            if (sf_write_file_atomic(path, line, strlen(line)) != 0)
                LOGW("could not save %s", path);
        }
    }
    return id;
}

/* ------------------------------------------------------------------ */
/* the game image                                                      */
/* ------------------------------------------------------------------ */

static uintptr_t s_text_base;
static uint32_t s_text_size;
static int s_text_rwx;       /* 1: text is mapped RWX; 0: RX, flipped for writes */

uintptr_t sf_plat_map_image(uintptr_t addr, uint32_t text_size, uint32_t data_size)
{
    size_t total = (size_t)text_size + data_size;
    void *p = mmap((void *)addr, total, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

    s_text_rwx = 1;
    if (p == MAP_FAILED) {
        LOGW("RWX mmap refused (%s); mapping RW and flipping to RX after loading", strerror(errno));
        s_text_rwx = 0;
        p = mmap((void *)addr, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    }
    if (p == MAP_FAILED) {
        LOGE("mmap %#x bytes at %#x failed: %s", (unsigned)total, (unsigned)addr, strerror(errno));
        return 0;
    }
    if ((uintptr_t)p != addr) {
        LOGE("the kernel put the image at %p, not %#x; that range is taken", p, (unsigned)addr);
        munmap(p, total);
        return 0;
    }
    /* data never needs to execute */
    mprotect((void *)(addr + text_size), data_size, PROT_READ | PROT_WRITE);
    s_text_base = addr;
    s_text_size = text_size;
    return addr;
}

void sf_plat_write_text(void *dst, const void *src, uint32_t len)
{
    if (s_text_rwx) {
        memcpy(dst, src, len);
        return;
    }
    mprotect((void *)s_text_base, s_text_size, PROT_READ | PROT_WRITE);
    memcpy(dst, src, len);
    mprotect((void *)s_text_base, s_text_size, PROT_READ | PROT_EXEC);
}

void sf_plat_flush(void *addr, uint32_t len)
{
    __builtin___clear_cache((char *)addr, (char *)addr + len);
    if (!s_text_rwx && (uintptr_t)addr == s_text_base)
        mprotect((void *)s_text_base, s_text_size, PROT_READ | PROT_EXEC);
}

/* ------------------------------------------------------------------ */
/* SDL bring-up                                                        */
/* ------------------------------------------------------------------ */

static pthread_mutex_t s_sdl_lock = PTHREAD_MUTEX_INITIALIZER;

static int ensure_sdl(Uint32 flags)
{
    int ret = 0;
    pthread_mutex_lock(&s_sdl_lock);
    if ((SDL_WasInit(0) & flags) != flags) {
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
        if (SDL_InitSubSystem(flags) < 0) {
            LOGE("SDL_InitSubSystem(%#x): %s", (unsigned)flags, SDL_GetError());
            ret = -1;
        }
    }
    pthread_mutex_unlock(&s_sdl_lock);
    return ret;
}

/* ------------------------------------------------------------------ */
/* audio                                                               */
/* ------------------------------------------------------------------ */

static sf_audio_fill s_audio_fill;
static SDL_AudioDeviceID s_audio_dev;

static void SDLCALL audio_cb(void *ud, Uint8 *stream, int len)
{
    (void)ud;
    s_audio_fill((int16_t *)stream, len / 4);
}

void sf_plat_audio_start(int rate, sf_audio_fill fill)
{
    SDL_AudioSpec want, have;

    if (ensure_sdl(SDL_INIT_AUDIO) < 0)
        return;
    s_audio_fill = fill;
    memset(&want, 0, sizeof(want));
    want.freq = rate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = audio_cb;
    s_audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!s_audio_dev) {
        LOGE("SDL_OpenAudioDevice: %s", SDL_GetError());
        return;
    }
    LOGI("audio: %d Hz, %d ch, %d frames per block", have.freq, have.channels, have.samples);
    SDL_PauseAudioDevice(s_audio_dev, 0);
}

/* ------------------------------------------------------------------ */
/* GLES2 + window                                                      */
/* ------------------------------------------------------------------ */

typedef unsigned int GLuint, GLenum;
typedef int GLint, GLsizei;
typedef float GLfloat;
typedef unsigned char GLboolean;
typedef char GLchar;

#define GL_FALSE 0
#define GL_TRUE 1
#define GL_TRIANGLES 4
#define GL_FLOAT 0x1406
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_CURRENT_PROGRAM 0x8B8D
#define GL_ARRAY_BUFFER 0x8892
#define GL_ARRAY_BUFFER_BINDING 0x8894
#define GL_VIEWPORT 0x0BA2
#define GL_BLEND 0x0BE2
#define GL_DEPTH_TEST 0x0B71
#define GL_SCISSOR_TEST 0x0C11
#define GL_CULL_FACE 0x0B44
#define GL_STENCIL_TEST 0x0B90
#define GL_DITHER 0x0BD0
#define GL_COLOR_WRITEMASK 0x0C23
#define GL_VERTEX_ATTRIB_ARRAY_ENABLED 0x8622
#define GL_VERTEX_ATTRIB_ARRAY_SIZE 0x8623
#define GL_VERTEX_ATTRIB_ARRAY_STRIDE 0x8624
#define GL_VERTEX_ATTRIB_ARRAY_TYPE 0x8625
#define GL_VERTEX_ATTRIB_ARRAY_NORMALIZED 0x886A
#define GL_VERTEX_ATTRIB_ARRAY_POINTER 0x8645
#define GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING 0x889F
#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE0 0x84C0
#define GL_ACTIVE_TEXTURE 0x84E0
#define GL_TEXTURE_BINDING_2D 0x8069
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_LINEAR 0x2601
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_ONE 1
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_BLEND_DST_RGB 0x80C8
#define GL_BLEND_SRC_RGB 0x80C9
#define GL_BLEND_DST_ALPHA 0x80CA
#define GL_BLEND_SRC_ALPHA 0x80CB

static struct {
    GLuint (*CreateShader)(GLenum);
    void (*ShaderSource)(GLuint, GLsizei, const GLchar *const *, const GLint *);
    void (*CompileShader)(GLuint);
    GLuint (*CreateProgram)(void);
    void (*AttachShader)(GLuint, GLuint);
    void (*BindAttribLocation)(GLuint, GLuint, const GLchar *);
    void (*LinkProgram)(GLuint);
    GLint (*GetUniformLocation)(GLuint, const GLchar *);
    void (*UseProgram)(GLuint);
    void (*Uniform2f)(GLint, GLfloat, GLfloat);
    void (*Uniform4f)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);
    void (*GetIntegerv)(GLenum, GLint *);
    GLboolean (*IsEnabled)(GLenum);
    void (*Enable)(GLenum);
    void (*Disable)(GLenum);
    void (*Viewport)(GLint, GLint, GLsizei, GLsizei);
    void (*BindBuffer)(GLenum, GLuint);
    void (*EnableVertexAttribArray)(GLuint);
    void (*DisableVertexAttribArray)(GLuint);
    void (*VertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void *);
    void (*DrawArrays)(GLenum, GLint, GLsizei);
    void (*GetVertexAttribiv)(GLuint, GLenum, GLint *);
    void (*GetVertexAttribPointerv)(GLuint, GLenum, void **);
    void (*ColorMask)(GLboolean, GLboolean, GLboolean, GLboolean);
    void (*GenTextures)(GLsizei, GLuint *);
    void (*BindTexture)(GLenum, GLuint);
    void (*TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
    void (*TexParameteri)(GLenum, GLenum, GLint);
    void (*ActiveTexture)(GLenum);
    void (*Uniform1i)(GLint, GLint);
    void (*BlendFuncSeparate)(GLenum, GLenum, GLenum, GLenum);
} gl;

static SDL_Window *s_win;
static SDL_GLContext s_ctx;
static GLuint s_prog;
static GLint s_u_res, s_u_tex;
static int s_overlay_ok;

#define LOAD(n)                                                                  \
    do {                                                                         \
        *(void **)&gl.n = SDL_GL_GetProcAddress("gl" #n);                        \
        if (!gl.n)                                                               \
            missing++;                                                           \
    } while (0)

static GLuint make_shader(GLenum type, const char *src)
{
    GLuint s = gl.CreateShader(type);
    gl.ShaderSource(s, 1, &src, NULL);
    gl.CompileShader(s);
    return s;
}

static void overlay_init(void)
{
    static const char *vs =
        "attribute vec2 p; attribute vec2 uv; uniform vec2 res; varying vec2 v;\n"
        "void main(){ v = uv; gl_Position = vec4(p.x / res.x * 2.0 - 1.0, 1.0 - p.y / res.y * 2.0, 0.0, 1.0); }\n";
    static const char *fs =
        "precision mediump float; uniform sampler2D tex; varying vec2 v;\n"
        "void main(){ gl_FragColor = texture2D(tex, v); }\n";
    int missing = 0;

    LOAD(CreateShader); LOAD(ShaderSource); LOAD(CompileShader); LOAD(CreateProgram);
    LOAD(AttachShader); LOAD(BindAttribLocation); LOAD(LinkProgram); LOAD(GetUniformLocation);
    LOAD(UseProgram); LOAD(Uniform2f); LOAD(GetIntegerv); LOAD(IsEnabled);
    LOAD(Enable); LOAD(Disable); LOAD(Viewport); LOAD(BindBuffer);
    LOAD(EnableVertexAttribArray); LOAD(DisableVertexAttribArray); LOAD(VertexAttribPointer);
    LOAD(DrawArrays); LOAD(GetVertexAttribiv); LOAD(GetVertexAttribPointerv); LOAD(ColorMask);
    LOAD(GenTextures); LOAD(BindTexture); LOAD(TexImage2D); LOAD(TexParameteri);
    LOAD(ActiveTexture); LOAD(Uniform1i); LOAD(BlendFuncSeparate);
    if (missing) {
        LOGW("cursor overlay disabled: %d GL entry points missing", missing);
        return;
    }
    s_prog = gl.CreateProgram();
    gl.AttachShader(s_prog, make_shader(GL_VERTEX_SHADER, vs));
    gl.AttachShader(s_prog, make_shader(GL_FRAGMENT_SHADER, fs));
    gl.BindAttribLocation(s_prog, 0, "p");
    gl.BindAttribLocation(s_prog, 1, "uv");
    gl.LinkProgram(s_prog);
    s_u_res = gl.GetUniformLocation(s_prog, "res");
    s_u_tex = gl.GetUniformLocation(s_prog, "tex");
    s_overlay_ok = 1;
}

void sf_plat_gl_init(int width, int height)
{
    /* Most to least demanding; the game's own config list starts with
     * RGBA8888 + D24/S8 but accepts what it is offered. */
    static const int tries[][4] = { { 8, 24, 8, 0 }, { 8, 16, 0, 0 }, { 5, 16, 0, 0 } };
    unsigned i;
    int dw = 0, dh = 0;

    if (s_win)
        return;
    if (ensure_sdl(SDL_INIT_VIDEO) < 0)
        return;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    for (i = 0; i < sizeof(tries) / sizeof(tries[0]); i++) {
        int c = tries[i][0], z = tries[i][1], st = tries[i][2];
        SDL_GL_SetAttribute(SDL_GL_RED_SIZE, c == 8 ? 8 : 5);
        SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, c == 8 ? 8 : 6);
        SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, c == 8 ? 8 : 5);
        SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, z);
        SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, st);
        s_win = SDL_CreateWindow("Shadow Fight 2", 0, 0, width, height,
                                 SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_SHOWN);
        if (s_win && (s_ctx = SDL_GL_CreateContext(s_win)))
            break;
        LOGW("GL setup attempt %u failed: %s", i + 1, SDL_GetError());
        if (s_win)
            SDL_DestroyWindow(s_win);
        s_win = NULL;
    }
    if (!s_win || !s_ctx) {
        LOGE("no GLES2 window: %s", SDL_GetError());
        return;
    }
    SDL_GL_MakeCurrent(s_win, s_ctx);
    SDL_GL_SetSwapInterval(1);
    SDL_ShowCursor(SDL_DISABLE);
    SDL_GL_GetDrawableSize(s_win, &dw, &dh);
    LOGI("window %dx%d requested, drawable %dx%d (%s)", width, height, dw, dh,
         SDL_GetCurrentVideoDriver());
    if (dw != width || dh != height)
        LOGW("drawable differs from the surface the game was told (%dx%d): set screen_size "
             "= %dx%d in settings.txt", width, height, dw, dh);
    overlay_init();
}

/* The loader resolves the game's GL imports before any window exists, and
 * SDL_GL_GetProcAddress needs a context. The core entry points come straight
 * from the device's libGLESv2 instead (the same Mali library SDL's EGL
 * context uses); SDL is only the fallback, for extensions. */
void *sf_plat_gl_proc(const char *name)
{
    static void *lib;
    static int tried;
    void *fn = NULL;

    if (!tried) {
        static const char *const cands[] = { "libGLESv2.so.2", "libGLESv2.so", "libmali.so.1", "libmali.so" };
        unsigned i;
        tried = 1;
        for (i = 0; i < sizeof(cands) / sizeof(cands[0]) && !lib; i++)
            if ((lib = dlopen(cands[i], RTLD_LAZY | RTLD_GLOBAL)))
                LOGI("GL entry points from %s", cands[i]);
        if (!lib)
            LOGW("no libGLESv2 found: %s", dlerror());
    }
    if (lib)
        fn = dlsym(lib, name);
    if (!fn && s_ctx)
        fn = SDL_GL_GetProcAddress(name);
    return fn;
}

void sf_plat_gl_mem_free(uint32_t *vram_kb, uint32_t *ram_kb)
{
    *vram_kb = 0;
    *ram_kb = 0;
}

/* --- cursor overlay ----------------------------------------------------- */

static volatile int s_cur_visible, s_cur_x, s_cur_y;

void sf_plat_cursor(int visible, int x, int y)
{
    s_cur_visible = visible;
    s_cur_x = x;
    s_cur_y = y;
}

/* The cursor picture, baked from src/assets/cursor.png by tools/make_cursor.py and linked in by
 * ui_assets.S: int32 width, height, hot_x, hot_y, then premultiplied RGBA8 pixels. */
extern const uint8_t sf_asset_cursor[], sf_asset_cursor_end[];

#define CUR_TEX 64    /* the texture is a 64x64 canvas (power of two); the picture sits in its top-left corner */

static GLuint s_cur_tex;
static int s_cur_w, s_cur_h, s_cur_hx, s_cur_hy;

/* Called with the game's texture binding already saved by draw_cursor(). */
static int cursor_texture_load(void)
{
    static uint8_t canvas[CUR_TEX * CUR_TEX * 4];
    int32_t hdr[4];
    const uint8_t *px = sf_asset_cursor + sizeof(hdr);
    int y;

    memcpy(hdr, sf_asset_cursor, sizeof(hdr));
    if ((size_t)(sf_asset_cursor_end - sf_asset_cursor) < sizeof(hdr) ||
        hdr[0] < 1 || hdr[0] > CUR_TEX || hdr[1] < 1 || hdr[1] > CUR_TEX ||
        (size_t)(sf_asset_cursor_end - px) < (size_t)hdr[0] * (size_t)hdr[1] * 4) {
        LOGW("cursor picture is not valid; cursor disabled");
        return 0;
    }
    s_cur_w = hdr[0];
    s_cur_h = hdr[1];
    s_cur_hx = hdr[2];
    s_cur_hy = hdr[3];
    for (y = 0; y < s_cur_h; y++)
        memcpy(canvas + (size_t)y * CUR_TEX * 4, px + (size_t)y * s_cur_w * 4, (size_t)s_cur_w * 4);
    gl.GenTextures(1, &s_cur_tex);
    gl.BindTexture(GL_TEXTURE_2D, s_cur_tex);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, CUR_TEX, CUR_TEX, 0, GL_RGBA, GL_UNSIGNED_BYTE, canvas);
    return 1;
}

static void draw_cursor(void)
{
    static int s_cur_failed;
    GLfloat verts[6 * 4], k = (GLfloat)sf_screen_h / 480.0f;
    GLfloat x0, y0, x1, y1, u1, v1;
    GLint prog, abuf, vp[4], mask[4], bsrc_rgb, bdst_rgb, bsrc_a, bdst_a, act_tex, tex0;
    GLint en0, sz0, ty0, nm0, st0, bb0, en1, sz1, ty1, nm1, st1, bb1;
    void *ptr0 = NULL, *ptr1 = NULL;
    GLboolean blend, depth, scissor, cull, stencil, dither;

    if (!s_overlay_ok || !s_cur_visible || s_cur_failed)
        return;

    gl.GetIntegerv(GL_CURRENT_PROGRAM, &prog);
    gl.GetIntegerv(GL_ARRAY_BUFFER_BINDING, &abuf);
    gl.GetIntegerv(GL_VIEWPORT, vp);
    gl.GetIntegerv(GL_COLOR_WRITEMASK, mask);
    gl.GetIntegerv(GL_BLEND_SRC_RGB, &bsrc_rgb);
    gl.GetIntegerv(GL_BLEND_DST_RGB, &bdst_rgb);
    gl.GetIntegerv(GL_BLEND_SRC_ALPHA, &bsrc_a);
    gl.GetIntegerv(GL_BLEND_DST_ALPHA, &bdst_a);
    gl.GetIntegerv(GL_ACTIVE_TEXTURE, &act_tex);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.GetIntegerv(GL_TEXTURE_BINDING_2D, &tex0);
    blend = gl.IsEnabled(GL_BLEND);
    depth = gl.IsEnabled(GL_DEPTH_TEST);
    scissor = gl.IsEnabled(GL_SCISSOR_TEST);
    cull = gl.IsEnabled(GL_CULL_FACE);
    stencil = gl.IsEnabled(GL_STENCIL_TEST);
    dither = gl.IsEnabled(GL_DITHER);
    gl.GetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &en0);
    gl.GetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_SIZE, &sz0);
    gl.GetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_TYPE, &ty0);
    gl.GetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &nm0);
    gl.GetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &st0);
    gl.GetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &bb0);
    gl.GetVertexAttribPointerv(0, GL_VERTEX_ATTRIB_ARRAY_POINTER, &ptr0);
    gl.GetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &en1);
    gl.GetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_SIZE, &sz1);
    gl.GetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_TYPE, &ty1);
    gl.GetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &nm1);
    gl.GetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &st1);
    gl.GetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &bb1);
    gl.GetVertexAttribPointerv(1, GL_VERTEX_ATTRIB_ARRAY_POINTER, &ptr1);

    if (!s_cur_tex && !cursor_texture_load()) {
        s_cur_failed = 1;
        gl.BindTexture(GL_TEXTURE_2D, (GLuint)tex0);
        gl.ActiveTexture((GLenum)act_tex);
        return;
    }

    /* two triangles: x, y, u, v per vertex; the picture's tip sits on the cursor position */
    x0 = (GLfloat)s_cur_x - (GLfloat)s_cur_hx * k;
    y0 = (GLfloat)s_cur_y - (GLfloat)s_cur_hy * k;
    x1 = x0 + (GLfloat)s_cur_w * k;
    y1 = y0 + (GLfloat)s_cur_h * k;
    u1 = (GLfloat)s_cur_w / (GLfloat)CUR_TEX;
    v1 = (GLfloat)s_cur_h / (GLfloat)CUR_TEX;
    {
        const GLfloat q[6 * 4] = {
            x0, y0, 0.0f, 0.0f,   x1, y0, u1, 0.0f,   x0, y1, 0.0f, v1,
            x1, y0, u1, 0.0f,     x1, y1, u1, v1,     x0, y1, 0.0f, v1,
        };
        memcpy(verts, q, sizeof(verts));
    }

    gl.Viewport(0, 0, sf_screen_w, sf_screen_h);
    gl.Enable(GL_BLEND);
    gl.BlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); /* premultiplied */
    gl.Disable(GL_DEPTH_TEST);
    gl.Disable(GL_SCISSOR_TEST);
    gl.Disable(GL_CULL_FACE);
    gl.Disable(GL_STENCIL_TEST);
    gl.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl.UseProgram(s_prog);
    gl.Uniform2f(s_u_res, (GLfloat)sf_screen_w, (GLfloat)sf_screen_h);
    gl.Uniform1i(s_u_tex, 0);
    gl.BindTexture(GL_TEXTURE_2D, s_cur_tex);
    gl.BindBuffer(GL_ARRAY_BUFFER, 0);
    gl.EnableVertexAttribArray(0);
    gl.EnableVertexAttribArray(1);
    gl.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), verts);
    gl.VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), verts + 2);
    gl.DrawArrays(GL_TRIANGLES, 0, 6);

    /* put everything back the way the game left it */
    gl.BindBuffer(GL_ARRAY_BUFFER, (GLuint)bb1);
    gl.VertexAttribPointer(1, sz1 ? sz1 : 4, ty1 ? (GLenum)ty1 : GL_FLOAT, (GLboolean)nm1, st1, ptr1);
    if (!en1)
        gl.DisableVertexAttribArray(1);
    gl.BindBuffer(GL_ARRAY_BUFFER, (GLuint)bb0);
    gl.VertexAttribPointer(0, sz0 ? sz0 : 4, ty0 ? (GLenum)ty0 : GL_FLOAT, (GLboolean)nm0, st0, ptr0);
    gl.BindBuffer(GL_ARRAY_BUFFER, (GLuint)abuf);
    if (!en0)
        gl.DisableVertexAttribArray(0);
    gl.BindTexture(GL_TEXTURE_2D, (GLuint)tex0);
    gl.ActiveTexture((GLenum)act_tex);
    gl.UseProgram((GLuint)prog);
    gl.ColorMask((GLboolean)mask[0], (GLboolean)mask[1], (GLboolean)mask[2], (GLboolean)mask[3]);
    gl.Viewport(vp[0], vp[1], vp[2], vp[3]);
    gl.BlendFuncSeparate((GLenum)bsrc_rgb, (GLenum)bdst_rgb, (GLenum)bsrc_a, (GLenum)bdst_a);
    (blend ? gl.Enable : gl.Disable)(GL_BLEND);
    (depth ? gl.Enable : gl.Disable)(GL_DEPTH_TEST);
    (scissor ? gl.Enable : gl.Disable)(GL_SCISSOR_TEST);
    (cull ? gl.Enable : gl.Disable)(GL_CULL_FACE);
    (stencil ? gl.Enable : gl.Disable)(GL_STENCIL_TEST);
    (dither ? gl.Enable : gl.Disable)(GL_DITHER);
}

void sf_plat_swap(void)
{
    draw_cursor();
    SDL_GL_SwapWindow(s_win);
}

/* ------------------------------------------------------------------ */
/* input                                                               */
/* ------------------------------------------------------------------ */

#define MAX_PADS 4
static SDL_GameController *s_pad[MAX_PADS];
static int s_input_ready;

static void open_pad(int index)
{
    int i;
    if (!SDL_IsGameController(index)) {
        char guid[40];
        SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(index), guid, sizeof(guid));
        LOGW("joystick %d (%s, guid %s) has no controller mapping; PortMaster's "
             "SDL_GAMECONTROLLERCONFIG should provide one", index,
             SDL_JoystickNameForIndex(index) ? SDL_JoystickNameForIndex(index) : "?", guid);
        return;
    }
    {
        SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(index);
        for (i = 0; i < MAX_PADS; i++)
            if (s_pad[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(s_pad[i])) == id)
                return;   /* already open */
    }
    for (i = 0; i < MAX_PADS; i++) {
        if (!s_pad[i]) {
            s_pad[i] = SDL_GameControllerOpen(index);
            LOGI("controller %d: %s", index, s_pad[i] ? SDL_GameControllerName(s_pad[i]) : "open failed");
            return;
        }
    }
}

static void ensure_input(void)
{
    int i;
    if (s_input_ready)
        return;
    if (ensure_sdl(SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) < 0)
        return;
    s_input_ready = 1;
    SDL_GameControllerAddMappingsFromFile("gamecontrollerdb.txt");
    for (i = 0; i < SDL_NumJoysticks(); i++)
        open_pad(i);
    if (!s_pad[0])
        LOGW("no game controller found; keyboard fallback only");
}

static int axis8(SDL_GameController *c, SDL_GameControllerAxis a)
{
    int v = SDL_GameControllerGetAxis(c, a) >> 8;   /* -128..127 */
    return v;
}

void sf_plat_input(sf_input *out)
{
    static const struct { SDL_GameControllerButton b; uint32_t sf; } map[] = {
        { SDL_CONTROLLER_BUTTON_DPAD_UP, SF_BTN_UP }, { SDL_CONTROLLER_BUTTON_DPAD_DOWN, SF_BTN_DOWN },
        { SDL_CONTROLLER_BUTTON_DPAD_LEFT, SF_BTN_LEFT }, { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SF_BTN_RIGHT },
        { SDL_CONTROLLER_BUTTON_A, SF_BTN_CROSS },      /* bottom */
        { SDL_CONTROLLER_BUTTON_B, SF_BTN_CIRCLE },     /* right  */
        { SDL_CONTROLLER_BUTTON_X, SF_BTN_SQUARE },     /* left   */
        { SDL_CONTROLLER_BUTTON_Y, SF_BTN_TRIANGLE },   /* top    */
        { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SF_BTN_L },
        { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SF_BTN_R },
        { SDL_CONTROLLER_BUTTON_START, SF_BTN_START },
        { SDL_CONTROLLER_BUTTON_BACK, SF_BTN_SELECT },
    };
    SDL_Event e;
    unsigned i;
    int p;

    memset(out, 0, sizeof(*out));
    ensure_input();
    if (!s_input_ready)
        return;

    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_QUIT:
            sf_device_request_quit();
            break;
        case SDL_CONTROLLERDEVICEADDED:
            open_pad(e.cdevice.which);
            break;
        case SDL_CONTROLLERDEVICEREMOVED:
            for (p = 0; p < MAX_PADS; p++)
                if (s_pad[p] &&
                    SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(s_pad[p])) == e.cdevice.which) {
                    SDL_GameControllerClose(s_pad[p]);
                    s_pad[p] = NULL;
                }
            break;
        default:
            break;
        }
    }

    for (p = 0; p < MAX_PADS; p++) {
        SDL_GameController *c = s_pad[p];
        int v;
        if (!c)
            continue;
        for (i = 0; i < sizeof(map) / sizeof(map[0]); i++)
            if (SDL_GameControllerGetButton(c, map[i].b))
                out->buttons |= map[i].sf;
        if (SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 12000)
            out->buttons |= SF_BTN_L2;
        if (SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 12000)
            out->buttons |= SF_BTN_R2;
        v = axis8(c, SDL_CONTROLLER_AXIS_LEFTX);  if (abs(v) > abs(out->lx)) out->lx = v;
        v = axis8(c, SDL_CONTROLLER_AXIS_LEFTY);  if (abs(v) > abs(out->ly)) out->ly = v;
        v = axis8(c, SDL_CONTROLLER_AXIS_RIGHTX); if (abs(v) > abs(out->rx)) out->rx = v;
        v = axis8(c, SDL_CONTROLLER_AXIS_RIGHTY); if (abs(v) > abs(out->ry)) out->ry = v;
    }

    /* keyboard fallback (testing, gptokeyb): arrows, Z X A S, Q W, Enter, RShift */
    {
        const Uint8 *k = SDL_GetKeyboardState(NULL);
        if (k[SDL_SCANCODE_UP]) out->buttons |= SF_BTN_UP;
        if (k[SDL_SCANCODE_DOWN]) out->buttons |= SF_BTN_DOWN;
        if (k[SDL_SCANCODE_LEFT]) out->buttons |= SF_BTN_LEFT;
        if (k[SDL_SCANCODE_RIGHT]) out->buttons |= SF_BTN_RIGHT;
        if (k[SDL_SCANCODE_Z]) out->buttons |= SF_BTN_CROSS;
        if (k[SDL_SCANCODE_X]) out->buttons |= SF_BTN_CIRCLE;
        if (k[SDL_SCANCODE_A]) out->buttons |= SF_BTN_SQUARE;
        if (k[SDL_SCANCODE_S]) out->buttons |= SF_BTN_TRIANGLE;
        if (k[SDL_SCANCODE_Q]) out->buttons |= SF_BTN_L;
        if (k[SDL_SCANCODE_W]) out->buttons |= SF_BTN_R;
        if (k[SDL_SCANCODE_RETURN]) out->buttons |= SF_BTN_START;
        if (k[SDL_SCANCODE_RSHIFT]) out->buttons |= SF_BTN_SELECT;
    }
    /* no touch screen: input.c builds every touch itself */
    out->touch_count = 0;
}
