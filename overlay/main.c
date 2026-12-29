/*
 * camera_overlay — shows the baby camera as a corner tile over CarPlay on the
 * Audi MMI. This file is the network and lifecycle core: it connects OUT to the
 * box over TCP, reads [u32 BE length][Annex-B H.264] messages and drives a sink.
 *
 * Fail-safe rules:
 *   - Own process. Trouble here never reaches CarPlay or the HMI.
 *   - Tile off: no connection, no decoder. Box absent: retry, nothing shown.
 *   - Every wait is bounded. No picture for STALE_MS takes the tile down (a
 *     frozen baby picture must never look live); DEAD_MS drops the link.
 *
 * Control: datagrams to 127.0.0.1:CTL_PORT (sent by the console-button hook):
 *   T toggle   1 show   0 hide   P button pressed   E start move/resize
 *   M dx dy move (pixels)   Z n resize (knob steps)   e finish and save
 *   V s|c|f  quick look on the driver display (Sport, Classic, large map); it
 *            must be repeated within VC_MS or it ends by itself. v ends it.
 * V is answered with '1' (live picture ready), '2' (video starting) or '0'.
 * P and E are answered with '1' (handled) or '0' (no camera: let the car's own
 * function run). SIGUSR1 also toggles. The port is also the single-instance
 * lock: a second copy waits, idle, until it is free.
 *
 * Env: BABYCAM_BOX (192.168.77.1)  BABYCAM_PORT (18555)  BABYCAM_CTL_PORT (18556)
 *   BABYCAM_RECONNECT_MS (2000)  BABYCAM_CONNECT_MS (4000)
 *   BABYCAM_STALE_MS (2000)      BABYCAM_DEAD_MS (8000)
 *   BABYCAM_VISIBLE (0 = start hidden)
 *   BABYCAM_WARM (1 = run the video from the start even when hidden)
 *   BABYCAM_STATE  file remembering shown/hidden across restarts (optional)
 *   BABYCAM_TILE  x,y,w,h      BABYCAM_TILE_FILE  where a moved tile is remembered
 *   BABYCAM_LINK_IP  our address on the dongle link; connect from there only
 *   BABYCAM_EVENTS  small log file that survives a restart of the MMI
 *   BABYCAM_START_DELAY_MS  no video before this long after our start
 *   BABYCAM_MAX_STARTS, BABYCAM_START_GAP_MS  limits on starting the decoder
 *   BABYCAM_OWNER_PID  exit when this process (CarPlay's) is gone (optional)
 */
#include "sink.h"
#include <stdarg.h>
#include "cam_present.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <time.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#define MAX_MSG   (4u * 1024u * 1024u)
#define SLICE_MS  100
#define EDIT_MS   10000
#define VC_MS     1500
#define VC_START_MS 8000
#define DISP_W    1024
#define DISP_H    480

static volatile sig_atomic_t g_term;
static volatile sig_atomic_t g_sig_toggles;

static struct {
    int visible, ctl_fd, ctl_port;
    uint64_t ctl_retry;
    int sig_seen;
    long owner;
    const char *state_file;
    int reconnect_ms, connect_ms, stale_ms, dead_ms;
    cam_sink_t *sink;
    int connected, editing;                /* editing ends by itself after EDIT_MS */
    uint64_t edit_until;
    cam_edit_t edit;
    const char *tile_file, *link_ip, *events;
    /* The decoder shares the video core with the cluster map, and starting it
     * is the risky part. So: once shown, the stream runs until CarPlay ends
     * and hiding only stops drawing; restarts are spaced out and limited. */
    int run, starts, max_starts, gap_ms;
    int vc; uint64_t run_since;
} g;

static void on_term(int s) { (void)s; g_term = 1; }
static void on_toggle(int s) { (void)s; g_sig_toggles++; }

static int env_int(const char *k, int def) {
    const char *v = getenv(k);
    char *end;
    long n;
    if (!v || !*v) return def;
    n = strtol(v, &end, 10);
    return (*end || n < 0 || n > 3600000) ? def : (int)n;
}

static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

unsigned nal_flags(const uint8_t *p, uint32_t len) {
    uint32_t i;
    unsigned f = 0;
    for (i = 0; i + 3 < len; i++) {
        unsigned t;
        if (p[i] || p[i + 1] || p[i + 2] != 1) continue;
        t = p[i + 3] & 0x1f;
        if (t == 7 || t == 8) f |= NAL_HAS_PARAMS;
        if (t >= 1 && t <= 5) f |= NAL_HAS_PICTURE;
        if (t == 5) f |= NAL_HAS_IDR;
        i += 3;
    }
    return f;
}

/* Log line that is also kept in a small file across MMI restarts. */
static void event(const char *fmt, ...) {
    char b[200];
    va_list ap;
    int fd;
    struct stat st;
    va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    fprintf(stderr, "[overlay] %s\n", b);
    if (!g.events) return;
    if (stat(g.events, &st) == 0 && st.st_size > 32 * 1024) {
        char old[256];
        if (snprintf(old, sizeof old, "%s.old", g.events) < (int)sizeof old) (void)rename(g.events, old);
    }
    fd = open(g.events, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    {
        char l[240];
        int n = snprintf(l, sizeof l, "%lu.%03lu %s\n", (unsigned long)(now_ms() / 1000), (unsigned long)(now_ms() % 1000), b);
        if (write(fd, l, (size_t)n) == n) (void)fsync(fd);
    }
    close(fd);
}

static void set_visible(int v) {
    if (v == g.visible) return;
    g.visible = v;
    if (v) g.run = 1;
    g.sink->want(g.sink, v);
    event("tile switched %s", v ? "on" : "off");
    if (g.state_file) {
        FILE *f = fopen(g.state_file, "w");
        if (f) { fputs(v ? "1\n" : "0\n", f); fclose(f); }
    }
}

static int make_ctl(int port);

static void load_visible(void) {
    FILE *f = g.state_file ? fopen(g.state_file, "r") : NULL;
    int c = f ? fgetc(f) : EOF;
    if (f) fclose(f);
    if (c == '0' || c == '1') g.visible = c - '0';
}

static void place(void) {
    cam_rect_t r = cam_edit_rect(&g.edit);
    g.sink->place(g.sink, r.x, r.y, r.w, r.h, g.editing);
}

/* The saved place wins over BABYCAM_TILE; anything unusable falls back to it. */
static void load_tile(void) {
    static const cam_rect_t def = { 720, 0, 304, 171 };
    cam_rect_t r = cam_parse_rect(getenv("BABYCAM_TILE"), def, DISP_W, DISP_H);
    char b[64] = "";
    FILE *f = g.tile_file ? fopen(g.tile_file, "r") : NULL;
    if (f) {
        if (fgets(b, sizeof b, f)) { b[strcspn(b, "\r\n")] = 0; r = cam_parse_rect(b, r, DISP_W, DISP_H); }
        fclose(f);
    }
    cam_edit_begin(&g.edit, r, DISP_W, DISP_H);
    place();
}

static void save_tile(void) {
    cam_rect_t r = cam_edit_rect(&g.edit);
    char tmp[256];
    FILE *f;
    int ok;
    if (!g.tile_file) return;
    if (snprintf(tmp, sizeof tmp, "%s.new", g.tile_file) >= (int)sizeof tmp) return;
    f = fopen(tmp, "w");
    ok = f && fprintf(f, "%d,%d,%d,%d\n", r.x, r.y, r.w, r.h) > 0;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, g.tile_file) != 0) {
        fprintf(stderr, "[overlay] could not save the tile place: %s\n", strerror(errno));
        unlink(tmp);
    }
    fprintf(stderr, "[overlay] tile placed at %d,%d,%d,%d\n", r.x, r.y, r.w, r.h);
}

static void end_edit(void) {
    cam_rect_t r;
    if (!g.editing) return;
    g.editing = 0;
    r = cam_edit_rect(&g.edit);
    g.edit.x = r.x; g.edit.y = r.y;        /* keep what was seen, snapped */
    place();
    save_tile();
}

/* One control message. Returns the answer for P, E and V, else 0. */
static char command(const char *m) {
    int a, b;
    switch (m[0]) {
    case 'T': set_visible(!g.visible); break;
    case '1': set_visible(1); break;
    case '0': set_visible(0); break;
    case 'P':
        if (g.editing) { end_edit(); return '1'; }
        if (!g.visible) { set_visible(1); return '1'; }
        if (g.sink->shown(g.sink)) { set_visible(0); return '1'; }
        return g.connected ? '1' : '0';    /* starting up, or no camera */
    case 'E':
        if (!g.visible || !g.sink->shown(g.sink)) return '0';
        g.editing = 1; g.edit_until = now_ms() + EDIT_MS;
        place();
        return '1';
    case 'M':
        if (g.editing && sscanf(m + 1, "%d %d", &a, &b) == 2) {
            cam_edit_move(&g.edit, a, b); g.edit_until = now_ms() + EDIT_MS; place();
        }
        break;
    case 'Z':
        if (g.editing && sscanf(m + 1, "%d", &a) == 1) {
            cam_edit_size(&g.edit, a); g.edit_until = now_ms() + EDIT_MS; place();
        }
        break;
    case 'e': end_edit(); break;
    case 'V':
        if (m[1] != ' ' || !m[2] || !strchr("scf", m[2])) return '0';
        if (!g.run) { g.run = 1; g.run_since = now_ms(); }
        a = g.sink->vc(g.sink, m[2], VC_MS);
        if (a && !g.vc) event("driver display on (%c)", m[2]);
        if (a) { g.vc = 1; return '1'; }
        return g.connected || (g.run_since && now_ms() - g.run_since < VC_START_MS) ? '2' : '0';
    case 'v':
        (void)g.sink->vc(g.sink, 0, 0);
        if (g.vc) event("driver display off");
        g.vc = 0;
        break;
    }
    return 0;
}

/* Drain toggle requests. Returns 1 while the tile should be running. */
static int control(void) {
    char m[48], answer;
    struct sockaddr_in from;
    socklen_t fl;
    ssize_t n;
    if (g.ctl_fd < 0 && now_ms() >= g.ctl_retry) {
        g.ctl_fd = make_ctl(g.ctl_port);
        g.ctl_retry = now_ms() + 1000;
        if (g.ctl_fd >= 0) {
            load_visible();                /* as the previous instance left it */
            load_tile();
            g.sink->want(g.sink, g.visible);
            if (g.visible || env_int("BABYCAM_WARM", 0)) g.run = 1;
            fprintf(stderr, "[overlay] ready, tile %s\n", g.visible ? "on" : "off");
        }
    }
    int sigs = (int)g_sig_toggles;
    if ((sigs - g.sig_seen) & 1) set_visible(!g.visible);
    g.sig_seen = sigs;
    while (g.ctl_fd >= 0 && (fl = sizeof from,
           n = recvfrom(g.ctl_fd, m, sizeof m - 1, 0, (struct sockaddr *)&from, &fl)) > 0) {
        m[n] = 0;
        answer = command(m);
        if (answer) (void)sendto(g.ctl_fd, &answer, 1, 0, (struct sockaddr *)&from, fl);
    }
    if (g.editing && (!g.visible || now_ms() >= g.edit_until)) end_edit();
    if (g.owner > 0 && kill((pid_t)g.owner, 0) != 0 && errno == ESRCH) {
        fprintf(stderr, "[overlay] CarPlay process %ld ended\n", g.owner);
        g.owner = 0;
        g_term = 1;
    }
    return !g_term && g.ctl_fd >= 0 && g.run;
}

/* Wait up to ms for fd (or just wait when fd < 0), waking early for control. */
static int wait_fd(int fd, short events, int ms) {
    struct pollfd p[2];
    int n = 0, r, main_ix = -1;
    if (fd >= 0) { p[n].fd = fd; p[n].events = events; p[n].revents = 0; main_ix = n++; }
    if (g.ctl_fd >= 0) { p[n].fd = g.ctl_fd; p[n].events = POLLIN; p[n].revents = 0; n++; }
    r = poll(p, (nfds_t)n, ms);
    return r > 0 && main_ix >= 0 && p[main_ix].revents != 0;
}

static int make_ctl(int port) {
    struct sockaddr_in a;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        static int logged;
        if (!logged++) fprintf(stderr, "[overlay] control port %d: %s; waiting\n", port, strerror(errno));
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    return fd;
}

/* Non-blocking socket, connected within connect_ms, or -1. */
static int connect_box(const char *host, int port) {
    struct sockaddr_in a;
    uint64_t end = now_ms() + (uint64_t)g.connect_ms;
    int fd, one = 1, err = 0;
    socklen_t el = sizeof err;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, host, &a.sin_addr) != 1) return -1;
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    if (g.link_ip) {
        /* Only over the dongle's link: without it this fails here, instead of
         * the attempt going out through the car's modem. */
        struct sockaddr_in l;
        memset(&l, 0, sizeof l);
        l.sin_family = AF_INET;
        if (inet_pton(AF_INET, g.link_ip, &l.sin_addr) != 1 || bind(fd, (struct sockaddr *)&l, sizeof l) != 0) goto fail;
    }
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        if (errno != EINPROGRESS) goto fail;
        while (!wait_fd(fd, POLLOUT, SLICE_MS))
            if (!control() || now_ms() >= end) goto fail;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err != 0) goto fail;
    }
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    return fd;
fail:
    close(fd);
    return -1;
}

/* One connection. Returns when it ends for any reason; never waits unbounded. */
static const char *run_stream(int fd, cam_sink_t *sink) {
    uint8_t hdr[4], *buf = NULL;
    uint32_t cap = 0, len = 0, got = 0;
    int in_body = 0;
    uint64_t last = now_ms();              /* last complete video message */
    int fed = 0;
    const char *why = "switched off";

    while (control()) {
        uint8_t *dst = in_body ? buf : hdr;
        uint32_t want = in_body ? len : 4;
        ssize_t r;
        uint64_t idle = now_ms() - last;
        if (idle >= (uint64_t)g.stale_ms) sink->hide(sink);
        if (idle >= (uint64_t)g.dead_ms) { why = "no picture, link dropped"; break; }

        r = recv(fd, dst + got, want - got, 0);
        if (r == 0) { why = "box closed the link"; break; }
        if (r < 0) {
            if (errno == EINTR) continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK) { why = strerror(errno); break; }
            wait_fd(fd, POLLIN, SLICE_MS);
            continue;
        }
        got += (uint32_t)r;
        if (got < want) continue;
        got = 0;
        if (!in_body) {
            len = (uint32_t)hdr[0] << 24 | (uint32_t)hdr[1] << 16 | (uint32_t)hdr[2] << 8 | hdr[3];
            if (len == 0) continue;                          /* keep-alive */
            if (len > MAX_MSG) { why = "bad message length"; break; }
            if (len > cap) {
                uint8_t *nb = (uint8_t *)realloc(buf, len);
                if (!nb) { why = "out of memory"; break; }
                buf = nb; cap = len;
            }
            in_body = 1;
            continue;
        }
        in_body = 0;
        if (!fed) { fed = 1; g.starts++; event("video start %d", g.starts); }
        {
            uint64_t t = now_ms();
            int rc = sink->data(sink, buf, len);
            t = now_ms() - t;
            if (t > 700) event("decoder call took %lu ms", (unsigned long)t);
            if (rc != 0) { why = "decoder asked for a restart"; break; }
        }
        /* Read the clock after the sink: starting the decoder takes seconds. */
        if (nal_flags(buf, len)) last = now_ms();
    }
    free(buf);
    return why;
}

/* The log is in RAM on the car. Start it over rather than let it grow. */
static void cap_log(void) {
    struct stat st;
    if (fstat(2, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 512 * 1024 && ftruncate(2, 0) == 0)
        fprintf(stderr, "[overlay] log restarted\n");
}

int main(void) {
    const char *host = getenv("BABYCAM_BOX");
    int port = env_int("BABYCAM_PORT", 18555);
    int absent_logged = 0;
    uint64_t first;
    cam_sink_t *sink;
    struct sigaction sa;

    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term;   sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
    sa.sa_handler = on_toggle; sigaction(SIGUSR1, &sa, NULL);
    sa.sa_handler = SIG_IGN;   sigaction(SIGPIPE, &sa, NULL);

    if (!host || !*host) host = "192.168.77.1";
    g.reconnect_ms = env_int("BABYCAM_RECONNECT_MS", 2000);
    g.connect_ms   = env_int("BABYCAM_CONNECT_MS", 4000);
    g.stale_ms     = env_int("BABYCAM_STALE_MS", 2000);
    g.dead_ms      = env_int("BABYCAM_DEAD_MS", 8000);
    if (getenv("BABYCAM_OWNER_PID")) g.owner = atol(getenv("BABYCAM_OWNER_PID"));
    g.visible      = env_int("BABYCAM_VISIBLE", 0) ? 1 : 0;
    g.state_file   = getenv("BABYCAM_STATE");
    if (g.state_file && !*g.state_file) g.state_file = NULL;
    g.tile_file    = getenv("BABYCAM_TILE_FILE");
    if (g.tile_file && !*g.tile_file) g.tile_file = NULL;
    g.link_ip      = getenv("BABYCAM_LINK_IP");
    if (g.link_ip && !*g.link_ip) g.link_ip = NULL;
    g.events       = getenv("BABYCAM_EVENTS");
    if (g.events && !*g.events) g.events = NULL;
    g.max_starts   = env_int("BABYCAM_MAX_STARTS", 6);
    g.gap_ms       = env_int("BABYCAM_START_GAP_MS", 20000);
    g.ctl_fd = -1;
    g.ctl_port = env_int("BABYCAM_CTL_PORT", 18556);

#ifdef BABYCAM_OMX
    sink = sink_omx_create();
#else
    sink = sink_log_create();
#endif
    if (!sink) return 1;
    g.sink = sink;
    event("started: box %s:%d", host, port);
    first = now_ms() + (uint64_t)env_int("BABYCAM_START_DELAY_MS", 0);

    while (!g_term) {
        int fd;
        uint64_t end;
        cap_log();
        if (!control()) { if (!g_term) wait_fd(-1, 0, SLICE_MS * 5); continue; }
        /* Not while the cluster map sets up its own video after CarPlay starts. */
        if (g.starts >= g.max_starts || now_ms() < first) { wait_fd(-1, 0, SLICE_MS * 5); continue; }
        fd = connect_box(host, port);
        if (fd >= 0) {
            const char *why;
            int before = g.starts;
            absent_logged = 0;
            fprintf(stderr, "[overlay] connected\n");
            g.connected = 1;
            why = run_stream(fd, sink);
            g.connected = 0;
            close(fd);
            event("stream ended: %s", why);
            sink->clear(sink);
            if (g.starts != before) {
                event("video stopped");
                if (g.starts >= g.max_starts) event("video start limit reached; off until CarPlay restarts");
                for (end = now_ms() + (uint64_t)g.gap_ms; control() && now_ms() < end; )
                    wait_fd(-1, 0, SLICE_MS);
            }
        } else if (!absent_logged && control()) {
            absent_logged = 1;
            fprintf(stderr, "[overlay] box not reachable; retrying quietly\n");
        }
        for (end = now_ms() + (uint64_t)g.reconnect_ms; control() && now_ms() < end; )
            wait_fd(-1, 0, SLICE_MS);
    }
    sink->close(sink);
    fprintf(stderr, "[overlay] exit\n");
    return 0;
}
