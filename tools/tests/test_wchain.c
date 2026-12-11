// [UIT 0472] Box test of the wait chain (src/host/uit_wchain.h): a frame thread waits on a worker, which waited on a
// second worker; the walk finds the links in order with the right times and addresses, stops at the frame's start and
// at self-ended or short waits, the ring wraps, equal paths add up, the table keeps the common paths, and the lines fit.
// cc -O2 -Wall -Werror -Isrc/host tools/tests/test_wchain.c -o /tmp/t && /tmp/t
#include "uit_wchain.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
static wc_ring R[3];
static const wc_ring *look(void *ctx, uint32_t h) { (void)ctx; return h >= 0x1001 && h <= 0x1003 ? &R[h - 0x1001] : NULL; }
#define MS 1000000ull

int main(void) {
    wc_tab tab; memset(&tab, 0, sizeof tab);
    for (int fr = 0; fr < 300; fr++) {
        uint64_t L = (uint64_t)fr * 17 * MS + 100 * MS, P = L + 16 * MS;
        // worker 2 (0x1003) waits 1..4 ms on a handle that... nobody: not a link (timeout) / worker 1 (0x1002) waits for 0x1003
        wc_put(&R[2], &(wc_ev){L + 1 * MS, L + 4 * MS, 0, 0x80000100, 0, 1, 0, 4});   // a timeout: no waker
        wc_put(&R[1], &(wc_ev){L + 2 * MS, L + 6 * MS, L + 6 * MS - 10000, 0x80000200, 0x80000300, 2, 0x1003, 2});
        wc_put(&R[0], &(wc_ev){L + 1 * MS, L + 1 * MS + 5000, L + 1 * MS + 4000, 0x80000900, 0x80000901, 3, 0x1002, 1});   // too short
        wc_put(&R[0], &(wc_ev){L + 3 * MS, L + 9 * MS, L + 9 * MS - 20000, 0x80000400, 0x80000500, 4, 0x1002, 1});
        wc_put(&R[0], &(wc_ev){L + 10 * MS, L + 11 * MS, L + 11 * MS, 0x80000600, 0, 5, 0x1001, 0});   // ended by itself
        wc_path p; wc_walk(&p, 0x1001, P, L, look, NULL);
        if (fr == 0) {
            CHECK(p.n == 2, "two links (%d)", p.n);
            CHECK(p.l[0].h == 0x1001 && p.l[0].waker == 0x1002 && p.l[0].wait_lr == 0x80000400 && p.l[0].sig_lr == 0x80000500, "link 1");
            CHECK(p.l[0].wait_ns == 6 * MS && p.l[0].run_ns == 7 * MS, "link 1 times (%llu %llu)", (unsigned long long)p.l[0].wait_ns, (unsigned long long)p.l[0].run_ns);
            CHECK(p.l[1].h == 0x1002 && p.l[1].waker == 0x1003 && p.l[1].wait_ns == 4 * MS && p.l[1].run_ns == 9 * MS - 20000 - 6 * MS, "link 2 (run from its wake to the signal)");
            CHECK(p.tail_h == 0x1003 && p.tail_ns == 6 * MS - 10000, "the tail: the last thread from the frame's start to its signal");
        }
        wc_add(&tab, &p);
    }
    CHECK(tab.frames == 300 && tab.none == 0, "frames");
    int one = 0; for (int i = 0; i < WC_PATHS; i++) if (tab.a[i].key) one++;
    CHECK(one == 1 && tab.a[0].frames == 300, "one path, 300 frames (%d)", one);
    // a wait that began before the frame counts from the frame's start; the walk never goes before L
    memset(R, 0, sizeof R);
    wc_put(&R[0], &(wc_ev){50 * MS, 70 * MS, 70 * MS, 0x80000400, 0x80000500, 4, 0x1002, 1});
    wc_put(&R[1], &(wc_ev){10 * MS, 20 * MS, 20 * MS, 0x80000200, 0x80000300, 2, 0x1003, 2});
    wc_path p; wc_walk(&p, 0x1001, 75 * MS, 60 * MS, look, NULL);
    CHECK(p.n == 1 && p.l[0].wait_ns == 10 * MS && p.tail_h == 0x1002, "clipped at the frame start, nothing older (%d)", p.n);
    wc_walk(&p, 0x1009, 75 * MS, 60 * MS, look, NULL);
    CHECK(p.n == 0 && p.tail_h == 0x1009, "unknown thread: no links");
    // ring wrap: only the last WC_RING kept, newest found
    memset(R, 0, sizeof R);
    for (int i = 0; i < 1000; i++) wc_put(&R[0], &(wc_ev){(uint64_t)i * MS, (uint64_t)i * MS + 500000, (uint64_t)i * MS + 500000, (uint64_t)i, 0, 0, 0x1002, 1});
    const wc_ev *e = wc_last(&R[0], 2000 * MS, 0, 0x1001);
    CHECK(e && e->wait_lr == 999, "newest after the wrap");
    // the table: many one-off paths do not push out a common one
    wc_tab t2; memset(&t2, 0, sizeof t2);
    wc_path c = {1, {{0x1001, 0x1002, 1, 0xA, 0xB, MS, MS}}, 0x1002, MS};
    for (int i = 0; i < 50; i++) wc_add(&t2, &c);
    for (int i = 0; i < 500; i++) { wc_path o = {1, {{0x1001, 0x1002, 1, 0x100 + (uint64_t)i, 0xB, MS, MS}}, 0x1002, MS}; wc_add(&t2, &o); }
    int found = 0; for (int i = 0; i < WC_PATHS; i++) if (t2.a[i].key == wc_key(&c) && t2.a[i].frames == 50) found = 1;
    CHECK(found && t2.frames == 550, "the common path stays");
    char b[2048];
    int nl = wc_fmt(&tab, 300, b, (int)sizeof b);
    printf("%s\n", b);
    CHECK(nl == 1 && strstr(b, "h=0x1001 ran 7.00 ms after waiting 6.00 ms (mutex) at 0x80000400 for h=0x1002, signalled at 0x80000500"), "the line");
    char s[100]; wc_fmt(&t2, 1, s, (int)sizeof s);
    CHECK(strlen(s) < sizeof s, "a short buffer is cut");
    printf(fails ? "FAIL (%d)\n" : "ok\n", fails);
    return fails != 0;
}
