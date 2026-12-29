/* Extra controls of the camera presenter, beyond decoder/screen_egl_present.h. */
#ifndef CAM_PRESENT_H
#define CAM_PRESENT_H

/* Hide the tile window. Never waits for the GPU; no-op when nothing is shown.
 * The next successfully drawn picture shows it again. */
void cam_present_hide(void);

typedef struct { int x, y, w, h; } cam_rect_t;

/* Largest src-shaped rectangle inside box, anchored to the box's top-right. */
cam_rect_t cam_fit(cam_rect_t box, int src_w, int src_h);
/* "x,y,w,h" clipped to the display; returns def when missing or unusable. */
cam_rect_t cam_parse_rect(const char *s, cam_rect_t def, int disp_w, int disp_h);

/* Where the tile goes from the next picture on, and whether it has a border.
 * Never waits for the GPU. */
void cam_present_place(cam_rect_t box, int border);
/* 0 = keep the video running but leave the tile transparent. */
void cam_present_want(int on);
/* Make the window transparent now, in case the car keeps showing it. Skipped
 * while a picture is being drawn or the GPU is stuck. */
void cam_present_wipe(void);
/* 1 while a live picture is on the screen. */
int cam_present_shown(void);

/* Driver display quick look. mode s, c or f (layout) keeps it on for ms more;
 * 0 ends it. 1 = a live picture is in the window, so it may be shown now. */
int cam_present_vc(char mode, int ms);
int cam_vc_rect(char mode, int src_w, int src_h, cam_rect_t *out);

/* Moving and resizing (cam_edit.c). x,y are where the finger put it; the rect is snapped. */
typedef struct { int dw, dh, x, y, w, h; } cam_edit_t;
cam_rect_t cam_edit_rect(const cam_edit_t *e);
void cam_edit_begin(cam_edit_t *e, cam_rect_t r, int disp_w, int disp_h);
void cam_edit_move(cam_edit_t *e, int dx, int dy);
void cam_edit_size(cam_edit_t *e, int steps);

#endif
