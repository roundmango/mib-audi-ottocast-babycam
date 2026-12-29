/* Tile geometry for moving and resizing by hand. Pure; no I/O. */
#include "cam_present.h"
#define MIN_W 176
#define SNAP  16
#define PAD   12        /* the glass rim floats a little off the screen edge */
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int snap(int v, int room) {
    if (v <= PAD + SNAP) return PAD;
    if (v >= room - PAD - SNAP) return room - PAD;
    if (v >= room / 2 - SNAP / 2 && v <= room / 2 + SNAP / 2) return room / 2;
    return v;
}
void cam_edit_begin(cam_edit_t *e, cam_rect_t r, int dw, int dh) {
    e->dw = dw; e->dh = dh; e->x = r.x; e->y = r.y;
    e->w = r.w; e->h = r.w * 9 / 16;
    cam_edit_size(e, 0);
}
void cam_edit_move(cam_edit_t *e, int dx, int dy) {
    e->x = clampi(e->x + clampi(dx, -2000, 2000), PAD, e->dw - e->w - PAD);
    e->y = clampi(e->y + clampi(dy, -2000, 2000), PAD, e->dh - e->h - PAD);
}
/* Grow or shrink around whatever the tile rests on: an edge stays an edge. */
void cam_edit_size(cam_edit_t *e, int steps) {
    cam_rect_t s = cam_edit_rect(e);
    int maxw = (e->dh - 2 * PAD) * 16 / 9 / 16 * 16, w, h;             /* multiples of 16: exactly 16:9 */
    if (maxw > e->dw - 2 * PAD) maxw = (e->dw - 2 * PAD) / 16 * 16;
    w = clampi(e->w + clampi(steps, -50, 50) * 32, MIN_W, maxw) / 16 * 16;
    h = w * 9 / 16;
    if (s.x == PAD) e->x = PAD;
    else if (s.x == e->dw - e->w - PAD) e->x = e->dw - w - PAD;
    else e->x += (e->w - w) / 2;
    if (s.y == PAD) e->y = PAD;
    else if (s.y == e->dh - e->h - PAD) e->y = e->dh - h - PAD;
    else e->y += (e->h - h) / 2;
    e->w = w; e->h = h;
    cam_edit_move(e, 0, 0);
}
cam_rect_t cam_edit_rect(const cam_edit_t *e) {
    cam_rect_t r;
    r.x = snap(e->x, e->dw - e->w); r.y = snap(e->y, e->dh - e->h);
    r.w = e->w; r.h = e->h;
    return r;
}
