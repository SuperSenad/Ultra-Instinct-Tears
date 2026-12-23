// [UIT 0572] launcher/benchcmp.h on a report as src/host/uit_bench.c writes it.
//   cc -c -O2 -Isrc/host src/host/uit_bench.c -o /tmp/bc_b.o && c++ -O2 -Wall -Ilauncher -Isrc/host tools/tests/test_benchcmp.cpp /tmp/bc_b.o -lm -o /tmp/bc && /tmp/bc
#include <stdio.h>
#include "benchcmp.h"
#include "uit_bench.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d %s\n", __LINE__, #c); fails++; } } while (0)
static mini::string report(float ms, const char *const *env, int bg, int early) {
    float t[200], s[200];
    for (int i = 0; i < 200; i++) t[i] = i == 7 ? 20.0f : ms;
    UitBenchStats st;
    uit_bench_stats(t, 200, s, &st);
    UitBenchInfo in = {"1.4.0", "abc1234", "2026-12-23 10:00:00", "NVIDIA GeForce RTX 3080 Ti", 60, early, 0, bg,
                       "  Window:       3840x2160 pixels, full screen\n  Game canvas:  3840x2160\n  Upscaler:     Off\n", env, "x.csv", ""};
    static char b[8192];
    uit_bench_report(b, sizeof b, &st, &in);
    return b;
}
int main() {
    const char *ea[] = {"TOTK_FPS=120", "TOTK_REFLEX=on", "TOTK_ANISO=16", nullptr}, *eb[] = {"TOTK_FPS=120", "TOTK_NV_PRESENT=1", "TOTK_ANISO=8", nullptr};
    bc::Report a = bc::parse(report(10, ea, 0, 0)), b = bc::parse(report(8, eb, 0, 0));
    CHECK(a.ok && b.ok && a.avg > 99 && a.avg < 100 && a.slowest == 20 && a.low1 > 50 && a.low1 < 100 && !a.background && !a.early);
    CHECK(a.version == "1.4.0 (commit abc1234)" && a.gpu == "NVIDIA GeForce RTX 3080 Ti" && a.canvas == "3840x2160" && a.upscaler == "Off" && a.started == "2026-12-23 10:00:00");
    auto d = bc::differ(a, b);
    CHECK(d.size() == 3 && d[0].key == "TOTK_REFLEX" && d[1].key == "TOTK_ANISO" && d[2].key == "TOTK_NV_PRESENT");
    CHECK(d[0].before == "on" && d[0].after == "-" && d[1].before == "16" && d[1].after == "8" && d[2].before == "-");
    CHECK(bc::differ(a, a).empty());
    CHECK(bc::verdict(a, a).find("About the same") == 0 && bc::verdict(a, b).find("faster") != mini::string::npos && bc::verdict(b, a).find("slower") != mini::string::npos);
    CHECK(bc::change(100, 108.2, "FPS") == "100.0  \xE2\x86\x92  108.2 FPS  (+8.2%)" && bc::change(100, 95, "FPS") == "100.0  \xE2\x86\x92  95.0 FPS  (-5.0%)");
    CHECK(bc::num(-0.04, 1) == "0.0" && bc::num(7.05, 2) == "7.05" && bc::num(3, 0) == "3");
    CHECK(bc::parse(report(10, ea, 1, 1)).background && bc::parse(report(10, ea, 1, 1)).early);
    CHECK(!bc::parse("").ok && !bc::parse("Frame rate\n  Average:").ok && !bc::parse("junk\n\n:\n").ok);
    CHECK(bc::url_encode("a b&c=1\n\xC3\xA9") == "a%20b%26c%3D1%0A%C3%A9");
    bc::Report r = a;
    r.cfg.push_back({"TOTK_ROMFS", "C:\\Users\\Sam\\romfs"}), r.cfg.push_back({"TOTK_USER_NAME", "Sam Smith"});
    for (int i = 0; i < 200; i++) r.cfg.push_back({"TOTK_SOMETHING_" + mini::to_string(i), "1"});
    mini::string u = bc::share_url("https://github.com/o/r", r, "CPU, GPU");
    CHECK(u.size() < 2000 && u.find("TOTK_FPS%3D120") != mini::string::npos && u.find("Sam") == mini::string::npos && u.find("ROMFS") == mini::string::npos && u.find("%28and%20more%29") != mini::string::npos);
    CHECK(u.find(' ') == mini::string::npos && u.find("&hw=CPU%2C%20GPU&how=") != mini::string::npos);
    printf(fails ? "%d FAILED\n" : "ok\n", fails);
    return fails != 0;
}
