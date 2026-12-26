// Everything RadialCommandMod asks of the game: who and where we are, and sending chat and commands.
// All calls belong to the client thread (inside ClientInstance::update).
#pragma once

#include "core/ServerMatcher.h"

#include <atomic>
#include <optional>
#include <string>
#include <string_view>

namespace radial::android {

using UpdateFn  = bool (*)(void* client, bool, bool);
using HudTickFn = std::size_t (*)(void* controller);

class GameLink {
public:
    // After resolveAll(): checks the layouts everything below depends on. False: do not hook.
    bool init();
    // ClientInstance::update is replaced in the vtable, as BedrockTools does.
    bool install(UpdateFn detour);
    void uninstall(UpdateFn detour);
    bool installed() const noexcept { return mSlot != nullptr; }
    bool callOriginal(void* client, bool a, bool b) const { return mOriginal.load(std::memory_order_acquire)(client, a, b); }

    static void*   localPlayer(void* client);
    ServerIdentity identity(void* client, void* player) const;
    // Player name and block position. The rest of the context comes from the identity.
    static void fillPlayer(void* player, PlaceholderContext& out);

    // The HUD's controller, once per tick: chat and commands go through its screen model.
    bool        hookHud(HudTickFn detour);
    std::size_t callHudOriginal(void* controller) const { return mHudOriginal(controller); }
    // Only inside the HUD's tick. Commands start with '/'.
    static bool submit(void* controller, void* client, std::string const& line, bool command);

private:
    bool swap(UpdateFn expected, UpdateFn replacement) const;

    UpdateFn* mSlot             = nullptr;
    std::atomic<UpdateFn> mOriginal{nullptr}; // read by a detour that may still be running while the mod restarts
    HudTickFn mHudOriginal      = nullptr;
    bool      mHudHooked        = false;
    bool      mConnectionLayout = false;
};

} // namespace radial::android
