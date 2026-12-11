/* [UIT 0481] The play time file and counting rules (src/host/uit_playtime.h).
 *   cc -O1 -Wall tools/tests/test_playtime.c -o /tmp/t/playtime && /tmp/t/playtime */
#include "../../src/host/uit_playtime.h"

#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(x) do { if (!(x)) { fails++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

static int parse(const char *t, uint64_t *s) { return uit_pt_parse(t, strlen(t), s); }

int main(void) {
    uint64_t s = 7;
    CHECK(parse("total_seconds 3725", &s) && s == 3725);
    CHECK(parse("total_seconds 0\n", &s) && s == 0);
    CHECK(parse("total_seconds 12\r\n", &s) && s == 12);
    CHECK(parse("\xEF\xBB\xBFtotal_seconds 5\n", &s) && s == 5);
    const char *bad[] = {"", "total_seconds", "total_seconds ", "total_seconds x", "total_seconds 12 extra", "total_seconds -3",
                         "total_seconds 12\n\n", "seconds 12", "total_seconds 99999999999999999999", "total_seconds 3153600000000\n"};
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) { s = 7; CHECK(!parse(bad[i], &s) && s == 7); }
    char b[48];
    CHECK(uit_pt_format(b, 0) == 16 && !strcmp(b, "total_seconds 0\n"));
    CHECK(uit_pt_format(b, 1234567) && !strcmp(b, "total_seconds 1234567\n") && parse(b, &s) && s == 1234567);
    CHECK(uit_pt_tick(1000, 1, 1) == 1000 && uit_pt_tick(8 * 3600 * 1000ull, 1, 1) == UIT_PT_TICK_CAP_MS);
    CHECK(uit_pt_tick(1000, 0, 1) == 0 && uit_pt_tick(1000, 1, 0) == 0);
    uit_pt_text(b, 30); CHECK(!strcmp(b, "under a minute"));
    uit_pt_text(b, 5 * 60); CHECK(!strcmp(b, "5 min"));
    uit_pt_text(b, 59 * 60 + 59); CHECK(!strcmp(b, "59 min"));
    uit_pt_text(b, 12 * 3600 + 5 * 60); CHECK(!strcmp(b, "12 h 05 min"));
    uit_pt_text(b, 3600); CHECK(!strcmp(b, "1 h 00 min"));
    printf("playtime: %s\n", fails ? "FAILED" : "all ok");
    return fails != 0;
}
