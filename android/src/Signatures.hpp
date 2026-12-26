// Signature scanning for libminecraftpe.so (Minecraft Bedrock 1.26.71.1, arm64-v8a).
// The scanner and the ClientInstance and Level patterns are adapted from BedrockTools (MIT, Copyright (c) 2026
// RadiantByte, https://github.com/QYCottage/BedrockTools). See THIRD_PARTY_NOTICES.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace radial::android {

enum class SignatureId : std::uint16_t {
    ClientInstanceVtableAddress, // adrp + add of ClientInstance's vtable
    ClientInstanceUpdate,        // these verify the vtable's layout
    ClientInstanceGetLocalPlayer,
    ClientInstanceGetMinecraftGame,
    ClientInstanceGetGuiScale,
    HudScreenControllerTick,    // hooked: the moment the HUD's screen model may be used
    ScreenModelSendChatMessage, // ClientInstanceScreenModel: what the chat screen calls for a message ...
    ScreenModelExecuteCommand,  // ... and for a line that starts with '/'
    LevelGetRuntimeActorList, // verifies Level's vtable; only the world name needs it
    Count
};

inline constexpr std::size_t SignatureCount = static_cast<std::size_t>(SignatureId::Count);

// Scans for every signature; true when all of them resolved to exactly one address.
bool resolveAll(std::string_view libraryName = "libminecraftpe.so");
// 0 when the signature was not found or matched more than once.
std::uintptr_t   resolve(SignatureId id) noexcept;
std::string_view signatureName(SignatureId id) noexcept;
bool             signatureRequired(SignatureId id) noexcept;

} // namespace radial::android
