// Turns the controller's snapshot into drawing primitives for the launcher's overlay. Host tested.
#pragma once

#include "Layout.hpp"
#include "core/RadialController.h"

#include <cstdint>
#include <string>
#include <vector>

namespace radial::android {

struct Primitive {
    enum class Kind : std::uint8_t { Text, Rect, Circle, Triangle, Line };
    Kind          kind;
    float         x = 0, y = 0;   // Text: centre x, baseline. Rect: top left. Circle: centre
    float         x2 = 0, y2 = 0; // Rect: size. Triangle: 2nd point. Line: end
    float         x3 = 0, y3 = 0; // Rect: corner radius in x3. Triangle: 3rd point
    float         size  = 0;      // Text: size. Circle: radius. Line: width
    std::uint32_t color = 0;      // ARGB
    std::string   text  = {};

    bool operator==(Primitive const&) const = default;
};

struct ViewState {
    bool showButton    = true;
    bool buttonPressed = false;
    bool latched       = false; // opened with a tap: show the preset arrows and what the hub does
    bool holding       = false; // show where the pointer is
};

std::vector<Primitive> buildView(RadialViewSnapshot const& snapshot, Layout const& layout, RadialConfig const& cfg,
                                 TouchSettings const& touch, ViewState const& state, ResolvedLang lang);

// Width of `text` in Android's default typeface at size 1; close enough to fit labels.
float textWidth(std::string_view text) noexcept;

} // namespace radial::android
