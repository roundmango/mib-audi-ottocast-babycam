/*
 * In-car sink: decoder/sink_omx_qnx.c (OMX) + cam_present.c (Screen/EGL tile).
 *
 * Nothing here exists until the first camera data arrives: no window, no EGL,
 * no decoder. With the box absent or the tile switched off since boot, CarPlay
 * runs exactly as it does without us.
 */
#include "sink.h"
#include "cam_present.h"
#include "decoder/av_sink.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

typedef struct { cam_sink_t base; int opened, session; } omx_sink_t;

static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

static int s_data(cam_sink_t *s, const uint8_t *d, uint32_t len) {
    omx_sink_t *o = (omx_sink_t *)s->priv;
    if (!o->opened) {
        /* Failed open releases everything it made; the next connection retries. */
        if (av_sink_open() != 0) {
            fprintf(stderr, "[overlay] Screen/EGL open failed; will retry\n");
            return -1;
        }
        o->opened = 1;
    }
    o->session = 1;
    return av_sink_frame(d, len, now_ms());
}

static void s_place(cam_sink_t *s, int x, int y, int w, int h, int border) {
    cam_rect_t r = { x, y, w, h };
    (void)s;
    cam_present_place(r, border);
}
static int s_shown(cam_sink_t *s) { (void)s; return cam_present_shown(); }

static void s_want(cam_sink_t *s, int on) { (void)s; cam_present_want(on); }

static int s_vc(cam_sink_t *s, char mode, int ms) { (void)s; return cam_present_vc(mode, ms); }

static void s_hide(cam_sink_t *s) { (void)s; cam_present_hide(); cam_present_wipe(); }

static void s_clear(cam_sink_t *s) {
    omx_sink_t *o = (omx_sink_t *)s->priv;
    s_hide(s);                          /* first: teardown can take seconds */
    if (o->opened && o->session) av_sink_session_end();
    o->session = 0;
    s_hide(s);                          /* a last queued frame may have shown */
}

static void s_close(cam_sink_t *s) {
    omx_sink_t *o = (omx_sink_t *)s->priv;
    cam_present_hide();
    if (o->opened) av_sink_close();
    o->opened = o->session = 0;
}

cam_sink_t *sink_omx_create(void) {
    omx_sink_t *o = (omx_sink_t *)calloc(1, sizeof(*o));
    if (!o) return NULL;
    /* The managed window is the full central display; the tile is drawn inside. */
    setenv("ALTSCREEN_W", "1024", 1);
    setenv("ALTSCREEN_H", "480", 1);
    setenv("ALTSCREEN_PRESENT_FIFO", "0", 1);        /* newest picture wins */
    /* Mod finding: opening a decoder while the cluster encoder shuts down can
     * wedge the video core. Always take the long settle. */
    setenv("ALTSCREEN_OMX_SETTLE_MS", "2000", 0);
    o->base.place = s_place; o->base.shown = s_shown; o->base.want = s_want; o->base.vc = s_vc;
    o->base.data = s_data; o->base.hide = s_hide;
    o->base.clear = s_clear; o->base.close = s_close; o->base.priv = o;
    return &o->base;
}
