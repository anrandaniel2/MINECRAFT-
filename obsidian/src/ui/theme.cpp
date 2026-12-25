#include <obsidian/ui/theme.hpp>
#include <obsidian/bridge/contract.hpp>
#include <obsidian/version.hpp>
#include <algorithm>
#include <cmath>

namespace obsidian::ui {
namespace {
constexpr float edge = .2f, depth = .4f;
void frame(Scene& s, Rect r, float e, Color c) {
    rect(s, {r.x, r.y, r.w, e}, c);
    rect(s, {r.x, r.y + r.h - e, r.w, e}, c);
    rect(s, {r.x, r.y, e, r.h}, c);
    rect(s, {r.x + r.w - e, r.y, e, r.h}, c);
}
void panel(Scene& s, Rect r, float rem) {
    rect(s, r, from_rgba(0x313233c8));
    frame(s, r, rem * edge, from_rgba(0x1e1e1fa0));
}
void nine(Scene& s, Rect r, int texture, float rem) {
    const float e = rem * .4f;
    const float bottom = rem * .8f;
    const float u = 2.f / 5.f;
    const float v1 = 2.f / 7.f, v2 = 3.f / 7.f;
    const float xs[] = {r.x, r.x + e, r.x + r.w - e, r.x + r.w};
    const float ys[] = {r.y, r.y + e, r.y + r.h - bottom, r.y + r.h};
    const float us[] = {0, u, 1 - u, 1};
    const float vs[] = {0, v1, v2, 1};
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x)
            rect(s, {xs[x], ys[y], xs[x + 1] - xs[x], ys[y + 1] - ys[y]}, kPaper, texture,
                 {us[x], vs[y], us[x + 1], vs[y + 1]});
}
void variant(Scene& s, Rect r, std::string_view title, std::string_view action, int type,
             bool hover, float rem) {
    const bool primary = type == 0, secondary = type == 1, destructive = type == 3;
    const int texture = primary ? 2 : secondary ? 3 : destructive ? 5 : 4;
    nine(s, r, texture, rem);
    if (hover) {
        rect(s, r, from_rgba(primary ? 0x00000020 : 0xffffff20));
    }
    const float size = rem * (primary ? 2.f : 1.6f);
    const auto color = secondary ? from_rgba(0x1e1e1fff) : kPaper;
    text(s, title, r.x + r.w * .5f, r.y + (r.h - rem * depth) * .5f - size * .5f, size, color, 1,
         primary ? 1 : 0, primary);
    s.hits.push_back({r, std::string(action)});
}
void label(Scene& s, std::string_view value, float x, float y, float width, float size, Color color,
           int align = 0, int font = 0) {
    text(s, value, align == 1 ? x + width * .5f : x, y, size, color, align, font);
}
} // namespace
void rect(Scene& s, Rect r, Color c, int t, std::array<float, 4> uv) {
    if (r.w > 0 && r.h > 0)
        s.rects.push_back({r, c, t, uv});
}
void text(Scene& s, std::string_view value, float x, float y, float size, Color c, int align,
          int font, bool shadow) {
    s.texts.push_back({std::string(value), x, y, size, c, align, font, shadow});
}
void button(Scene& s, Rect r, std::string_view title, std::string_view action, bool primary,
            bool hover) {
    variant(s, r, title, action, primary ? 0 : 1, hover, 10.f);
}
float gui_rem(float w, float h) {
    const int scale = std::clamp(int(std::min(w / 376.f, h / 250.f)), 1, 8);
    return scale * 5.f;
}
Scene home(float w, float h, std::string_view gamertag, bool offline, float rem, bool replays,
           bool event, bool update) {
    if (rem <= 0)
        rem = gui_rem(w, h);
    Scene s;
    rect(s, {0, 0, w, h}, kPaper, 0);
    rect(s, {0, 0, w, h}, from_rgba(0x00000060));
    const float margin = std::min({rem * 3.2f, w * .04f, h * .035f});
    const float available_width = w - margin * 2;
    float width = std::min(rem * 86.f, available_width);
    const bool compact = width < rem * 68.f || h < rem * 44.f || w < h * .85f;
    const float column = compact ? 44.f : 86.f;
    width = std::min(rem * column, available_width);
    const bool compact_footer = width < rem * 60.f;
    const float footer = compact_footer ? 10.8f : 4.8f, version = compact_footer ? 4.f : 2.8f;
    const float header = update ? rem * 5.f : 0.f;
    const float available_height = h - margin * 2 - header;
    const float logo_ratio = 418.f / 82.f;
    float logo_w = std::min(rem * 56.f, width * .78f);
    float logo_h = logo_w / logo_ratio;
    float outside = logo_h + rem * (3.2f + footer + version);
    const float group = 2.4f + .8f + 2.f + 1.6f + 6.4f + 1.2f + (compact ? 3 : 2) * 4.8f +
                        ((compact ? 3 : 2) - 1) * .8f;
    const float action_width = width * (compact ? 1.f : .59f);
    const float pad = std::min(rem * (compact ? 2.f : 2.4f), action_width * .08f);
    const float event_height = event ? 5.2f : 0.f;
    float minimum = rem * (group + event_height) + pad * 2;
    float scale = 1.f;
    if (minimum + outside > available_height) {
        const float required = 56.f / logo_ratio + 3.2f + footer + version + group + event_height +
                               (compact ? 2.f : 2.4f) * 2;
        scale = std::min(1.f, available_height / (rem * required));
    }
    rem *= scale;
    width = std::min(rem * column, available_width);
    logo_w = std::min(rem * 56.f, width * .78f);
    logo_h = logo_w / logo_ratio;
    outside = logo_h + rem * (3.2f + footer + version);
    const float action_width_scaled = width * (compact ? 1.f : .59f);
    const float padding = std::min(rem * (compact ? 2.f : 2.4f), action_width_scaled * .08f);
    minimum = rem * (group + event_height) + padding * 2;
    const float panel_h = std::max(minimum, std::min(rem * 34.4f, available_height - outside));
    const float gap = rem * 1.6f;
    const float left = (w - width) * .5f;
    const float group_top = (h - header - panel_h - outside) * .5f + header;
    const float logo_left = (w - logo_w) * .5f;
    rect(s, {logo_left, group_top, logo_w, logo_h}, kPaper, 1);
    const float top = group_top + logo_h + gap;
    const float bottom = top + panel_h;
    const float action_right = compact ? left + width : left + width * .59f;
    panel(s, {left, top, action_right - left, panel_h}, rem);
    const float x = left + padding, right = action_right - padding;
    float y = top + padding + rem * event_height;
    if (event) {
        const Rect b{x, y - rem * 5.2f, right - x, rem * 4.f};
        rect(s, b, from_rgba(0x313233ff));
        label(s, "Live event", b.x, b.y + rem * .8f, b.w, rem * 1.4f, from_rgba(0xd0d1d4ff), 1);
        s.hits.push_back({b, "event"});
    }
    label(s, "LET'S PLAY", x, y, right - x, rem * 2.f, kPaper, 0, 1);
    y += rem * 3.2f;
    label(s, "Your worlds, friends and favorite servers.", x, y, right - x, rem * 1.4f,
          from_rgba(0xd0d1d4ff));
    y += rem * 3.6f;
    variant(s, {x, y, right - x, rem * 6.4f}, "Play", "play", 0, false, rem);
    y += rem * 7.6f;
    const float row = rem * 4.8f, step = rem * 5.6f, mid = (x + right) * .5f, row_gap = rem * 1.2f;
    variant(s, {x, y, mid - row_gap * .5f - x, row}, "Servers", "servers", 1, false, rem);
    variant(s, {mid + row_gap * .5f, y, right - mid - row_gap * .5f, row}, "Settings", "settings",
            1, false, rem);
    y += step;
    const float realms_right = replays ? mid - row_gap * .5f : right;
    variant(s, {x, y, realms_right - x, row}, "Realms", "realms", 1, false, rem);
    if (replays)
        variant(s, {mid + row_gap * .5f, y, right - mid - row_gap * .5f, row}, "Replays", "replays",
                1, false, rem);
    y += step;
    if (compact)
        variant(s, {x, y, right - x, row}, "Dressing Room", "dressing_room", 2, false, rem);
    if (!compact) {
        const Rect cb{action_right + gap, top, left + width - action_right - gap, panel_h};
        panel(s, cb, rem);
        const float pad = rem * 2.4f, cx = cb.x + pad, cr = cb.x + cb.w - pad;
        label(s, "YOUR CHARACTER", cx, cb.y + pad, cr - cx, rem * 2.f, kPaper, 0, 1);
        label(s, gamertag.empty() ? "Player" : gamertag, cx, cb.y + pad + rem * 3.2f, cr - cx,
              rem * 1.4f, from_rgba(0xd0d1d4ff));
        const float footer_y = bottom - pad - rem * 4.8f;
        variant(s, {cx, footer_y, cr - cx, rem * 4.8f}, "Dressing Room", "dressing_room", 1, false,
                rem);
        label(s, "Drag to rotate", cx, footer_y - rem * 3.6f, cr - cx, rem * 1.4f,
              from_rgba(0xd0d1d4ff), 1);
    }
    const float fy = bottom + gap;
    const float footer_gap = rem * 1.2f;
    const float fw = std::min(rem * 58.f + footer_gap * 3, width);
    const float fx = (w - fw) * .5f;
    const float lengths[] = {20.f, 14.f, 16.f, 8.f};
    for (int i = 0; i < 4; ++i) {
        Rect b;
        if (compact_footer) {
            const float cell = (width - footer_gap) * .5f;
            b = {left + (cell + footer_gap) * (i % 2), fy + (rem * 4.8f + footer_gap) * (i / 2),
                 cell, rem * 4.8f};
        } else {
            const float base = (fw - footer_gap * 3) * lengths[i] / 58.f;
            float start = fx;
            for (int j = 0; j < i; ++j)
                start += (fw - footer_gap * 3) * lengths[j] / 58.f + footer_gap;
            b = {start, fy, base, rem * 4.8f};
        }
        const char* labels[] = {offline ? "Sign in" : "Account", "Friends", "Inbox", "Quit"};
        const char* actions[] = {offline ? "sign_in" : "account", "friends", "inbox", "quit"};
        variant(s, b, labels[i], actions[i], i == 3 ? 3 : 2, false, rem);
    }
    const float vy = fy + rem * footer + rem * .6f;
    const auto protocol = std::to_string(bridge::contract::WIRE_PROTOCOL);
    const auto product = std::string(kProductName) + " " + std::string(kCinnabarVersion);
    if (compact_footer) {
        label(s, product, left, vy, width, rem * 1.1f, from_rgba(0xb1b2b5ff), 1);
        label(s,
              (std::string("Minecraft ") + std::string(bridge::contract::GAME_VERSION) +
               " / Protocol " + protocol)
                  .c_str(),
              left, vy + rem * 1.6f, width, rem * 1.1f, from_rgba(0xb1b2b5ff), 1);
    } else {
        label(s,
              (product + "  /  Minecraft " + std::string(bridge::contract::GAME_VERSION) +
               " / Protocol " + protocol)
                  .c_str(),
              left, vy, width, rem * 1.1f, from_rgba(0xb1b2b5ff), 1);
    }
    if (update) {
        rect(s, {0, 0, w, header}, from_rgba(0x313233ff));
        label(s, "Update available", 0, 0, w, rem * 1.6f, kPaper, 1);
    }
    return s;
}
Scene loading(float w, float h, float progress, std::string_view message) {
    Scene s;
    rect(s, {0, 0, w, h}, from_rgba(0x00000080));
    const float rem = 10.f, pw = std::min(480.f, w - 64.f), x = (w - pw) * .5f, y = h * .5f - 52.f;
    panel(s, {x, y, pw, 104}, rem);
    label(s, message, x + 20, y + 20, pw - 40, 18, kPaper);
    rect(s, {x + 20, y + 54, pw - 40, 8}, from_rgba(0x48494aff));
    rect(s, {x + 20, y + 54, (pw - 40) * std::clamp(progress, 0.f, 1.f), 8}, kGreen);
    variant(s, {w * .5f - 80, y + 120, 160, 40}, "Cancel", "cancel", 2, false, rem);
    return s;
}
std::string hit(const Scene& s, float x, float y) {
    for (auto it = s.hits.rbegin(); it != s.hits.rend(); ++it)
        if (it->rect.contains(x, y))
            return it->action;
    return {};
}
} // namespace obsidian::ui
