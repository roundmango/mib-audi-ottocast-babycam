/* Logging sink: counts frames, prints a rate. No decode, no display. */
#include "sink.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

typedef struct {
    cam_sink_t base;
    long frames, idr, bytes;
    double t0;
    int have_config, shown;
} log_sink_t;

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

static int s_data(cam_sink_t *s, const uint8_t *d, uint32_t len) {
    log_sink_t *l = (log_sink_t *)s->priv;
    unsigned f = nal_flags(d, len);
    double dt;
    if (f & NAL_HAS_PARAMS) {
        if (!l->have_config) fprintf(stderr, "[overlay] stream config: %u bytes\n", len);
        l->have_config = 1;
    }
    if (!(f & NAL_HAS_PICTURE)) return 0;
    if (!l->have_config) return -1;
    if (!l->shown) { l->shown = 1; fprintf(stderr, "[overlay] tile SHOWN\n"); }
    if (l->frames == 0) l->t0 = now();
    l->frames++; l->bytes += len;
    if (f & NAL_HAS_IDR) l->idr++;
    dt = now() - l->t0;
    if (dt >= 2.0) {
        fprintf(stderr, "[overlay] %.1f fps, %ld keyframes, %.0f kbit/s\n",
                l->frames / dt, l->idr, l->bytes * 8.0 / 1000.0 / dt);
        l->frames = l->idr = l->bytes = 0;
    }
    return 0;
}

static void s_place(cam_sink_t *s, int x, int y, int w, int h, int border) {
    (void)s;
    fprintf(stderr, "[overlay] tile at %d,%d %dx%d%s\n", x, y, w, h, border ? " border" : "");
}
static int s_shown(cam_sink_t *s) { return ((log_sink_t *)s->priv)->shown; }
static void s_want(cam_sink_t *s, int on) { (void)s; fprintf(stderr, "[overlay] picture %s\n", on ? "wanted" : "hidden"); }

static int s_vc(cam_sink_t *s, char mode, int ms) { (void)ms; return mode && ((log_sink_t *)s->priv)->shown; }

static void s_hide(cam_sink_t *s) {
    log_sink_t *l = (log_sink_t *)s->priv;
    if (l->shown) fprintf(stderr, "[overlay] tile HIDDEN\n");
    l->shown = 0;
}

static void s_clear(cam_sink_t *s) {
    log_sink_t *l = (log_sink_t *)s->priv;
    s_hide(s);
    l->frames = l->idr = l->bytes = 0; l->have_config = 0;
}

static void s_close(cam_sink_t *s) { s_clear(s); }

cam_sink_t *sink_log_create(void) {
    log_sink_t *l = (log_sink_t *)calloc(1, sizeof(*l));
    if (!l) return NULL;
    l->base.place = s_place; l->base.shown = s_shown; l->base.want = s_want; l->base.vc = s_vc;
    l->base.data = s_data; l->base.hide = s_hide;
    l->base.clear = s_clear; l->base.close = s_close; l->base.priv = l;
    return &l->base;
}
