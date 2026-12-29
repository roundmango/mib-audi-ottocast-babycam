/* bc_same A B: exit 0 same bytes, 1 different, 2 unreadable. The unit has no cmp or checksum tool. */
#include <stdio.h>
#include <string.h>
int main(int c, char **v) {
    static char a[65536], b[65536];
    FILE *f, *g;
    size_t n, m;
    if (c != 3 || !(f = fopen(v[1], "rb")) || !(g = fopen(v[2], "rb"))) return 2;
    do {
        n = fread(a, 1, sizeof a, f);
        m = fread(b, 1, sizeof b, g);
        if (ferror(f) || ferror(g)) return 2;
        if (n != m || memcmp(a, b, n)) return 1;
    } while (n);
    return 0;
}
