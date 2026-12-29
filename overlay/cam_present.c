/*
 * Camera tile presenter: decoder-native tiled buffers -> external EGL image ->
 * a small rectangle in a transparent full-screen managed window, displayable 96,
 * which the patched DisplayManager lists in main context 78 (the CarPlay screen).
 *
 * Implements decoder/screen_egl_present.h, so the proven OMX sink stays as is.
 * The buffer import and draw sequence is the mod's screen_egl_present.c; the
 * window recipe is its cursor_overlay.c. Left out: loader, transition, shader
 * cache, timing. The loader entry points below are deliberate no-ops.
 *
 * Added: a frame-age watchdog. If no new picture was drawn for STALE_MS, for
 * whatever reason, the window is hidden. It takes only vis_lock, never the GL
 * lock, so a stuck GPU or decoder cannot keep an old picture on the screen.
 */
#include "cam_present.h"
#include "tile_shader.h"
#include "decoder/screen_egl_present.h"

#include <screen/screen.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CAM_DISPLAYABLE   "96"
#define CAM_DISPLAY_ID    4                 /* 1024x480 central MMI */
#define CAM_GROUP         "How are you gentlemen?"
#define CAM_MANAGER       "All your base are belong to us!"
#define QCOM_TILED_NV12   0x1000c
#define QCOM_VIDEO_USAGE  0x484             /* exactly this: see the mod's note */
#define SWAP_INTERVAL     2
#define SLOW_DRAW_MS 20
/* Second window, for the driver display: listed only in the camera's own
 * cluster contexts 83-85, which BabyCam.java selects for a quick look. */
#define VC_DISPLAYABLE    "95"
#define VC_W 1440
#define VC_H 542
#define VC_MAX_FAILS 3

#ifndef EGL_NATIVE_PIXMAP_KHR
#define EGL_NATIVE_PIXMAP_KHR 0x30b0
#endif
#ifndef GL_TEXTURE_EXTERNAL_OES
#define GL_TEXTURE_EXTERNAL_OES 0x8d65
#endif
#ifndef SCREEN_PROPERTY_MANAGER_STRING
#define SCREEN_PROPERTY_MANAGER_STRING 152
#endif

#define LOG(...) fprintf(stderr, "[present] " __VA_ARGS__)

struct screen_egl_present {
    int blank;                              /* last thing shown was transparent */
    int width, height;
    cam_rect_t box, tile;

    screen_context_t ctx;
    screen_window_t win;
    int adopted;

    int src_w, src_h;
    unsigned count;
    screen_window_t src_win;
    screen_buffer_t *src_buf;
    screen_pixmap_t *src_pix;
    void **src_ptr;
    unsigned *src_cap;
    EGLImageKHR *images;
    GLuint *textures;

    EGLDisplay dpy;
    EGLSurface surf;
    EGLContext egl;
    EGLConfig cfg;
    PFNEGLCREATEIMAGEKHRPROC create_image;
    PFNEGLDESTROYIMAGEKHRPROC destroy_image;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_target;
    struct look { GLuint prog; GLint a_pos, u_tex, u_sz, u_c, u_win, u_st; } look[2];
    int plain;                              /* 0 glass, 1 the simple look */
    float ax, ay, aw, ah, op, ed;           /* what is on screen now; eases to the target */
    uint64_t anim_ms, slow_sum;
    unsigned slow_n;

    struct vc {
        screen_window_t win;
        EGLSurface surf;
        int adopted, blank, plain, fails, slow, check_in;
        float op;
        uint64_t anim_ms, retry_ms, slow_sum;
        unsigned slow_n;
    } vc;

    pthread_mutex_t gl_lock;
    unsigned long frames, failures;
    int check_in;                           /* frames until the next window check */
};

/* Window visibility, shared with the watchdog. One presenter per process. */
static pthread_mutex_t vis_lock = PTHREAD_MUTEX_INITIALIZER;
static screen_context_t vis_ctx;
static screen_window_t vis_win;             /* NULL while there is no window */
static int vis_on;
static int vis_want = 1;                    /* 0 = the user hid the picture */
static screen_egl_present_t *cur;           /* the one presenter, for wipe */
static uint64_t vis_fresh_ms;               /* when the last picture was drawn */
static int vis_stale_ms = 2000;

/* Driver display, also under vis_lock. */
static screen_window_t vc_win;
static int vc_on, vc_live, vc_adopted;
static uint64_t vc_fresh_ms, vc_born_ms, vc_until;
static char vc_mode;

static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

/* vis_lock held */
static void vis_set(int on) {
    if (!vis_win || vis_on == on) return;
    if (screen_set_window_property_iv(vis_win, SCREEN_PROPERTY_VISIBLE, &on) != 0) {
        LOG("VISIBLE=%d failed errno=%d\n", on, errno);
        return;                             /* the watchdog tries again */
    }
    vis_on = on;
    (void)screen_flush_context(vis_ctx, 0);
}

static void vc_set(int on) {
    if (!vc_win || vc_on == on) return;
    if (screen_set_window_property_iv(vc_win, SCREEN_PROPERTY_VISIBLE, &on) != 0) return;
    vc_on = on;
    if (!on) vc_live = 0;
    (void)screen_flush_context(vis_ctx, 0);
}

/* Where the picture goes: s Sport, left of the dial. c Classic, between the
 * dials. f large map. The areas are the map's own free areas, clear of the
 * dials, the turn arrows and the bars the display draws itself. */
int cam_vc_rect(char mode, int src_w, int src_h, cam_rect_t *out) {
    cam_rect_t a;
    int w, h;
    if (mode == 's') a = (cam_rect_t){ 108, 88, 348, 294 };
    else if (mode == 'c') a = (cam_rect_t){ 538, 88, 360, 294 };
    else if (mode == 'f') a = (cam_rect_t){ 330, 88, 780, 294 };
    else return -1;
    if (src_w <= 0 || src_h <= 0) return -1;
    a.x += 9; a.y += 9; a.w -= 18; a.h -= 18;       /* room for the glass rim */
    w = a.w; h = w * src_h / src_w;
    if (h > a.h) { h = a.h; w = h * src_w / src_h; }
    out->x = a.x + (a.w - w) / 2; out->y = a.y + (a.h - h) / 2; out->w = w; out->h = h;
    return 0;
}

int cam_present_vc(char mode, int ms) {
    uint64_t now = now_ms();
    int live;
    pthread_mutex_lock(&vis_lock);
    if (mode) { vc_mode = mode; vc_until = now + (uint64_t)ms; }
    else vc_until = 0;
    /* Live only when the car has taken the window (or had time to) and a
     * picture was drawn into it just now. */
    live = mode && vc_win && vc_on && vc_live && now - vc_fresh_ms < 1000u &&
           (vc_adopted || now - vc_born_ms > 1000u);
    pthread_mutex_unlock(&vis_lock);
    return live;
}

/* Placement wanted by the user; read once per picture. */
static pthread_mutex_t place_lock = PTHREAD_MUTEX_INITIALIZER;
static cam_rect_t place_box;
static int place_set, place_border;

void cam_present_place(cam_rect_t box, int border) {
    pthread_mutex_lock(&place_lock);
    place_box = box; place_border = border; place_set = 1;
    pthread_mutex_unlock(&place_lock);
}

int cam_present_shown(void) {
    int on;
    pthread_mutex_lock(&vis_lock);
    on = vis_win && vis_on && vis_want;
    pthread_mutex_unlock(&vis_lock);
    return on;
}

void cam_present_want(int on) {
    pthread_mutex_lock(&vis_lock);
    vis_want = on;
    pthread_mutex_unlock(&vis_lock);
}

void cam_present_hide(void) {
    pthread_mutex_lock(&vis_lock);
    vis_set(0);
    vc_set(0);
    pthread_mutex_unlock(&vis_lock);
}

static void *vis_watchdog(void *arg) {
    (void)arg;
    for (;;) {
        struct timespec t = { 0, 200L * 1000000L };
        nanosleep(&t, NULL);
        pthread_mutex_lock(&vis_lock);
        if (vis_on && now_ms() - vis_fresh_ms >= (uint64_t)vis_stale_ms) {
            vis_set(0);
            if (!vis_on) LOG("no new picture for %d ms: tile hidden\n", vis_stale_ms);
        }
        if (vc_on && now_ms() - vc_fresh_ms >= (uint64_t)vis_stale_ms) vc_set(0);
        pthread_mutex_unlock(&vis_lock);
    }
    return NULL;
}

/* The watchdog runs for the life of the process, so it can never be missing
 * while a window exists. Without it we refuse to show anything at all. */
static int start_watchdog(void) {
    static int running;
    const char *e = getenv("BABYCAM_STALE_MS");
    pthread_t th;
    if (e && atoi(e) > 0) vis_stale_ms = atoi(e);
    if (running) return 0;
    if (pthread_create(&th, NULL, vis_watchdog, NULL) != 0) return -1;
    pthread_detach(th);
    running = 1;
    return 0;
}

/* ---- managed window ------------------------------------------------------ */

static void close_window(screen_egl_present_t *p) {
    pthread_mutex_lock(&vis_lock);
    vis_set(0);
    vis_win = NULL;
    vis_on = 0;
    pthread_mutex_unlock(&vis_lock);
    if (p->win) screen_destroy_window(p->win);
    p->win = NULL;
    p->blank = 0;
    p->adopted = 0;
}

static screen_display_t find_display(screen_context_t ctx) {
    screen_display_t d[8];
    int n = 0, i, id;
    memset(d, 0, sizeof d);
    if (screen_get_context_property_iv(ctx, SCREEN_PROPERTY_DISPLAY_COUNT, &n) != 0 ||
        n < 1 || n > 8 ||
        screen_get_context_property_pv(ctx, SCREEN_PROPERTY_DISPLAYS, (void **)d) != 0)
        return NULL;
    for (i = 0; i < n; i++)
        if (screen_get_display_property_iv(d[i], SCREEN_PROPERTY_ID, &id) == 0 &&
            id == CAM_DISPLAY_ID) return d[i];
    return NULL;                            /* it is the default display anyway */
}

static screen_window_t make_window(screen_egl_present_t *p, const char *id, int w, int h, int interval) {
    int visible = 1, fmt = SCREEN_FORMAT_RGBA8888, usage = SCREEN_USAGE_OPENGL_ES2;
    int over = SCREEN_TRANSPARENCY_SOURCE_OVER;
    int size[2];
    screen_window_t win = NULL;
    screen_display_t disp = find_display(p->ctx);
    size[0] = w; size[1] = h;
    if (screen_create_window(&win, p->ctx) != 0) { win = NULL; goto fail; }
#define SET_IV(prop, val) \
    if (screen_set_window_property_iv(win, prop, val) != 0) goto fail
    if (screen_set_window_property_cv(win, SCREEN_PROPERTY_ID_STRING,
                                      (int)strlen(id), id) != 0) goto fail;
    if (disp && screen_set_window_property_pv(win, SCREEN_PROPERTY_DISPLAY,
                                              (void **)&disp) != 0) goto fail;
    SET_IV(SCREEN_PROPERTY_VISIBLE, &visible);
    SET_IV(SCREEN_PROPERTY_FORMAT, &fmt);
    SET_IV(SCREEN_PROPERTY_USAGE, &usage);
    SET_IV(SCREEN_PROPERTY_SIZE, size);
    SET_IV(SCREEN_PROPERTY_BUFFER_SIZE, size);
    SET_IV(SCREEN_PROPERTY_TRANSPARENCY, &over);
#undef SET_IV
    if (screen_manage_window(win, CAM_GROUP) != 0) goto fail;
    if (screen_create_window_buffers(win, 2) != 0) goto fail;
    /* Before eglCreateWindowSurface: the driver snapshots it there. */
    (void)screen_set_window_property_iv(win, SCREEN_PROPERTY_SWAP_INTERVAL, &interval);
    return win;
fail:
    LOG("window %s setup failed errno=%d\n", id, errno);
    if (win) screen_destroy_window(win);
    return NULL;
}

static int open_window(screen_egl_present_t *p) {
    p->win = make_window(p, CAM_DISPLAYABLE, p->width, p->height, SWAP_INTERVAL);
    if (!p->win) return -1;
    pthread_mutex_lock(&vis_lock);
    vis_ctx = p->ctx;
    vis_win = p->win;
    vis_on = 1;
    /* Visible and transparent for one stale period, long enough for the
     * DisplayManager to adopt it, then the watchdog hides it. */
    vis_fresh_ms = now_ms();
    pthread_mutex_unlock(&vis_lock);
    return 0;
}

/* 1 = the DisplayManager took the window back or it became invalid. */
static int window_lost(screen_window_t win, int *adopted, const char *id) {
    char mgr[64];
    memset(mgr, 0, sizeof mgr);
    errno = 0;
    if (screen_get_window_property_cv(win, SCREEN_PROPERTY_MANAGER_STRING,
                                      (int)sizeof mgr - 1, mgr) != 0)
        return errno == ENOENT || errno == EBADF || errno == EINVAL;
    if (strcmp(mgr, CAM_MANAGER) == 0) {
        if (!*adopted) LOG("displayable %s adopted by the DisplayManager\n", id);
        *adopted = 1;
        return 0;
    }
    return *adopted;
}

/* ---- EGL / GLES ----------------------------------------------------------- */

static int bind_gl(screen_egl_present_t *p) {
    return eglMakeCurrent(p->dpy, p->surf, p->surf, p->egl) ? 0 : -1;
}
static void unbind_gl(screen_egl_present_t *p) {
    eglMakeCurrent(p->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}

static GLuint compile(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    GLint ok = 0;
    if (!s) return 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = "";
        glGetShaderInfoLog(s, (GLsizei)sizeof log - 1, NULL, log);
        LOG("shader failed: %s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static int build_look(struct look *k, const char *fs_src) {
    static const char *vs_src =
        "precision highp float;\n"
        "attribute vec2 a_pos; uniform vec2 u_sz; uniform vec2 u_c; uniform vec2 u_win; varying vec2 v_p;\n"
        "void main(){ v_p=a_pos*(u_sz*0.5+44.0); vec2 s=(u_c+v_p)/u_win*2.0-1.0;\n"
        " gl_Position=vec4(s.x,-s.y,0.0,1.0); }\n";
    GLuint vs = compile(GL_VERTEX_SHADER, vs_src), fs = compile(GL_FRAGMENT_SHADER, fs_src);
    GLint ok = 0;
    GLuint g = glCreateProgram();
    if (vs && fs && g) {
        glAttachShader(g, vs);
        glAttachShader(g, fs);
        glLinkProgram(g);
        glGetProgramiv(g, GL_LINK_STATUS, &ok);
    }
    if (vs) glDeleteShader(vs);
    if (fs) glDeleteShader(fs);
    k->prog = g;
    if (!ok) return -1;
    k->a_pos = glGetAttribLocation(g, "a_pos");
    k->u_tex = glGetUniformLocation(g, "u_tex");
    k->u_sz = glGetUniformLocation(g, "u_sz");
    k->u_c = glGetUniformLocation(g, "u_c");
    k->u_win = glGetUniformLocation(g, "u_win");
    k->u_st = glGetUniformLocation(g, "u_st");
    return k->a_pos >= 0 && k->u_tex >= 0 && k->u_sz >= 0 && k->u_c >= 0 && k->u_win >= 0 && k->u_st >= 0 ? 0 : -1;
}

/* 1280 -> 304 is more than 4:1, so both looks average a 4x4 grid of bilinear
 * taps instead of letting single samples shimmer. The plain look must work;
 * the glass one is a bonus that a picky driver may refuse. */
static int make_program(screen_egl_present_t *p) {
#define FS_HEAD "#extension GL_OES_EGL_image_external : require\nprecision highp float;\nuniform samplerExternalOES u_tex;\n"
    if (build_look(&p->look[1], FS_HEAD TILE_FS_PLAIN) != 0) { LOG("program link failed\n"); return -1; }
    p->plain = build_look(&p->look[0], FS_HEAD TILE_FS_BODY) != 0;
    if (p->plain) LOG("glass look refused by the driver; using the plain one\n");
    while (glGetError() != GL_NO_ERROR) { }
    return 0;
}

/* Bind the window to EGL and post one fully transparent picture. */
static int open_surface(screen_egl_present_t *p) {
    int interval = SWAP_INTERVAL;
    p->surf = eglCreateWindowSurface(p->dpy, p->cfg, (EGLNativeWindowType)p->win, NULL);
    if (p->surf == EGL_NO_SURFACE || bind_gl(p) != 0) return -1;
    if (!eglSwapInterval(p->dpy, SWAP_INTERVAL)) return -1;
    (void)screen_set_window_property_iv(p->win, SCREEN_PROPERTY_SWAP_INTERVAL, &interval);
    glViewport(0, 0, p->width, p->height);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    return eglSwapBuffers(p->dpy, p->surf) ? 0 : -1;
}

static int init_egl(screen_egl_present_t *p) {
    static const EGLint cfg_attr[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE };
    static const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLint major, minor, n = 0;
    const char *ext;
    p->dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (p->dpy == EGL_NO_DISPLAY || !eglInitialize(p->dpy, &major, &minor)) goto fail;
    if (!eglChooseConfig(p->dpy, cfg_attr, &p->cfg, 1, &n) || n < 1) goto fail;
    if (!eglBindAPI(EGL_OPENGL_ES_API)) goto fail;
    p->egl = eglCreateContext(p->dpy, p->cfg, EGL_NO_CONTEXT, ctx_attr);
    if (p->egl == EGL_NO_CONTEXT || open_surface(p) != 0) goto fail;
    ext = (const char *)glGetString(GL_EXTENSIONS);
    p->create_image = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    p->destroy_image = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    p->image_target = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)
        eglGetProcAddress("glEGLImageTargetTexture2DOES");
    if (!ext || !strstr(ext, "GL_OES_EGL_image_external") ||
        !p->create_image || !p->destroy_image || !p->image_target) {
        LOG("external-image support missing\n");
        return -1;
    }
    return make_program(p);
fail:
    LOG("EGL setup failed err=0x%x\n", (unsigned)eglGetError());
    return -1;
}

/* ---- decoder buffers ------------------------------------------------------ */

static int make_sources(screen_egl_present_t *p) {
    int fmt = QCOM_TILED_NV12, usage = QCOM_VIDEO_USAGE, zero = 0, size[2];
    unsigned i;
    size[0] = p->src_w; size[1] = p->src_h;
    p->src_buf = calloc(p->count, sizeof *p->src_buf);
    p->src_pix = calloc(p->count, sizeof *p->src_pix);
    p->src_ptr = calloc(p->count, sizeof *p->src_ptr);
    p->src_cap = calloc(p->count, sizeof *p->src_cap);
    p->images = calloc(p->count, sizeof *p->images);
    p->textures = calloc(p->count, sizeof *p->textures);
    if (!p->src_buf || !p->src_pix || !p->src_ptr || !p->src_cap || !p->images || !p->textures)
        return -1;
    if (screen_create_window(&p->src_win, p->ctx) != 0) { p->src_win = NULL; return -1; }
    if (screen_set_window_property_iv(p->src_win, SCREEN_PROPERTY_VISIBLE, &zero) != 0 ||
        screen_set_window_property_iv(p->src_win, SCREEN_PROPERTY_FORMAT, &fmt) != 0 ||
        screen_set_window_property_iv(p->src_win, SCREEN_PROPERTY_USAGE, &usage) != 0 ||
        screen_set_window_property_iv(p->src_win, SCREEN_PROPERTY_SIZE, size) != 0 ||
        screen_set_window_property_iv(p->src_win, SCREEN_PROPERTY_BUFFER_SIZE, size) != 0 ||
        screen_create_window_buffers(p->src_win, (int)p->count) != 0 ||
        screen_get_window_property_pv(p->src_win, SCREEN_PROPERTY_RENDER_BUFFERS,
                                      (void **)p->src_buf) != 0) return -1;
    glGenTextures((GLsizei)p->count, p->textures);
    for (i = 0; i < p->count; i++) {
        int stride = 0, off[3] = { 0, 0, 0 };
        unsigned crows = ((unsigned)(p->src_h + 1) / 2 + 31u) & ~31u;
        unsigned lrows = ((unsigned)p->src_h + 31u) & ~31u;
        if (screen_get_buffer_property_pv(p->src_buf[i], SCREEN_PROPERTY_POINTER,
                                          &p->src_ptr[i]) != 0 || !p->src_ptr[i]) return -1;
        if (screen_get_buffer_property_iv(p->src_buf[i], SCREEN_PROPERTY_STRIDE, &stride) != 0)
            stride = 0;
        screen_get_buffer_property_iv(p->src_buf[i], SCREEN_PROPERTY_PLANAR_OFFSETS, off);
        /* Conservative size; the OMX binder rejects a buffer that is too small. */
        if (stride > 0)
            p->src_cap[i] = off[1] > 0 ? (unsigned)off[1] + (unsigned)stride * crows
                                       : (unsigned)stride * (lrows + crows);
        if (screen_create_pixmap(&p->src_pix[i], p->ctx) != 0) { p->src_pix[i] = NULL; return -1; }
        if (screen_set_pixmap_property_iv(p->src_pix[i], SCREEN_PROPERTY_FORMAT, &fmt) != 0 ||
            screen_set_pixmap_property_iv(p->src_pix[i], SCREEN_PROPERTY_USAGE, &usage) != 0 ||
            screen_set_pixmap_property_iv(p->src_pix[i], SCREEN_PROPERTY_BUFFER_SIZE, size) != 0 ||
            screen_attach_pixmap_buffer(p->src_pix[i], p->src_buf[i]) != 0) return -1;
        p->images[i] = p->create_image(p->dpy, EGL_NO_CONTEXT, EGL_NATIVE_PIXMAP_KHR,
                                       (EGLClientBuffer)p->src_pix[i], NULL);
        if (p->images[i] == EGL_NO_IMAGE_KHR) return -1;
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, p->textures[i]);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        p->image_target(GL_TEXTURE_EXTERNAL_OES, (GLeglImageOES)p->images[i]);
        if (glGetError() != GL_NO_ERROR) return -1;
    }
    return 0;
}

/* gl_lock held, context current */
static void free_sources(screen_egl_present_t *p) {
    unsigned i;
    if (p->textures) glDeleteTextures((GLsizei)p->count, p->textures);
    for (i = 0; i < p->count; i++) {
        if (p->images && p->images[i] != EGL_NO_IMAGE_KHR) p->destroy_image(p->dpy, p->images[i]);
        if (p->src_pix && p->src_pix[i]) screen_destroy_pixmap(p->src_pix[i]);
    }
    if (p->src_win) screen_destroy_window(p->src_win);
    free(p->src_buf); free(p->src_pix); free(p->src_ptr);
    free(p->src_cap); free(p->images); free(p->textures);
    p->src_win = NULL; p->src_buf = NULL; p->src_pix = NULL; p->src_ptr = NULL;
    p->src_cap = NULL; p->images = NULL; p->textures = NULL;
    p->count = 0; p->src_w = p->src_h = 0;
}

/* ---- decoder/screen_egl_present.h ----------------------------------------- */

screen_egl_present_t *screen_egl_present_create_output(int width, int height,
                                                       volatile int *view, volatile int *style) {
    static const cam_rect_t def = { 720, 0, 304, 171 };
    screen_egl_present_t *p = calloc(1, sizeof *p);
    (void)view; (void)style;
    if (!p) return NULL;
    p->width = width; p->height = height;
    p->box = cam_parse_rect(getenv("BABYCAM_TILE"), def, width, height);
    p->dpy = EGL_NO_DISPLAY; p->surf = EGL_NO_SURFACE; p->egl = EGL_NO_CONTEXT;
    p->vc.surf = EGL_NO_SURFACE; p->vc.blank = 1;
    pthread_mutex_init(&p->gl_lock, NULL);
    if (start_watchdog() != 0 ||
        screen_create_context(&p->ctx, SCREEN_APPLICATION_CONTEXT) != 0) {
        p->ctx = NULL;
        goto fail;
    }
    if (open_window(p) != 0 || init_egl(p) != 0) goto fail;
    unbind_gl(p);
    cur = p;
    LOG("window ready %dx%d, tile box %d,%d %dx%d\n", width, height,
        p->box.x, p->box.y, p->box.w, p->box.h);
    return p;
fail:
    screen_egl_present_destroy(p);
    return NULL;
}

static void take_place(screen_egl_present_t *p, int *border);

int screen_egl_present_attach_sources(screen_egl_present_t *p, unsigned count, int w, int h) {
    int r = -1;
    if (!p || !count || w <= 0 || h <= 0) return -1;
    pthread_mutex_lock(&p->gl_lock);
    if (p->count == count && p->src_w == w && p->src_h == h) r = 0;
    else if (p->count == 0 && bind_gl(p) == 0) {
        p->count = count; p->src_w = w; p->src_h = h;
        r = make_sources(p);
        if (r != 0) {
            LOG("attaching %u %dx%d decoder buffers failed errno=%d egl=0x%x\n",
                count, w, h, errno, (unsigned)eglGetError());
            free_sources(p);
        } else {
            take_place(p, NULL);
            LOG("camera %dx%d -> tile %dx%d at %d,%d\n", w, h,
                p->tile.w, p->tile.h, p->tile.x, p->tile.y);
        }
        unbind_gl(p);
    }
    pthread_mutex_unlock(&p->gl_lock);
    return r;
}

void *screen_egl_present_source_pointer(screen_egl_present_t *p, unsigned i) {
    return p && i < p->count ? p->src_ptr[i] : NULL;
}
unsigned screen_egl_present_source_capacity(screen_egl_present_t *p, unsigned i) {
    return p && i < p->count ? p->src_cap[i] : 0;
}

static float toward(float v, float to, float step) { return v < to ? (v + step > to ? to : v + step) : (v - step < to ? to : v - step); }

/* One animation step: fades run in a fixed time, position and size glide. */
static void animate(screen_egl_present_t *p, int want, int edit) {
    uint64_t now = now_ms();
    float dt = (float)(now - p->anim_ms), k;
    if (dt > 100.0f) dt = 100.0f;
    p->anim_ms = now;
    if (p->op <= 0.0f) {                    /* appearing: start in place */
        p->ax = (float)p->tile.x; p->ay = (float)p->tile.y;
        p->aw = (float)p->tile.w; p->ah = (float)p->tile.h;
        p->ed = 0.0f;
    }
    k = dt / (dt + 45.0f);
    p->ax += ((float)p->tile.x - p->ax) * k; p->ay += ((float)p->tile.y - p->ay) * k;
    p->aw += ((float)p->tile.w - p->aw) * k; p->ah += ((float)p->tile.h - p->ah) * k;
    p->op = toward(p->op, want ? 1.0f : 0.0f, dt / 220.0f);
    p->ed = toward(p->ed, edit ? 1.0f : 0.0f, dt / 180.0f);
}

/* The glass look must never load the GPU that CarPlay and the map need. */
static void check_speed(screen_egl_present_t *p, uint64_t ms) {
    if (p->plain) return;
    p->slow_sum += ms;
    if (++p->slow_n < 60) return;
    if (p->frames < 200) LOG("drawing takes %lu ms on average\n", (unsigned long)(p->slow_sum / p->slow_n));
    if (p->slow_sum / p->slow_n > SLOW_DRAW_MS) {
        p->plain = 1;
        LOG("glass look too slow (%lu ms); using the plain one\n", (unsigned long)(p->slow_sum / p->slow_n));
    }
    p->slow_sum = 0; p->slow_n = 0;
}

static void take_place(screen_egl_present_t *p, int *border) {
    pthread_mutex_lock(&place_lock);
    if (place_set) { p->box = place_box; if (border) *border = place_border; }
    pthread_mutex_unlock(&place_lock);
    p->tile = cam_fit(p->box, p->src_w, p->src_h);
}

/* gl_lock held, context bound: a fully transparent window. */
static int draw_blank(screen_egl_present_t *p) {
    glViewport(0, 0, p->width, p->height);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (glGetError() != GL_NO_ERROR || !eglSwapBuffers(p->dpy, p->surf)) return -1;
    p->blank = 1;
    p->op = 0.0f;
    return 0;
}

static int vc_swap(screen_egl_present_t *p);

void cam_present_wipe(void) {
    screen_egl_present_t *p = cur;
    if (!p || pthread_mutex_trylock(&p->gl_lock) != 0) return;
    if (!p->blank && p->win && p->surf != EGL_NO_SURFACE) {
        if (bind_gl(p) == 0) (void)draw_blank(p);
        unbind_gl(p);
    }
    if (p->vc.win && !p->vc.blank) {
        if (eglMakeCurrent(p->dpy, p->vc.surf, p->vc.surf, p->egl)) {
            glViewport(0, 0, VC_W, VC_H);
            glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            if (vc_swap(p) == 0) { p->vc.blank = 1; p->vc.op = 0.0f; }
        }
        unbind_gl(p);
    }
    pthread_mutex_unlock(&p->gl_lock);
}

static void take_picture(screen_egl_present_t *p, unsigned i) {
    (void)eglWaitNative(EGL_CORE_NATIVE_ENGINE);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, p->textures[i]);
    /* Re-target every frame, or this driver keeps a stale chroma plane. */
    p->image_target(GL_TEXTURE_EXTERNAL_OES, (GLeglImageOES)p->images[i]);
}

static void quad(const struct look *k, int win_w, int win_h, float x, float y, float w, float h, float op, float ed) {
    static const GLfloat pos[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    glUseProgram(k->prog);
    glUniform1i(k->u_tex, 0);
    glUniform2f(k->u_win, (GLfloat)win_w, (GLfloat)win_h);
    glUniform2f(k->u_sz, w, h);
    glUniform2f(k->u_c, x + w * 0.5f, y + h * 0.5f);
    glUniform2f(k->u_st, op, ed);
    glEnableVertexAttribArray((GLuint)k->a_pos);
    glVertexAttribPointer((GLuint)k->a_pos, 2, GL_FLOAT, GL_FALSE, 0, pos);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glFinish();                             /* the decoder reuses the buffer next */
}

/* ---- driver display ------------------------------------------------------- */

static void vc_close(screen_egl_present_t *p) {
    struct vc *v = &p->vc;
    unbind_gl(p);
    pthread_mutex_lock(&vis_lock);
    vc_set(0);
    vc_win = NULL; vc_on = vc_live = vc_adopted = 0;
    pthread_mutex_unlock(&vis_lock);
    if (v->surf != EGL_NO_SURFACE) eglDestroySurface(p->dpy, v->surf);
    if (v->win) screen_destroy_window(v->win);
    v->surf = EGL_NO_SURFACE; v->win = NULL;
    v->adopted = v->check_in = 0; v->blank = 1; v->op = 0.0f;
}

static int vc_swap(screen_egl_present_t *p) {
    return glGetError() == GL_NO_ERROR && eglSwapBuffers(p->dpy, p->vc.surf) ? 0 : -1;
}

static int vc_open(screen_egl_present_t *p) {
    struct vc *v = &p->vc;
    int one = 1;
    v->win = make_window(p, VC_DISPLAYABLE, VC_W, VC_H, one);
    if (!v->win) return -1;
    v->surf = eglCreateWindowSurface(p->dpy, p->cfg, (EGLNativeWindowType)v->win, NULL);
    if (v->surf == EGL_NO_SURFACE || !eglMakeCurrent(p->dpy, v->surf, v->surf, p->egl)) return -1;
    (void)eglSwapInterval(p->dpy, one);
    (void)screen_set_window_property_iv(v->win, SCREEN_PROPERTY_SWAP_INTERVAL, &one);
    glViewport(0, 0, VC_W, VC_H);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (vc_swap(p) != 0) return -1;
    v->blank = 1; v->op = 0.0f; v->plain = p->plain;
    pthread_mutex_lock(&vis_lock);
    vc_win = v->win; vc_on = 1; vc_live = 0;
    vc_born_ms = vc_fresh_ms = now_ms();
    pthread_mutex_unlock(&vis_lock);
    LOG("driver display window ready\n");
    return 0;
}

/* gl_lock held. Trouble here never touches the centre tile: after a few
 * failures the driver display is simply left alone until CarPlay restarts. */
static void vc_frame(screen_egl_present_t *p, unsigned i) {
    struct vc *v = &p->vc;
    uint64_t now = now_ms();
    cam_rect_t r;
    float dt;
    char mode;
    int active;
    pthread_mutex_lock(&vis_lock);
    active = now < vc_until;
    mode = vc_mode;
    pthread_mutex_unlock(&vis_lock);
    if (!active && (!v->win || v->blank)) return;
    if (v->fails >= VC_MAX_FAILS || cam_vc_rect(mode, p->src_w, p->src_h, &r) != 0) return;
    if (!v->win) {
        if (now < v->retry_ms) return;
        if (vc_open(p) != 0) goto fail;
    }
    if (v->check_in-- <= 0) {
        if (window_lost(v->win, &v->adopted, VC_DISPLAYABLE)) goto fail;
        v->check_in = v->adopted ? 20 : 0;
    }
    if (!eglMakeCurrent(p->dpy, v->surf, v->surf, p->egl)) goto fail;
    dt = (float)(now - v->anim_ms);
    v->anim_ms = now;
    v->op = toward(v->op, active ? 1.0f : 0.0f, (dt > 100.0f ? 100.0f : dt) / 220.0f);
    glDisable(GL_BLEND);
    glViewport(0, 0, VC_W, VC_H);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    if (v->op > 0.0f) {
        uint64_t t0;
        take_picture(p, i);
        glClear(GL_COLOR_BUFFER_BIT);
        t0 = now_ms();
        quad(&p->look[v->plain], VC_W, VC_H, (float)r.x, (float)r.y, (float)r.w, (float)r.h, v->op, 0.0f);
        v->slow_sum += now_ms() - t0;
        if (++v->slow_n == 30) {
            unsigned long ms = (unsigned long)(v->slow_sum / v->slow_n);
            if (!v->slow) LOG("driver display drawing takes %lu ms\n", ms);
            v->slow = 1; v->slow_sum = 0; v->slow_n = 0;
            if (ms > SLOW_DRAW_MS && !v->plain) { v->plain = 1; LOG("driver display: plain look\n"); }
            else if (ms > SLOW_DRAW_MS * 3 / 2) { v->fails = VC_MAX_FAILS; LOG("driver display: too slow, off\n"); vc_close(p); return; }
        }
    } else glClear(GL_COLOR_BUFFER_BIT);
    if (vc_swap(p) != 0) goto fail;
    v->blank = v->op <= 0.0f;
    pthread_mutex_lock(&vis_lock);
    vc_adopted = v->adopted;
    vc_live = !v->blank;
    vc_fresh_ms = now_ms();
    vc_set(1);
    pthread_mutex_unlock(&vis_lock);
    return;
fail:
    v->fails++;
    LOG("driver display failed (%d of %d) egl=0x%x errno=%d\n", v->fails, VC_MAX_FAILS, (unsigned)eglGetError(), errno);
    vc_close(p);
    v->retry_ms = now_ms() + 1000;
}

static int tile_frame(screen_egl_present_t *p, unsigned i);

int screen_egl_present_frame(screen_egl_present_t *p, unsigned i, unsigned filled) {
    int r;
    if (!p || i >= p->count || !filled) return -1;
    pthread_mutex_lock(&p->gl_lock);
    r = tile_frame(p, i);
    vc_frame(p, i);
    unbind_gl(p);
    pthread_mutex_unlock(&p->gl_lock);
    return r;
}

/* gl_lock held */
static int tile_frame(screen_egl_present_t *p, unsigned i) {
    uint64_t t0;
    const char *stage;
    GLenum gl = GL_NO_ERROR;
    int ok = 0, border = 0, want;
    take_place(p, &border);
    pthread_mutex_lock(&vis_lock);
    want = vis_want;
    if (!want && p->blank) vis_fresh_ms = now_ms();
    pthread_mutex_unlock(&vis_lock);
    if (!want && p->blank) {                /* hidden: the decoder runs on, nothing is drawn */
        p->check_in = 0;
        return 0;
    }
    /* Three failures in a row make the sink call recover_output below. */
    stage = "window lost";
    if (!p->win || p->surf == EGL_NO_SURFACE) goto out;
    if (p->check_in-- <= 0) {
        p->check_in = 0;                    /* still lost? then check again next frame */
        if (window_lost(p->win, &p->adopted, CAM_DISPLAYABLE)) goto out;
        p->check_in = 20;
    }
    stage = "bind";
    if (bind_gl(p) != 0) goto out;
    animate(p, want, border);
    if (p->op <= 0.0f) {
        stage = "blank";
        if (draw_blank(p) != 0) goto out;
        ok = 1;
        goto fresh;
    }
    stage = "draw";
    take_picture(p, i);
    glDisable(GL_BLEND);
    glViewport(0, 0, p->width, p->height);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    t0 = now_ms();
    quad(&p->look[p->plain], p->width, p->height, p->ax, p->ay, p->aw, p->ah, p->op, p->ed);
    check_speed(p, now_ms() - t0);
    gl = glGetError();
    if (gl != GL_NO_ERROR) goto out;
    stage = "swap";
    if (!eglSwapBuffers(p->dpy, p->surf)) goto out;
    ok = 1;
    p->blank = 0;
    if (p->frames++ == 0) LOG("first camera picture drawn\n");
fresh:
    pthread_mutex_lock(&vis_lock);
    vis_fresh_ms = now_ms();
    vis_set(1);
    pthread_mutex_unlock(&vis_lock);
out:
    if (!ok) {
        p->check_in = 0;
        if (p->failures++ < 3 || p->failures % 120 == 0)
            LOG("frame failed at %s egl=0x%x gl=0x%x\n", stage, (unsigned)eglGetError(), (unsigned)gl);
    }
    return ok ? 0 : -1;
}

/* Fresh window and surface; decoder buffers and textures stay valid. */
int screen_egl_present_recover_output(screen_egl_present_t *p) {
    int r = -1;
    if (!p || p->egl == EGL_NO_CONTEXT) return -1;
    pthread_mutex_lock(&p->gl_lock);
    unbind_gl(p);
    if (p->surf != EGL_NO_SURFACE) eglDestroySurface(p->dpy, p->surf);
    p->surf = EGL_NO_SURFACE;
    close_window(p);
    if (open_window(p) == 0 && open_surface(p) == 0) r = 0;
    unbind_gl(p);
    LOG("window rebuild %s\n", r == 0 ? "ok" : "failed");
    pthread_mutex_unlock(&p->gl_lock);
    return r;
}

void screen_egl_present_destroy(screen_egl_present_t *p) {
    struct timespec grace = { 0, 50L * 1000000L };
    if (cur == p) cur = NULL;
    if (!p) return;
    cam_present_hide();
    pthread_mutex_lock(&p->gl_lock);
    if (p->egl != EGL_NO_CONTEXT) {
        if (bind_gl(p) == 0) glFinish();
        /* Scanout must let go of the pictures before their images are freed. */
        nanosleep(&grace, NULL);
        free_sources(p);
        if (p->look[0].prog) glDeleteProgram(p->look[0].prog);
        if (p->look[1].prog) glDeleteProgram(p->look[1].prog);
        unbind_gl(p);
        vc_close(p);
        if (p->surf != EGL_NO_SURFACE) eglDestroySurface(p->dpy, p->surf);
        eglDestroyContext(p->dpy, p->egl);
        /* No eglTerminate: on this driver it disturbs the HMI's EGL. */
    }
    close_window(p);
    if (p->ctx) screen_destroy_context(p->ctx);
    pthread_mutex_unlock(&p->gl_lock);
    pthread_mutex_destroy(&p->gl_lock);
    free(p);
}

/* No loader artwork here: the tile simply stays hidden until there is video. */
int  screen_egl_present_start_loader(screen_egl_present_t *p) { return p ? 0 : -1; }
void screen_egl_present_stop_loader(screen_egl_present_t *p) { (void)p; }
int  screen_egl_present_transition_active(screen_egl_present_t *p) { (void)p; return 0; }
void screen_egl_present_set_stream_pending(screen_egl_present_t *p, int on) { (void)p; (void)on; }
long screen_egl_present_loader_hold_remaining_ms(screen_egl_present_t *p) { (void)p; return 0; }
void screen_egl_present_reset_timing(screen_egl_present_t *p) { (void)p; }
