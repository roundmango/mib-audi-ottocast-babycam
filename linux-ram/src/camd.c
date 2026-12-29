// Camera daemon for the dongle: pairs with the camera (UDP control), receives its SRT stream, unpacks the
// msgpack messages and serves the H.264 over TCP.
//   raw port    : Annex-B, SPS/PPS before every keyframe, AUD after each picture (Mac/simulator app)
//   framed port : [u32 BE length][payload], first message = SPS+PPS, then one per picture (car overlay)
// usage: camd [-c CAMERA_SIDE_IP] [-i CAMERA_IFACE] [-o OUTPUT_IFACE] [-p PORT_OFFSET] [-m MSG_DIR]
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <srt/srt.h>

#define MAXCL 6
#define QLEN 256
#define MAX_QUEUE (4u << 20)
#define MAX_LAG 1.0
#define DEAD_AFTER 10.0
#define MAXMSG (4u << 20)

typedef struct { int ref; size_t len; double t; uint8_t d[]; } Buf;
typedef struct { int fd, framed, need_idr, has_cfg; Buf *q[QLEN]; int h, n; size_t off, size; double progress; } Client;
static Client cl[MAXCL];
static volatile sig_atomic_t quit;
static uint8_t cfg[1024]; static size_t cfglen;
static uint8_t *in; static size_t inlen;
static unsigned long frames, lost, skips;

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void on_term(int s) { (void)s; quit = 1; }
static void unref(Buf *b) { if (--b->ref == 0) free(b); }
static uint32_t be(const uint8_t *p, int n) { uint32_t v = 0; while (n--) v = v << 8 | *p++; return v; }

static void drop(Client *c)
{
	while (c->n) { unref(c->q[c->h]); c->h = (c->h + 1) % QLEN; c->n--; }
	close(c->fd); c->fd = -1; printf("%s client gone\n", c->framed ? "framed" : "raw");
}
static int put(Client *c, Buf *b)
{
	if (c->n == QLEN) return 0;
	b->ref++; c->q[(c->h + c->n++) % QLEN] = b; c->size += b->len; return 1;
}
static void skip(Client *c) // keep only a partly sent message, restart at the next keyframe
{
	int keep = c->off ? 1 : 0;
	while (c->n > keep) { Buf *b = c->q[(c->h + --c->n) % QLEN]; c->size -= b->len; unref(b); }
	if (!c->need_idr) { skips++; printf("%s client is slow; skipping to the next keyframe\n", c->framed ? "framed" : "raw"); }
	c->need_idr = 1;
}
static void flush_client(Client *c)
{
	uint8_t x[512]; ssize_t r = recv(c->fd, x, sizeof x, MSG_DONTWAIT);
	if (r == 0 || (r < 0 && errno != EAGAIN)) { drop(c); return; }
	while (c->n) {
		Buf *b = c->q[c->h];
		ssize_t n = send(c->fd, b->d + c->off, b->len - c->off, MSG_DONTWAIT | MSG_NOSIGNAL);
		if (n < 0) { if (errno != EAGAIN || now() - c->progress > DEAD_AFTER) drop(c); return; }
		c->progress = now(); c->off += n;
		if (c->off == b->len) { c->h = (c->h + 1) % QLEN; c->n--; c->size -= b->len; c->off = 0; unref(b); }
	}
	c->progress = now();
}
static Buf *mkbuf(size_t n) { Buf *b = malloc(sizeof *b + n); if (!b) { perror("malloc"); exit(1); } b->ref = 1; b->len = n; b->t = now(); return b; }
static Buf *framed(const uint8_t *p, size_t n)
{
	Buf *b = mkbuf(n + 4); b->d[0] = n >> 24; b->d[1] = n >> 16; b->d[2] = n >> 8; b->d[3] = n; memcpy(b->d + 4, p, n); return b;
}
static void feed(const uint8_t *au, size_t n, int idr)
{
	static const uint8_t aud[6] = { 0, 0, 0, 1, 9, 0xf0 };
	size_t k = idr ? cfglen : 0; Buf *raw = mkbuf(k + n + 6), *fr = framed(au, n), *fc = framed(cfg, cfglen);
	memcpy(raw->d, cfg, k); memcpy(raw->d + k, au, n); memcpy(raw->d + k + n, aud, 6);
	frames++;
	for (int i = 0; i < MAXCL; i++) {
		Client *c = &cl[i]; if (c->fd < 0) continue;
		if (c->n && (now() - c->q[c->h]->t > MAX_LAG || c->size > MAX_QUEUE || c->n > QLEN - 4)) skip(c);
		if (idr && cfglen) c->need_idr = 0;
		if (c->need_idr) continue;
		if (!c->framed) put(c, raw);
		else { if (!c->has_cfg) c->has_cfg = put(c, fc); put(c, fr); }
		flush_client(c);
	}
	unref(raw); unref(fr); unref(fc);
}
static int nal(const uint8_t *p, size_t n) { for (size_t i = 0; i + 3 < n && i < 64; i++) if (!p[i] && !p[i+1] && p[i+2] == 1) return p[i+3] & 31; return -1; }

// ---- msgpack: item() returns the size of the item at p, 0 = need more data, -1 = invalid
typedef struct { int kind; const uint8_t *p; size_t n; } Item; // kind: 's' string, 'b' binary, 'a' array, 'm' map, '.' other
static long item(const uint8_t *p, size_t n, Item *it, int depth)
{
	if (!n) return 0;
	if (depth > 16) return -1;
	uint8_t b = p[0]; size_t hd = 1, len = 0, cnt = 0; int k = '.';
	if (b < 0x80 || b >= 0xe0) ;
	else if (b < 0x90) { k = 'm'; cnt = b & 15; }
	else if (b < 0xa0) { k = 'a'; cnt = b & 15; }
	else if (b < 0xc0) { k = 's'; len = b & 31; }
	else switch (b) {
		case 0xc0: case 0xc2: case 0xc3: break;
		case 0xc4: case 0xc5: case 0xc6: k = 'b'; hd = 1 + (1 << (b - 0xc4)); break;
		case 0xd9: case 0xda: case 0xdb: k = 's'; hd = 1 + (1 << (b - 0xd9)); break;
		case 0xc7: case 0xc8: case 0xc9: hd = 1 + (1 << (b - 0xc7)); if (n < hd) return 0; len = be(p + 1, hd - 1) + 1; break;
		case 0xca: hd = 5; break;
		case 0xcb: hd = 9; break;
		case 0xcc: case 0xcd: case 0xce: case 0xcf: hd = 1 + (1 << (b - 0xcc)); break;
		case 0xd0: case 0xd1: case 0xd2: case 0xd3: hd = 1 + (1 << (b - 0xd0)); break;
		case 0xd4: case 0xd5: case 0xd6: case 0xd7: case 0xd8: len = 1 + (1 << (b - 0xd4)); break;
		case 0xdc: case 0xdd: k = 'a'; hd = b == 0xdc ? 3 : 5; break;
		case 0xde: case 0xdf: k = 'm'; hd = b == 0xde ? 3 : 5; break;
		default: return -1;
	}
	if (n < hd) return 0;
	if (hd > 1 && (k == 's' || k == 'b')) len = be(p + 1, hd - 1);
	if (hd > 1 && (k == 'a' || k == 'm')) cnt = be(p + 1, hd - 1);
	if (len > MAXMSG || cnt > 65536) return -1;
	if (it) { it->kind = k; it->p = p + hd; it->n = (k == 'a' || k == 'm') ? cnt : len; }
	if (k != 'a' && k != 'm') return n < hd + len ? 0 : (long)(hd + len);
	if (k == 'm') cnt *= 2;
	size_t o = hd;
	while (cnt--) { long r = item(p + o, n - o, 0, depth + 1); if (r <= 0) return r; o += r; }
	return o;
}
static void message(const uint8_t *p, size_t n)
{
	Item top, e; const uint8_t *q, *end = p + n; long r;
	if (item(p, n, &top, 0) <= 0 || top.kind != 'a' || top.n < 4) return;
	q = top.p; q += item(q, end - q, 0, 0); q += item(q, end - q, 0, 0);	// flag, id
	r = item(q, end - q, &e, 0); q += r;
	if (e.kind != 's' || e.n != 14 || memcmp(e.p, "MediaFeedFrame", 14)) return;
	item(q, end - q, &e, 0); if (e.kind != 'a') return;
	size_t cnt = e.n; q = e.p;
	while (cnt--) {
		Item x; r = item(q, end - q, &x, 0); q += r; if (x.kind != 'b' && x.kind != 's') continue; // the camera packs its video as msgpack strings
		int t = nal(x.p, x.n);
		if (t == 7 && x.n <= sizeof cfg) {
			if (cfglen != x.n || memcmp(cfg, x.p, x.n)) { memcpy(cfg, x.p, x.n); cfglen = x.n; for (int i = 0; i < MAXCL; i++) cl[i].has_cfg = 0; }
		} else if (t == 1 || t == 5) feed(x.p, x.n, t == 5);
		return;
	}
}
static void stream(const uint8_t *d, size_t n)
{
	// every camera message starts a new packet, so resync there after any loss
	if (n > 16 && d[0] == 0x95 && d[1] == 0xc3)
		for (int i = 3; i <= 7; i++) if (d[i] == 0xae && !memcmp(d + i + 1, "MediaFeed", 9)) { if (inlen) lost++; inlen = 0; break; }
	if (inlen + n > MAXMSG) { inlen = 0; lost++; return; }
	memcpy(in + inlen, d, n); inlen += n;
	size_t o = 0; long r = 0;
	while (o < inlen && (r = item(in + o, inlen - o, 0, 0)) > 0) { message(in + o, r); o += r; }
	if (r < 0) { inlen = 0; lost++; return; }
	memmove(in, in + o, inlen - o); inlen -= o;
}
static int sock(int type, const char *dev, int port)
{
	int s = socket(AF_INET, type | SOCK_NONBLOCK, 0), one = 1; struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	if (dev && setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, dev, strlen(dev) + 1)) { perror(dev); exit(1); }
	if (bind(s, (void *)&a, sizeof a) || (type == SOCK_STREAM && listen(s, 4))) { perror("bind"); exit(1); }
	return s;
}
static void accept_client(int ls, int fr)
{
	int fd, i, one = 1, sb = 128 << 10;
	while ((fd = accept4(ls, 0, 0, SOCK_NONBLOCK)) >= 0) {
		for (i = 0; i < MAXCL && cl[i].fd >= 0; i++) ;
		if (i == MAXCL) { close(fd); continue; }
		setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one); setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sb, sizeof sb);
		memset(&cl[i], 0, sizeof cl[i]); cl[i].fd = fd; cl[i].framed = fr; cl[i].need_idr = 1; cl[i].progress = now();
		printf("%s client connected\n", fr ? "framed" : "raw");
	}
}
static size_t load(const char *dir, const char *n, uint8_t *b, size_t max)
{
	char f[256]; snprintf(f, sizeof f, "%s/msg-%s.bin", dir, n); FILE *h = fopen(f, "rb"); if (!h) { perror(f); exit(1); }
	size_t r = fread(b, 1, max, h); fclose(h); return r;
}
int main(int argc, char **argv)
{
	const char *cip = "192.168.1.101", *cif = "wlan0", *oif = "usb0", *dir = "/usr/share/camd"; int off = 0, o, no = 0;
	while ((o = getopt(argc, argv, "c:i:o:p:m:")) > 0) switch (o) {
		case 'c': cip = optarg; break; case 'i': cif = optarg; break; case 'o': oif = optarg; break;
		case 'p': off = atoi(optarg); break; case 'm': dir = optarg; break; default: return 2; }
	static uint8_t idle[2000], start[2000], stop[2000], b[65536];
	size_t il = load(dir, "idle", idle, 2000), sl = load(dir, "start", start, 2000), pl = load(dir, "stop", stop, 2000);
	setvbuf(stdout, 0, _IOLBF, 0); signal(SIGPIPE, SIG_IGN); signal(SIGTERM, on_term); signal(SIGINT, on_term);
	in = malloc(MAXMSG); for (int i = 0; i < MAXCL; i++) cl[i].fd = -1;
	int u = sock(SOCK_DGRAM, cif, 19000 + off), lr = sock(SOCK_STREAM, oif, 18554 + off), lf = sock(SOCK_STREAM, oif, 18555 + off);
	srt_startup(); srt_setloglevel(2);
	SRTSOCKET l = srt_create_socket(), cam = SRT_INVALID_SOCK; int ep = srt_epoll_create(), ev = SRT_EPOLL_IN | SRT_EPOLL_ERR, sev = SRT_EPOLL_IN;
	srt_setsockflag(l, SRTO_RCVSYN, &no, sizeof no);
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(19999 + off) }, peer = {0}; a.sin_addr.s_addr = inet_addr(cip);
	if (srt_bind(l, (void *)&a, sizeof a) == SRT_ERROR || srt_listen(l, 2) == SRT_ERROR) { printf("srt: %s\n", srt_getlasterror_str()); return 1; }
	srt_epoll_add_usock(ep, l, &ev);
	srt_epoll_add_ssock(ep, u, &sev); srt_epoll_add_ssock(ep, lr, &sev); srt_epoll_add_ssock(ep, lf, &sev);
	printf("camd up: camera on %s (%s), output on %s ports %d/%d\n", cif, cip, oif, 18554 + off, 18555 + off);
	double tidle = 0, tstart = 0, tstat = now(); unsigned long f0 = 0;
	while (!quit) {
		SRTSOCKET rs[4]; SYSSOCKET ss[4]; int rn = 4, sn = 4; double t = now();
		if (srt_epoll_wait(ep, rs, &rn, 0, 0, 10, ss, &sn, 0, 0) < 0) rn = 0;
		struct sockaddr_in from; socklen_t fl = sizeof from; ssize_t n;
		while ((n = recvfrom(u, b, sizeof b, 0, (void *)&from, &fl)) >= 0) {
			if (n >= 9 && !memcmp(b, "\xc0\x01\xc0\xde", 4)) {
				if (from.sin_addr.s_addr != peer.sin_addr.s_addr || from.sin_port != peer.sin_port) printf("camera at %s:%d\n", inet_ntoa(from.sin_addr), ntohs(from.sin_port));
				peer = from;
			}
			fl = sizeof from;
		}
		if (peer.sin_port && t > tidle) { sendto(u, idle, il, 0, (void *)&peer, sizeof peer); tidle = t + .3; }
		if (cam != SRT_INVALID_SOCK) tstart = t + 3; // repeating "start" restarts the stream, so only while nothing is connected
		else if (peer.sin_port && t > tstart) { sendto(u, start, sl, 0, (void *)&peer, sizeof peer); tstart = t + 4; }
		SRTSOCKET s = SRT_INVALID_SOCK;
		for (int i = 0; i < rn; i++) if (rs[i] == l) s = srt_accept(l, 0, 0);
		if (s != SRT_INVALID_SOCK) {
			if (cam != SRT_INVALID_SOCK) { srt_epoll_remove_usock(ep, cam); srt_close(cam); }
			cam = s; inlen = 0; srt_setsockflag(cam, SRTO_RCVSYN, &no, sizeof no); srt_epoll_add_usock(ep, cam, &ev); printf("camera connected\n");
		}
		while (cam != SRT_INVALID_SOCK) {
			int g = srt_recvmsg(cam, (char *)b, sizeof b);
			if (g > 0) { stream(b, g); continue; }
			if (srt_getsockstate(cam) != SRTS_CONNECTED) { srt_epoll_remove_usock(ep, cam); srt_close(cam); cam = SRT_INVALID_SOCK; printf("camera disconnected\n"); }
			break;
		}
		accept_client(lr, 0); accept_client(lf, 1);
		for (int i = 0; i < MAXCL; i++) if (cl[i].fd >= 0) flush_client(&cl[i]);
		if (t - tstat > 10) {
			int k = 0; for (int i = 0; i < MAXCL; i++) k += cl[i].fd >= 0;
			printf("%.1f fps, %d client(s), %lu resyncs, %lu skips\n", (frames - f0) / (t - tstat), k, lost, skips); f0 = frames; tstat = t;
		}
	}
	if (peer.sin_port) sendto(u, stop, pl, 0, (void *)&peer, sizeof peer);
	if (cam != SRT_INVALID_SOCK) srt_close(cam);
	srt_close(l); srt_cleanup(); return 0;
}
