// Ultra Instinct Tears launcher: drawing helpers on top of a Dear ImGui draw list (palette, text, glyphs, controls).
#pragma once
#include "imgui.h"
#include "mini.h"

namespace ut {

namespace pal {   // [UIT 0597] night blue with the map's lines; teal is the glow of "on" and "ok", gold is Play and what has the focus
constexpr ImU32 bg       = IM_COL32(6, 20, 27, 255);
constexpr ImU32 bar      = IM_COL32(8, 29, 39, 255);      // the top and bottom bars
constexpr ImU32 panel    = IM_COL32(9, 34, 45, 255);
constexpr ImU32 raised   = IM_COL32(15, 50, 64, 255);
constexpr ImU32 focus    = IM_COL32(20, 73, 90, 255);
constexpr ImU32 line     = IM_COL32(29, 77, 93, 255);
constexpr ImU32 text     = IM_COL32(240, 249, 250, 255);
constexpr ImU32 body     = IM_COL32(211, 229, 232, 255);
constexpr ImU32 dim      = IM_COL32(169, 198, 204, 255);
constexpr ImU32 faint    = IM_COL32(124, 160, 168, 255);
constexpr ImU32 teal     = IM_COL32(107, 230, 244, 255);
constexpr ImU32 tealSoft = IM_COL32(107, 230, 244, 38);
constexpr ImU32 gold     = IM_COL32(244, 207, 98, 255);
constexpr ImU32 goldSoft = IM_COL32(244, 207, 98, 38);
constexpr ImU32 ink      = IM_COL32(20, 24, 14, 255);     // text on gold and teal
constexpr ImU32 ring     = gold;                          // around what has the focus
}  // namespace pal

ImU32 alpha(ImU32 c, float a);
ImU32 mix(ImU32 a, ImU32 b, float t);

struct Draw {
    ImDrawList *dl = nullptr;
    ImFont *reg = nullptr, *semi = nullptr;
    float s = 1;                                  // layout scale: design units -> pixels

    float px(float v) const { return v * s; }
    float fs(float v) const { return (float)(int)(v * s + 0.5f); }     // font size in whole pixels
    ImVec2 measure(ImFont *f, float size, const mini::string &t, float wrap = 0) const;
    // Draws text; returns its height. wrap > 0 wraps at that width.
    float text(ImFont *f, float size, ImVec2 p, ImU32 c, const mini::string &t, float wrap = 0) const;
    void text_fit(ImFont *f, float size, ImVec2 p, ImU32 c, const mini::string &t, float maxw, bool keep_end = false) const;
    void text_spaced(ImFont *f, float size, ImVec2 p, ImU32 c, const mini::string &t, float spacing) const;
    float spaced_width(ImFont *f, float size, const mini::string &t, float spacing) const;
    float corner(float r) const { return r > px(6) ? px(6) : r; }
    void rect(ImVec2 a, ImVec2 b, ImU32 c, float r = 0) const { dl->AddRectFilled(a, b, c, corner(r)); }
    void outline(ImVec2 a, ImVec2 b, ImU32 c, float r = 0, float t = 1) const { dl->AddRect(a, b, c, corner(r), 0, t); }
    void ring(ImVec2 a, ImVec2 b, float r = 6) const;                                // the focus: a gold line with a soft glow
    void toggle(ImVec2 a, ImVec2 b, float k, float fade = 1) const;                  // an on / off switch, k 0 .. 1 while it moves
    void check(ImVec2 c, float size, ImU32 col) const;
    void cross(ImVec2 c, float size, ImU32 col) const;
    void chevron(ImVec2 c, float size, ImU32 col, int dir) const;      // 0 right, 1 down, 2 left, 3 up
    void reset_icon(ImVec2 c, float r, ImU32 col) const;
};

}  // namespace ut
