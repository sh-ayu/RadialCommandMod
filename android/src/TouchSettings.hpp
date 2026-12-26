// Settings that only exist on phones. Kept apart from config.json so that file can be shared with the Windows mod.
#pragma once

#include <filesystem>

namespace radial::android {

struct TouchSettings {
    float buttonX       = 0.93f; // centre, as a fraction of the screen
    float buttonY       = 0.36f;
    float buttonSize    = 20.0f; // radius; 270 units are the height of the screen
    float buttonOpacity = 0.55f;
    float wheelScale    = 1.0f;

    void sanitize() noexcept;
    bool operator==(TouchSettings const&) const = default;
};

// False, leaving `s` alone, when there is no readable file.
bool          loadTouchSettings(std::filesystem::path const& path, TouchSettings& s);
bool          saveTouchSettings(std::filesystem::path const& path, TouchSettings const& s);

} // namespace radial::android
