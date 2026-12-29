// Relays the camera's UDP between wlan0 and the Mac on usb0. 19000 = control, 19999 = SRT video.
// Type-2 packets on 19000 are ~37 Mbit/s of filler: counted and dropped here.
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <poll.h>
#include <time.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
static int mk(const char *dev, const char *ip, int port)
{
	int s = socket(AF_INET, SOCK_DGRAM, 0), one = 1, buf = 2 << 20;
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
	a.sin_addr.s_addr = ip ? inet_addr(ip) : INADDR_ANY;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	setsockopt(s, SOL_SOCKET, SO_RCVBUFFORCE, &buf, sizeof buf);
	if (setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, dev, strlen(dev) + 1)) perror(dev);
	if (bind(s, (void *)&a, sizeof a)) { perror("bind"); exit(1); }
	return s;
}
int main(int argc, char **argv)
{
	static const int port[2] = { 19000, 19999 };
	struct pollfd p[4]; struct sockaddr_in cam[2] = {0}, mac[2], from;
	unsigned long up[2] = {0}, down[2] = {0}, filler = 0, err = 0; static unsigned char b[65536];
	const char *macip = argc > 1 ? argv[1] : "192.168.77.2"; time_t last = time(0);
	setvbuf(stdout, 0, _IOLBF, 0);
	for (int i = 0; i < 2; i++) {
		p[2*i].fd = mk("wlan0", 0, port[i]); p[2*i+1].fd = mk("usb0", "192.168.77.1", port[i]);
		p[2*i].events = p[2*i+1].events = POLLIN;
		mac[i] = (struct sockaddr_in){ .sin_family = AF_INET, .sin_port = htons(port[i]) }; mac[i].sin_addr.s_addr = inet_addr(macip);
	}
	printf("camrelay up, sending to %s\n", macip);
	for (;;) {
		poll(p, 4, 1000);
		for (int i = 0; i < 4; i++) {
			if (!(p[i].revents & (POLLIN | POLLERR))) continue;
			int c = i / 2;
			for (int k = 0; k < 64; k++) {
				socklen_t l = sizeof from; ssize_t n = recvfrom(p[i].fd, b, sizeof b, MSG_DONTWAIT, (void *)&from, &l);
				if (n < 0) { if (errno == ECONNREFUSED) { err++; continue; } break; }
				if (i & 1) { // from the Mac
					if (from.sin_addr.s_addr != mac[c].sin_addr.s_addr || !cam[c].sin_port) continue;
					if (sendto(p[2*c].fd, b, n, 0, (void *)&cam[c], sizeof cam[c]) < 0) err++; else down[c]++;
				} else {
					if (c == 0) {
						if (n < 9 || memcmp(b, "\xc0\x01\xc0\xde", 4)) continue;
					}
					if (cam[c].sin_addr.s_addr != from.sin_addr.s_addr || cam[c].sin_port != from.sin_port) {
						cam[c] = from; printf("port %d: camera at %s:%d\n", port[c], inet_ntoa(from.sin_addr), ntohs(from.sin_port));
					}
					if (c == 0 && b[8] == 2) { filler++; continue; }
					if (sendto(p[2*c+1].fd, b, n, 0, (void *)&mac[c], sizeof mac[c]) < 0) err++; else up[c]++;
				}
			}
		}
		if (time(0) - last >= 10) {
			printf("control %lu/%lu video %lu/%lu filler dropped %lu errors %lu\n", up[0], down[0], up[1], down[1], filler, err); last = time(0);
		}
	}
}
