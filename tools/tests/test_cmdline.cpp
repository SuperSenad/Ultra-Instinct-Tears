// tools/tests/test_cmdline.cpp: CommandLineToArgvW quoting and folder path trimming (launcher/cmdline.h).
//   clang++ -std=c++17 -fno-exceptions -fno-rtti -nostdinc++ -nostdlib++ -Ilauncher tools/tests/test_cmdline.cpp -o /tmp/test_cmdline && /tmp/test_cmdline
#include "cmdline.h"

#include <stdio.h>
#include <string.h>

using ut::quote;
using ut::trim_slash;
using ut::is_drive_root;

static int fails, checks;

#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#define EQ(got, want) do { \
    checks++; \
    if ((got) != (want)) { \
        fails++; \
        printf("FAIL %s:%d: got [%s] want [%s]\n", __FILE__, __LINE__, (got).c_str(), (want)); \
    } \
} while (0)

// A compact CommandLineToArgvW (one argument, after a leading space or at the start).
static mini::string parse_one(const mini::string &cmd) {
    mini::string a;
    bool in = false;
    size_t i = 0;
    while (i < cmd.size() && (cmd[i] == ' ' || cmd[i] == '\t')) i++;
    for (; i < cmd.size(); i++) {
        if (!in && (cmd[i] == ' ' || cmd[i] == '\t')) break;
        if (cmd[i] == '\\') {
            size_t n = 0;
            while (i + n < cmd.size() && cmd[i + n] == '\\') n++;
            i += n;
            bool q = i < cmd.size() && cmd[i] == '"';
            if (q) {
                for (size_t k = 0; k < n / 2; k++) a += '\\';
                if (n % 2) a += '"';
                else in = !in;
                continue;
            }
            for (size_t k = 0; k < n; k++) a += '\\';
            i--;
            continue;
        }
        if (cmd[i] == '"') { in = !in; continue; }
        a += cmd[i];
    }
    return a;
}

static void roundtrip(const char *in) {
    mini::string q = quote(in);
    mini::string back = parse_one(q);
    checks++;
    if (back != in) {
        fails++;
        printf("FAIL roundtrip [%s] quoted [%s] parsed [%s]\n", in, q.c_str(), back.c_str());
    }
}

int main() {
    // Drive root: E:\ must stay E:\, and quoting must not swallow the closing quote.
    EQ(trim_slash("E:\\"), "E:\\");
    EQ(trim_slash("E:/"), "E:/");
    EQ(trim_slash("E:"), "E:");
    EQ(trim_slash("e:\\"), "e:\\");
    CHECK(is_drive_root("E:\\"));
    CHECK(is_drive_root("E:/"));
    CHECK(is_drive_root("E:"));
    CHECK(is_drive_root("C:\\"));
    CHECK(is_drive_root("/"));
    CHECK(!is_drive_root("E:\\Temp"));
    CHECK(!is_drive_root("E:\\Temp\\"));

    // The bug: "E:\" is parsed as E:" and eats the next argument. quote() must not produce that.
    {
        mini::string q = quote("E:\\");
        CHECK(q != "\"E:\\\"");   // that form is the bug
        EQ(parse_one(q + " --progress file.json"), "E:\\");
        // The next argument must stay separate (a merged command would put --progress into this arg).
        mini::string rest = q + " --progress file.json";
        CHECK(parse_one(rest) == "E:\\");
        CHECK(strstr(parse_one("x " + rest + " y").c_str(), "--progress") == nullptr);
        roundtrip("E:\\");
    }

    // Other folders drop trailing slashes.
    EQ(trim_slash("C:\\Games\\UltraInstinctTears\\"), "C:\\Games\\UltraInstinctTears");
    EQ(trim_slash("C:/Games/UltraInstinctTears/"), "C:/Games/UltraInstinctTears");
    EQ(trim_slash("/home/user/game/"), "/home/user/game");
    EQ(trim_slash("C:\\Games\\\\"), "C:\\Games");

    // Spaces: the path is quoted, a trailing slash is not left to escape the quote.
    EQ(trim_slash("C:\\My Games\\"), "C:\\My Games");
    {
        mini::string q = quote("C:\\My Games");
        CHECK(q.size() >= 2 && q[0] == '"' && q.back() == '"');
        EQ(parse_one(q), "C:\\My Games");
        roundtrip("C:\\My Games");
        roundtrip("C:\\My Games\\");  // as a raw argument (before trim): still round-trips
    }

    // UNC paths: trailing slash dropped, the server share is kept, quoting does not merge args.
    EQ(trim_slash("\\\\server\\share\\game\\"), "\\\\server\\share\\game");
    EQ(trim_slash("//server/share/game/"), "//server/share/game");
    CHECK(!is_drive_root("\\\\server\\share"));
    roundtrip("\\\\server\\share\\game");
    roundtrip("\\\\server\\share\\My Games");
    {
        mini::string q = quote("\\\\server\\share\\My Games");
        EQ(parse_one(q + " --dump x"), "\\\\server\\share\\My Games");
    }

    // Embedded quotes and runs of backslashes (the CommandLineToArgvW rules).
    roundtrip("");
    roundtrip("simple");
    roundtrip("two words");
    roundtrip("say \"hello\"");
    roundtrip("ends\\");
    roundtrip("ends\\\\");
    roundtrip("pre\\\"post");
    roundtrip("\\\\");
    roundtrip("a\\\\b");
    roundtrip("tab\tsep");

    // Unquoted when no space or quote is needed (E:\ is this case; still a single argument).
    EQ(quote("C:\\Games\\UIT"), "C:\\Games\\UIT");
    EQ(quote("E:\\"), "E:\\");

    if (fails) {
        printf("%d of %d checks failed\n", fails, checks);
        return 1;
    }
    printf("ok: %d checks, CommandLineToArgvW quoting and folder paths\n", checks);
    return 0;
}
