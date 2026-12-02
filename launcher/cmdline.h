// Command-line quoting and folder paths for the launcher and the installer.
// quote() follows CommandLineToArgvW / the CRT on Windows (CreateProcessW), so a run of
// backslashes before a closing quote is doubled and an embedded quote is escaped. Without
// that, a folder such as E:\ becomes "E:\" and the closing quote is eaten, merging the
// following arguments. trim_slash() keeps a drive root (E:\) and drops other trailing slashes.
#pragma once
#include "mini.h"

namespace ut {

// One argument quoted so CommandLineToArgvW / the Visual C runtime give the same string back.
// Also safe for a POSIX sh -c double-quoted word with ordinary folder paths.
inline mini::string quote(const mini::string &x) {
    bool need = x.empty();
    for (char c : x)
        if (c == ' ' || c == '\t' || c == '"') { need = true; break; }
    if (!need)
        return x;
    mini::string o;
    o += '"';
    for (size_t i = 0; i < x.size();) {
        if (x[i] != '\\') {
            if (x[i] == '"') o += '\\';
            o += x[i++];
            continue;
        }
        size_t n = 0;
        while (i + n < x.size() && x[i + n] == '\\') n++;
        bool end = i + n == x.size(), q = i + n < x.size() && x[i + n] == '"';
        size_t reps = end || q ? n * 2 : n;
        if (q) reps++;
        for (size_t k = 0; k < reps; k++) o += '\\';
        i += n;
        if (q) {
            o += '"';
            i++;
        }
    }
    o += '"';
    return o;
}

// Drop trailing slashes, but keep a drive root (E:\ or E:/). "E:" is left as it is.
inline mini::string trim_slash(mini::string p) {
    while (p.size() > 1 && (p.back() == '/' || p.back() == '\\') && !(p.size() == 3 && p[1] == ':'))
        p.pop_back();
    return p;
}

// A Windows drive root (E:, E:\, E:/) or a Unix root.
inline bool is_drive_root(const mini::string &p) {
    mini::string q = trim_slash(p);
    if (q.empty() || q == "/" || q == "\\") return true;
    if (q.size() == 2 && q[1] == ':') return true;
    if (q.size() == 3 && q[1] == ':' && (q[2] == '\\' || q[2] == '/')) return true;
    return false;
}

}  // namespace ut
