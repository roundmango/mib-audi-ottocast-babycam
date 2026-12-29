#include "cam_present.h"
#include <stdio.h>

cam_rect_t cam_fit(cam_rect_t box, int sw, int sh) {
    cam_rect_t r = box;
    if (sw <= 0 || sh <= 0) return r;
    if ((long)box.w * sh <= (long)box.h * sw) r.h = (int)((long)box.w * sh / sw);
    else r.w = (int)((long)box.h * sw / sh);
    if (r.w < 1) r.w = 1;
    if (r.h < 1) r.h = 1;
    r.x = box.x + box.w - r.w;
    return r;
}

cam_rect_t cam_parse_rect(const char *s, cam_rect_t def, int dw, int dh) {
    cam_rect_t r;
    char extra;
    if (!s || sscanf(s, "%d,%d,%d,%d%c", &r.x, &r.y, &r.w, &r.h, &extra) != 4) return def;
    if (r.x < 0 || r.y < 0 || r.w < 16 || r.h < 16 ||
        r.w > dw || r.h > dh || r.x > dw - r.w || r.y > dh - r.h) return def;
    return r;
}
