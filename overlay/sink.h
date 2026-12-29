/*
 * camera_overlay sink interface. main.c owns the box connection and hands the
 * stream to a sink: sink_log.c (host + tests) or sink_omx.c (the car).
 */
#ifndef CAMERA_OVERLAY_SINK_H
#define CAMERA_OVERLAY_SINK_H

#include <stdint.h>

typedef struct cam_sink cam_sink_t;
struct cam_sink {
    /* One Annex-B message: parameter sets, or one access unit. 0 = accepted;
     * <0 = continuity lost, so reconnect and start again from a keyframe. */
    int  (*data)(cam_sink_t *s, const uint8_t *data, uint32_t len);
    /* Take the tile off the screen now. Must not block; safe to repeat. */
    void (*hide)(cam_sink_t *s);
    /* Stream over (box gone): hide and release the decoder. */
    void (*clear)(cam_sink_t *s);
    /* Final teardown at process exit. */
    void (*close)(cam_sink_t *s);
    /* Tile position and move/resize border; 1 while a live picture shows. */
    void (*place)(cam_sink_t *s, int x, int y, int w, int h, int border);
    int  (*shown)(cam_sink_t *s);
    /* 0 = keep decoding but draw nothing. Never starts or stops the decoder. */
    void (*want)(cam_sink_t *s, int on);
    /* Driver display quick look, see cam_present_vc. */
    int  (*vc)(cam_sink_t *s, char mode, int ms);
    void *priv;
};

cam_sink_t *sink_log_create(void);
cam_sink_t *sink_omx_create(void);   /* QNX build only */

/* NAL kinds present in an Annex-B message (whole message, not just the first). */
enum { NAL_HAS_PARAMS = 1, NAL_HAS_PICTURE = 2, NAL_HAS_IDR = 4 };
unsigned nal_flags(const uint8_t *p, uint32_t len);

#endif
