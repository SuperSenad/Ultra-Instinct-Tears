// [UIT 0572] About > Compare benchmarks: the numbers of a benchmarks\*.txt report (src/host/uit_bench.c writes it) and what
// differs between two of them. No SDL and no files here: tools/tests/test_benchcmp.cpp.
#pragma once
#include "mini.h"
#include <stdlib.h>
#include <string.h>

namespace bc {
struct Report {
    bool ok = false;
    mini::string version, started, gpu, window, canvas, upscaler;
    double avg = 0, low1 = 0, low01 = 0, slowest = 0;   // FPS, FPS, FPS, ms
    bool early = false, background = false;
    mini::vector<mini::pair<mini::string, mini::string>> cfg;   // TOTK_* as the run had them
};
inline mini::string trim(const mini::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\r' || s[a] == '\t')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\r' || s[b - 1] == '\t')) b--;
    return s.substr(a, b - a);
}
inline Report parse(const mini::string &t) {
    Report r;
    bool rate = false, time = false;
    for (size_t at = 0; at < t.size();) {
        size_t e = t.find('\n', at);
        if (e == mini::string::npos) e = t.size();
        mini::string l = trim(t.substr(at, e - at));
        at = e + 1;
        if (l == "Frame rate") { rate = true, time = false; continue; }
        if (l == "Frame time") { time = true, rate = false; continue; }
        if (l.empty()) { rate = time = false; continue; }
        if (l.rfind("TOTK_", 0) == 0) {
            size_t q = l.find('=');
            if (q != mini::string::npos) r.cfg.push_back({l.substr(0, q), l.substr(q + 1)});
            continue;
        }
        size_t c = l.find(':');
        if (c == mini::string::npos) continue;
        mini::string k = l.substr(0, c), v = trim(l.substr(c + 1));
        if (rate && k == "Average") r.avg = atof(v.c_str());
        else if (rate && k == "1% low") r.low1 = atof(v.c_str());
        else if (rate && k == "0.1% low") r.low01 = atof(v.c_str());
        else if (time && k == "Maximum") r.slowest = atof(v.c_str());
        else if (k == "Build") r.version = v;
        else if (k == "Started") r.started = v;
        else if (k == "GPU") r.gpu = v;
        else if (k == "Window") r.window = v;
        else if (k == "Game canvas") r.canvas = v;
        else if (k == "Upscaler") r.upscaler = v;
        if (k == "Note" && v.find("background") != mini::string::npos) r.background = true;
        if (k == "Length" && v.find("stopped early") != mini::string::npos) r.early = true;
    }
    r.ok = r.avg > 0;
    return r;
}
inline mini::string num(double v, int digits) {
    long long k = 1;
    for (int i = 0; i < digits; i++) k *= 10;
    long long n = (long long)(v * (double)k + (v < 0 ? -0.5 : 0.5));
    mini::string s = n < 0 ? "-" : "";
    if (n < 0) n = -n;
    s += mini::to_string(n / k);
    if (digits) {
        mini::string f = mini::to_string(n % k);
        while ((int)f.size() < digits) f = "0" + f;
        s += "." + f;
    }
    return s;
}
inline double percent(double a, double b) { return a > 0 ? (b - a) * 100.0 / a : 0; }
// "112.6 -> 121.8 FPS (+8.2%)"
inline mini::string change(double a, double b, const char *unit) {
    double p = percent(a, b);
    return num(a, 1) + "  \xE2\x86\x92  " + num(b, 1) + " " + unit + "  (" + (p >= 0.05 ? "+" : "") + num(p, 1) + "%)";
}
// The settings that are not the same in both ("-": that run did not have the line, so the default)
struct Diff { mini::string key, before, after; };
inline mini::vector<Diff> differ(const Report &a, const Report &b) {
    mini::vector<Diff> out;
    auto get = [](const Report &r, const mini::string &k) {
        for (auto &c : r.cfg) if (c.first == k) return c.second;
        return mini::string("-");
    };
    for (auto &c : a.cfg) { mini::string v = get(b, c.first); if (v != c.second) out.push_back({c.first, c.second, v}); }
    for (auto &c : b.cfg) if (get(a, c.first) == "-") out.push_back({c.first, "-", c.second});
    return out;
}
// One sentence about the result. Two runs of the same build in the same place differ by a percent or two by themselves.
inline mini::string verdict(const Report &a, const Report &b) {
    double p = percent(a.avg, b.avg);
    if (p < 2 && p > -2) return "About the same: two runs of the same thing often differ by 1 to 2%.";
    return "The newer run was " + num(p < 0 ? -p : p, 1) + "% " + (p > 0 ? "faster" : "slower") + " on average.";
}
inline mini::string url_encode(const mini::string &s) {
    static const char *hex = "0123456789ABCDEF";
    mini::string o;
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = (unsigned char)s[i];
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-' || c == '_' || c == '.' || c == '~') o += mini::string(1, (char)c);
        else { o += "%"; o += mini::string(1, hex[c >> 4]); o += mini::string(1, hex[c & 15]); }
    }
    return o;
}
// The filled-in "How it runs on my PC" form. Windows opens links of up to about 2,000 characters, so the settings stop
// before that; a setting that holds a folder or a name (a path can contain the player's name) is never in it.
inline mini::string share_url(const mini::string &repo, const Report &b, const mini::string &hw) {
    mini::string u = repo + "/issues/new?template=hardware_report.yml&title=" + url_encode("How it runs: " + (b.gpu.empty() ? mini::string("my PC") : b.gpu)) +
                     "&version=" + url_encode(b.version) + "&hw=" + url_encode(hw) + "&how=" +
                     url_encode("Average " + num(b.avg, 1) + " FPS, 1% low " + num(b.low1, 1) + " FPS, slowest frame " + num(b.slowest, 1) + " ms\nWindow: " + b.window +
                                "\nGame canvas: " + b.canvas + "\nUpscaler: " + b.upscaler + "\n\nWhere in the game: \n\nSettings:\n");
    for (auto &c : b.cfg) {
        bool plain = !c.second.empty();
        for (size_t i = 0; i < c.second.size(); i++) if (strchr("\\/:\"@ ", c.second[i])) plain = false;
        if (!plain) continue;
        mini::string l = url_encode(c.first + "=" + c.second + "\n");
        if (u.size() + l.size() > 1950) { u += url_encode("(and more)"); break; }
        u += l;
    }
    return u;
}
}   // namespace bc
