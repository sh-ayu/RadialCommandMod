#include "TouchSettings.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>

namespace radial::android {
namespace {
float clean(float v, float fallback, float lo, float hi) noexcept {
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}
} // namespace

void TouchSettings::sanitize() noexcept {
    TouchSettings const d;
    buttonX       = clean(buttonX, d.buttonX, 0.0f, 1.0f);
    buttonY       = clean(buttonY, d.buttonY, 0.0f, 1.0f);
    buttonSize    = clean(buttonSize, d.buttonSize, 12.0f, 40.0f);
    buttonOpacity = clean(buttonOpacity, d.buttonOpacity, 0.1f, 1.0f);
    wheelScale    = clean(wheelScale, d.wheelScale, 0.6f, 1.6f);
}

bool loadTouchSettings(std::filesystem::path const& path, TouchSettings& out) {
    TouchSettings s;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    auto const json = nlohmann::json::parse(in, nullptr, false);
    if (!json.is_object()) return false;
    auto const read = [&](char const* key, float& value) {
        if (auto const it = json.find(key); it != json.end() && it->is_number()) value = it->get<float>();
    };
    read("buttonX", s.buttonX);
    read("buttonY", s.buttonY);
    read("buttonSize", s.buttonSize);
    read("buttonOpacity", s.buttonOpacity);
    read("wheelScale", s.wheelScale);
    s.sanitize();
    out = s;
    return true;
}

bool saveTouchSettings(std::filesystem::path const& path, TouchSettings const& s) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    nlohmann::ordered_json const json{
        {"buttonX", s.buttonX},
        {"buttonY", s.buttonY},
        {"buttonSize", s.buttonSize},
        {"buttonOpacity", s.buttonOpacity},
        {"wheelScale", s.wheelScale},
    };
    auto tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << json.dump(2) << '\n';
        if (!out.flush()) return false;
    }
    std::filesystem::rename(tmp, path, ec);
    return !ec;
}

} // namespace radial::android
