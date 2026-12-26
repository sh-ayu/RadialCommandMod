#include "WheelView.hpp"

#include "core/RadialGeometry.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace radial::android {
namespace {

constexpr float         kPi     = 3.14159265f;
constexpr std::uint32_t kPanel  = 0x0B0F14; // wheel background
constexpr std::uint32_t kHub    = 0x161C24;
constexpr std::uint32_t kWhite  = 0xF4F7FA;
constexpr std::uint32_t kMuted  = 0xAAB4BF;
constexpr std::uint32_t kAccent = 0x38BDF8;

std::uint32_t argb(std::uint32_t rgb, float alpha) noexcept {
    return static_cast<std::uint32_t>(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255.0f)) << 24 | (rgb & 0xFFFFFFu);
}

std::uint32_t mix(std::uint32_t a, std::uint32_t b, float t) noexcept {
    std::uint32_t out = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        float const x = static_cast<float>(a >> shift & 255u), y = static_cast<float>(b >> shift & 255u);
        out |= static_cast<std::uint32_t>(std::lround(x + (y - x) * t)) << shift;
    }
    return out;
}

std::uint32_t slotColor(RadialSlot const& slot) noexcept {
    if (auto const c = parseHexColor(slot.color)) return *c;
    switch (slot.type) { // as on Windows
    case ActionType::Chat: return 0x34D399;
    case ActionType::ClientCommand: return 0xF59E0B;
    case ActionType::Macro: return 0xA78BFA;
    case ActionType::Submenu: return 0x60A5FA;
    default: return kAccent;
    }
}

std::string shorten(std::string const& text, float maxWidth, float size) {
    return fitTextToWidth(text, maxWidth, 1.0f, [size](std::string_view s) { return textWidth(s) * size; });
}

class Painter {
public:
    std::vector<Primitive> out;

    void circle(float x, float y, float r, std::uint32_t color) {
        out.push_back({.kind = Primitive::Kind::Circle, .x = x, .y = y, .size = r, .color = color});
    }
    void line(float x, float y, float x2, float y2, float width, std::uint32_t color) {
        out.push_back({.kind = Primitive::Kind::Line, .x = x, .y = y, .x2 = x2, .y2 = y2, .size = width, .color = color});
    }
    void text(float x, float middle, float size, std::uint32_t color, std::string s) {
        if (s.empty()) return;
        out.push_back({.kind = Primitive::Kind::Text, .x = x, .y = middle + size * 0.36f, .size = size, .color = color, .text = std::move(s)});
    }
    void pill(float x, float y, float width, float height, std::uint32_t color) {
        out.push_back({.kind = Primitive::Kind::Rect, .x = x - width / 2, .y = y - height / 2, .x2 = width, .y2 = height, .x3 = height / 2, .color = color});
    }

    // The overlay smooths the edges of every shape, so shapes that merely touch would show hairline gaps, and
    // translucent shapes that overlap would show darker lines. Pieces of one shape therefore overlap and are opaque.
    void wedge(float cx, float cy, float r, float from, float to, std::uint32_t color) {
        int const   n    = steps(from, to, 0.05f);
        float const step = (to - from) / static_cast<float>(n);
        for (int i = 0; i < n; ++i) {
            float const a = from + step * static_cast<float>(i), b = std::min(to, a + step * 1.35f);
            out.push_back({.kind = Primitive::Kind::Triangle, .x = cx, .y = cy, .x2 = cx + std::cos(a) * r, .y2 = cy + std::sin(a) * r,
                           .x3 = cx + std::cos(b) * r, .y3 = cy + std::sin(b) * r, .color = color});
        }
    }
    void arc(float cx, float cy, float r, float width, float from, float to, std::uint32_t color) {
        if (to <= from) return;
        int const   n    = steps(from, to, 0.07f);
        float const step = (to - from) / static_cast<float>(n);
        for (int i = 0; i < n; ++i) {
            float const a = from + step * static_cast<float>(i), b = std::min(to, a + step * 1.35f);
            line(cx + std::cos(a) * r, cy + std::sin(a) * r, cx + std::cos(b) * r, cy + std::sin(b) * r, width, color);
        }
    }

private:
    static int steps(float from, float to, float size) noexcept {
        return std::clamp(static_cast<int>(std::ceil((to - from) / size)), 1, 160);
    }
};

// Half the width a line of text may have when centred at distance `mid` along `angle`, so that its corners stay
// inside the sector and the ring.
float halfWidthInSector(float mid, float angle, float halfSpan, float inner, float outer, float halfHeight) noexcept {
    float const cx = std::cos(angle) * mid, cy = std::sin(angle) * mid;
    float       w = 0;
    for (float next = 2.0f; next <= outer; next += 2.0f) {
        for (float sx : {-next, next}) {
            for (float sy : {-halfHeight, halfHeight}) {
                float const x = cx + sx, y = cy + sy, d = std::hypot(x, y);
                if (d < inner || d > outer) return w;
                float const off = std::remainder(std::atan2(y, x) - angle, 2 * kPi);
                if (halfSpan < kPi * 0.5f && std::abs(off) > halfSpan) return w;
            }
        }
        w = next;
    }
    return w;
}

// Two parts of similar width: at a space when there is one, otherwise between two CJK characters.
std::pair<std::string, std::string> splitLabel(std::string const& label) {
    float const total = textWidth(label);
    std::size_t best  = 0;
    float       off   = total;
    auto const  consider = [&](std::size_t at) {
        float const d = std::abs(textWidth(std::string_view(label).substr(0, at)) - total / 2);
        if (d < off) {
            off  = d;
            best = at;
        }
    };
    for (std::size_t i = 1; i + 1 < label.size(); ++i) {
        if (label[i] == ' ') consider(i);
    }
    if (best) return {label.substr(0, best), label.substr(best + 1)};
    if (total < 4.0f) return {label, {}};
    for (std::size_t i = 1; i < label.size(); ++i) {
        if (static_cast<unsigned char>(label[i - 1]) < 0x80 || static_cast<unsigned char>(label[i]) < 0x80) continue;
        // Not inside a character, nor in front of a small kana or a long vowel mark.
        if ((static_cast<unsigned char>(label[i]) & 0xC0) == 0x80) continue;
        static constexpr std::string_view kNoStart[] = {"ー", "ッ", "ャ", "ュ", "ョ", "ァ", "ィ", "ゥ", "ェ", "ォ", "っ", "ゃ", "ゅ", "ょ", "、", "。", "）", ")"};
        bool const bad = std::any_of(std::begin(kNoStart), std::end(kNoStart), [&](std::string_view k) { return std::string_view(label).substr(i).starts_with(k); });
        if (!bad) consider(i);
    }
    return best ? std::pair{label.substr(0, best), label.substr(best)} : std::pair{label, std::string{}};
}

void drawButton(Painter& p, Layout const& l, TouchSettings const& touch, bool pressed) {
    float const a = pressed ? std::max(0.85f, touch.buttonOpacity) : touch.buttonOpacity;
    p.circle(l.button.x, l.button.y, l.button.r, argb(pressed ? 0x1D2A36 : kPanel, a * 0.85f));
    // Six dots around an empty middle: a small wheel.
    for (int i = 0; i < 6; ++i) {
        float const angle = -kPi / 2 + static_cast<float>(i) * kPi / 3;
        p.circle(l.button.x + std::cos(angle) * l.button.r * 0.52f, l.button.y + std::sin(angle) * l.button.r * 0.52f, l.button.r * 0.13f,
                 argb(i == 0 ? kAccent : kWhite, std::min(1.0f, a + 0.25f)));
    }
}

bool isOff(RadialSlot const& slot, RadialConfig const& cfg) noexcept { return slot.type == ActionType::Chat && !cfg.allowChat; }

void drawWheel(Painter& p, RadialViewSnapshot const& s, Layout const& l, RadialConfig const& cfg, ViewState const& state, ResolvedLang lang) {
    bool const  ja    = lang == ResolvedLang::Ja;
    float const grow  = 0.86f + 0.14f * s.openProgress; // opaque pieces cannot fade, so the wheel opens by growing
    float const u     = l.unit * grow;
    float const cx = l.wheel.x, cy = l.wheel.y, outer = l.wheel.r * grow, inner = l.inner * grow;
    int const   count = static_cast<int>(s.visibleSlots.size());

    p.circle(cx, cy, outer, argb(kPanel, cfg.backgroundOpacity));
    for (int i = 0; i < count; ++i) {
        auto const  a     = geom::computeSectorAngles(i, count, 0.0f);
        auto const& slot  = s.visibleSlots[static_cast<std::size_t>(i)];
        auto const  color = isOff(slot, cfg) ? kMuted : slotColor(slot);
        bool const  hot   = i == s.hoveredIndex;
        if (hot) p.wedge(cx, cy, outer, a.startAngle, a.endAngle, argb(mix(kPanel, color, 0.42f), 1));
        float const gap   = 1.6f * u / outer;
        float const width = (hot ? 5.0f : 3.0f) * u;
        p.arc(cx, cy, outer - width / 2, width, a.startAngle + gap, a.endAngle - gap, argb(hot ? color : mix(kPanel, color, 0.7f), 1));
    }
    if (count > 1) {
        for (int i = 0; i < count; ++i) {
            float const a = geom::computeSectorAngles(i, count, 0.0f).startAngle;
            p.line(cx + std::cos(a) * inner, cy + std::sin(a) * inner, cx + std::cos(a) * outer, cy + std::sin(a) * outer, 0.8f * u, argb(kWhite, 0.16f));
        }
    }
    p.circle(cx, cy, inner, argb(kHub, 1));

    for (int i = 0; i < count; ++i) {
        auto const& slot  = s.visibleSlots[static_cast<std::size_t>(i)];
        auto const  a     = geom::computeSectorAngles(i, count, 0.0f);
        bool const  hot   = i == s.hoveredIndex;
        float const mid   = inner + (outer - 5 * u - inner) * 0.56f;
        float const half  = (a.endAngle - a.startAngle) / 2;
        float const x     = cx + std::cos(a.midAngle) * mid, y = cy + std::sin(a.midAngle) * mid;
        auto const  color = argb(kWhite, isOff(slot, cfg) ? 0.45f : hot ? 1.0f : 0.92f);
        float const full = 11.5f * cfg.fontScale * u, least = 7.5f * cfg.fontScale * u;
        // Width for `lines` lines of text of the given size.
        auto const room = [&](float size, int lines) {
            return 2 * halfWidthInSector(mid, a.midAngle, half - 1.5f * u / mid, inner + 2 * u, outer - 6 * u, size * 0.55f * static_cast<float>(lines));
        };
        // One line, or two when that keeps the text larger. Only what fits neither way is cut.
        auto const fit = [&](float width, int lines) {
            float size = full;
            while (size > least && width * size > room(size, lines)) size *= 0.95f;
            return size;
        };
        auto const [first, second] = splitLabel(slot.label);
        float const wide = std::max(textWidth(first), textWidth(second));
        float const one = fit(textWidth(slot.label), 1), two = second.empty() ? 0.0f : fit(wide, 2);
        bool const  oneFits = textWidth(slot.label) * one <= room(one, 1);
        if (second.empty() || (oneFits && one >= two * 0.95f)) {
            p.text(x, y, one, color, shorten(slot.label, std::max(room(one, 1), one * 2), one));
        } else {
            float const w = std::max(room(two, 2), two * 2);
            p.text(x, y - two * 0.56f, two, color, shorten(first, w, two));
            p.text(x, y + two * 0.56f, two, color, shorten(second, w, two));
        }
        if (slot.type == ActionType::Submenu) { // an arrow towards the rim
            float const c = std::cos(a.midAngle), d = std::sin(a.midAngle), tip = outer - 5.0f * u, w = 3.0f * u;
            float const tx = cx + c * tip, ty = cy + d * tip, bx = cx + c * (tip - w * 0.8f), by = cy + d * (tip - w * 0.8f);
            p.line(bx - d * w, by + c * w, tx + d * 0.6f * u, ty - c * 0.6f * u, 1.2f * u, color);
            p.line(bx + d * w, by - c * w, tx - d * 0.6f * u, ty + c * 0.6f * u, 1.2f * u, color);
        }
    }

    // The hub says what letting go or tapping there does.
    int const  hovered = s.hoveredIndex;
    float const hubSize = 9.5f * u;
    if (hovered >= 0 && hovered < count) {
        auto const& slot   = s.visibleSlots[static_cast<std::size_t>(hovered)];
        std::string detail = isOff(slot, cfg) ? (ja ? "チャットはオフ" : "Chat is off")
                           : slot.type == ActionType::Submenu ? (ja ? "開く" : "Open")
                           : slot.type == ActionType::Macro  ? (ja ? "連続実行" : "Macro")
                                                             : slot.value;
        p.text(cx, cy, hubSize * 0.95f, argb(kWhite, 0.95f), shorten(detail, inner * 1.75f, hubSize * 0.95f));
        if (slot.type == ActionType::Submenu && s.submenuHoverRatio > 0) {
            p.arc(cx, cy, inner - 1.5f * u, 2.5f * u, -kPi / 2, -kPi / 2 + 2 * kPi * s.submenuHoverRatio, argb(slotColor(slot), 1));
        }
    } else {
        bool const back = s.inSubmenu && state.latched;
        p.text(cx, cy, hubSize, argb(kMuted, 1), back ? (ja ? "戻る" : "Back") : state.latched ? (ja ? "閉じる" : "Close") : (ja ? "中止" : "Cancel"));
    }
    if (state.holding && hovered >= 0) {
        float const d = std::hypot(s.pointerX, s.pointerY);
        if (d > 0.1f) p.circle(cx + s.pointerX / d * inner, cy + s.pointerY / d * inner, 3.0f * u, argb(kWhite, 1));
    }

    float const nameSize = 10.5f * l.unit;
    auto const  name     = shorten(s.breadcrumb.empty() ? s.presetName : s.breadcrumb, 112 * l.unit, nameSize);
    p.pill(cx, l.captionY, 124 * l.unit, 19 * l.unit, argb(kPanel, std::max(0.6f, cfg.backgroundOpacity)));
    p.text(cx, l.captionY, nameSize, argb(kWhite, 0.95f), name);
    if (state.latched && s.presetCount > 1) {
        for (auto const& [c, dir] : {std::pair{l.previous, -1.0f}, std::pair{l.next, 1.0f}}) {
            p.circle(c.x, c.y, c.r, argb(kPanel, std::max(0.6f, cfg.backgroundOpacity)));
            float const h = c.r * 0.42f;
            p.line(c.x - dir * h * 0.5f, c.y - h, c.x + dir * h * 0.56f, c.y + h * 0.08f, 1.8f * l.unit, argb(kWhite, 1));
            p.line(c.x + dir * h * 0.56f, c.y - h * 0.08f, c.x - dir * h * 0.5f, c.y + h, 1.8f * l.unit, argb(kWhite, 1));
        }
    }
}

} // namespace

float textWidth(std::string_view text) noexcept {
    float w = 0;
    for (std::size_t i = 0; i < text.size();) {
        auto const c = static_cast<unsigned char>(text[i]);
        if (c < 0x80) {
            w += c == ' ' || c == 'i' || c == 'l' || c == 'I' || c == '.' || c == ',' || c == '!' || c == ':' || c == '\'' ? 0.28f
               : c == 'm' || c == 'w' || c == 'M' || c == 'W'                                                             ? 0.86f
               : c >= 'A' && c <= 'Z'                                                                                     ? 0.66f
                                                                                                                          : 0.56f;
            ++i;
            continue;
        }
        std::size_t const n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
        w += n == 2 ? 0.6f : 1.0f;
        i += n;
    }
    return w;
}

std::vector<Primitive> buildView(RadialViewSnapshot const& s, Layout const& l, RadialConfig const& cfg, TouchSettings const& touch,
                                 ViewState const& state, ResolvedLang lang) {
    Painter p;
    if (!l.valid()) return {};
    if (state.showButton) drawButton(p, l, touch, state.buttonPressed || s.open);
    if (s.open) drawWheel(p, s, l, cfg, state, lang);
    if (s.toast) {
        float const base = std::min(l.width, l.height) / 270.0f, size = 11 * base;
        auto const  text = shorten(s.toast->text, l.width * 0.6f, size);
        float const y    = s.open ? 13 * base : l.height * 0.2f;
        p.pill(l.width / 2, y, textWidth(text) * size + 22 * base, 20 * base, argb(kPanel, 0.82f * s.toast->alpha));
        p.text(l.width / 2, y, size, argb(kWhite, s.toast->alpha), text);
    }
    return std::move(p.out);
}

} // namespace radial::android
