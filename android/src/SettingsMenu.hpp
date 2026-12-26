// The settings page inside the launcher's Mod Menu: builds its schema and applies what the user changes. Host tested.
#pragma once

#include "TouchSettings.hpp"
#include "core/RadialConfig.h"
#include "core/ServerMatcher.h"

#include <string>
#include <string_view>
#include <vector>

namespace radial::android {

class SettingsMenu {
public:
    // The hint of this page's text fields: characters without width, by which LauncherState::tendFields knows them.
    static constexpr char16_t         kFieldMark[]   = u"\u2060\u200B\u2060\u200B";
    static constexpr std::string_view kFieldMarkUtf8 = "\xE2\x81\xA0\xE2\x80\x8B\xE2\x81\xA0\xE2\x80\x8B";

    enum class Result {
        Ignored,
        Value,      // a value changed; the page already shows it. Do not replace the schema: the user may be typing
        Structure,  // the page has to be rebuilt
        Reload,     // read the files again
        Reset,      // back to the defaults (the caller keeps a copy of the old file)
        UsePreset,  // the wheel switches to selected() until the server changes
        MatchPreset, // the wheel goes back to the preset that matches the server
    };

    // `server` is the current connection, used by "assign this server".
    Result apply(std::string_view key, std::string_view value, RadialConfig& cfg, TouchSettings& touch,
                 ServerIdentity const& server, ResolvedLang lang);

    std::string schema(RadialConfig const& cfg, TouchSettings const& touch, ServerIdentity const& server, ResolvedLang lang);

    // The last apply() changed something that has to be saved, rather than only what the page shows.
    bool changed() const noexcept { return mChanged; }

    int  selected() const noexcept { return mPreset; }
    // The preset the wheel is using; the page marks it.
    void setInUse(int preset) noexcept { mInUse = preset; }

    // Shows the given preset the next time the page is built.
    void select(int preset) noexcept {
        mPreset = preset;
        mSlot.clear();
        mRule = 0;
    }

    // Macro steps as text, one per line: "[delay ms] /command", "!/mod action" or chat. A line that starts with " is chat as it stands.
    static std::string            stepsToText(std::vector<MacroStep> const& steps);
    static std::vector<MacroStep> stepsFromText(std::string_view text);

private:
    void                     clamp(RadialConfig const& cfg);
    std::vector<RadialSlot>* siblings(RadialConfig& cfg); // the menu that holds the selected slot
    RadialSlot*              slot(RadialConfig& cfg);
    Result                   change(std::string_view key, std::string_view value, RadialConfig& cfg, TouchSettings& touch,
                                    ServerIdentity const& server, ResolvedLang lang);
    Result                   applySlot(std::string_view key, std::string_view value, RadialConfig& cfg, ResolvedLang lang);
    Result applyServer(std::string_view key, std::string_view value, RadialConfig& cfg, ServerIdentity const& server);

    int              mPreset = 0, mInUse = -1;
    std::vector<int> mSlot; // indexes from the preset's menu down to the selected slot
    int              mRule = 0;
    std::string      mConfirm;       // what has to be pressed again: "file.reset" or "slot.type:<type>"
    unsigned         mRevision = 0;
    bool             mChanged  = false;
};

} // namespace radial::android
