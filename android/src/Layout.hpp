// Where the button and the wheel are, in overlay pixels. Shared by drawing and touch, so they cannot disagree.
#pragma once

#include "TouchSettings.hpp"
#include "core/RadialConfig.h"

#include <algorithm>
#include <cmath>

namespace radial::android {

struct Circle {
    float x = 0, y = 0, r = 0;
    bool  contains(float px, float py, float margin = 0) const noexcept { return std::hypot(px - x, py - y) <= r + margin; }
};

struct Layout {
    float  width = 0, height = 0;
    float  unit  = 1; // pixels per wheel unit (the config's "GUI pixels")
    Circle button;
    Circle wheel;     // outer edge
    float  inner = 0; // hub radius
    Circle previous, next; // preset arrows, shown while the wheel stays open
    float  captionY = 0;   // centre line of the preset name

    bool valid() const noexcept { return width >= 100 && height >= 100; }
};

inline Layout computeLayout(float width, float height, RadialConfig const& cfg, TouchSettings const& touch) noexcept {
    Layout l;
    if (!std::isfinite(width) || !std::isfinite(height)) return l;
    l.width  = width;
    l.height = height;
    if (!l.valid()) return l;
    float const base = std::min(width, height) / 270.0f;

    l.button.r = touch.buttonSize * base;
    l.button.x = std::clamp(touch.buttonX * width, l.button.r, width - l.button.r);
    l.button.y = std::clamp(touch.buttonY * height, l.button.r, height - l.button.r);

    // The wheel, its caption line (30 units) and a small border must fit whatever the sizes are set to.
    constexpr float kCaption = 30.0f, kBorder = 6.0f;
    float const     need = 2.0f * cfg.outerRadius + kCaption + 2.0f * kBorder;
    l.unit               = std::min(base * touch.wheelScale, std::min(height / need, width / (2.0f * cfg.outerRadius + 2.0f * kBorder)));
    l.wheel              = {width * 0.5f, (height - kCaption * l.unit) * 0.5f, cfg.outerRadius * l.unit};
    l.inner              = cfg.innerRadius * l.unit;
    l.captionY           = l.wheel.y + l.wheel.r + 17.0f * l.unit;
    float const arrow    = 13.0f * l.unit;
    l.previous           = {l.wheel.x - 76.0f * l.unit, l.captionY, arrow};
    l.next               = {l.wheel.x + 76.0f * l.unit, l.captionY, arrow};
    return l;
}

} // namespace radial::android
