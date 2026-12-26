// Offsets for Minecraft Bedrock 1.26.71.1 arm64-v8a. The player layout follows BedrockTools (MIT, Copyright (c) 2026
// RadiantByte); all of them were checked in libminecraftpe.so. See NOTES.md.
#include "GameLink.hpp"

#include "GameMemory.hpp"
#include "Log.hpp"
#include "Signatures.hpp"

#include <pl/memory/Hook.hpp>

#include <sys/mman.h>
#include <unistd.h>

#include <cmath>

namespace radial::android {
namespace {

static_assert(sizeof(void*) == 8 && sizeof(std::string) == 24, "libc++ arm64 only");

namespace client { // ClientInstance vtable slots
constexpr std::size_t GetGameConnectionInfo = 3;
constexpr std::size_t Update                = 11;
constexpr std::size_t GetLocalPlayer        = 14;
constexpr std::size_t GetMinecraftGame      = 58;
constexpr std::size_t GetGuiScale           = 185;
} // namespace client

namespace level { // Level vtable slots
constexpr std::size_t GetLevelData        = 174;
constexpr std::size_t GetRuntimeActorList = 326;
constexpr std::size_t kLevelName          = 0x280; // in LevelData
} // namespace level

namespace player {
constexpr std::size_t kLevel       = 0x1F0;
constexpr std::size_t kStateVector = 0x230; // StateVectorComponent*, position first
constexpr std::size_t kName        = 0xB40;
} // namespace player

namespace hud { // HudScreenController; its base class ClientInstanceScreenController keeps the model (constructor 0x91f9d9c)
constexpr std::size_t kModel = 0x9E0;
} // namespace hud

namespace model { // ClientInstanceScreenModel
constexpr std::size_t kClient = 0x58;
} // namespace model

std::uintptr_t slotAddress(void* object, std::size_t slot) noexcept {
    return (*reinterpret_cast<std::uintptr_t* const*>(object))[slot];
}

std::uint32_t code(std::uintptr_t at, std::size_t index) noexcept {
    return reinterpret_cast<std::uint32_t const*>(at)[index];
}

// Address loaded by "adrp xN, page; add xN, xN, #offset" at `at`; 0 when that is not what is there.
std::uintptr_t decodeAddress(std::uintptr_t at) noexcept {
    if (!at) return 0;
    std::uint32_t const adrp = code(at, 0), add = code(at, 1), reg = adrp & 31u;
    if ((adrp & 0x9F000000u) != 0x90000000u || (add & 0xFFC00000u) != 0x91000000u || ((add >> 5) & 31u) != reg
        || (add & 31u) != reg) {
        return 0;
    }
    auto imm = static_cast<std::int64_t>(((adrp >> 29) & 3u) | ((adrp >> 3) & 0x1FFFFCu));
    if (imm >= 0x100000) imm -= 0x200000;
    return static_cast<std::uintptr_t>(static_cast<std::intptr_t>(at & ~std::uintptr_t{4095}) + imm * 4096)
         + ((add >> 10) & 4095u);
}

} // namespace

bool GameLink::init() {
    auto const vtable = decodeAddress(resolve(SignatureId::ClientInstanceVtableAddress));
    if (!vtable) return false;
    auto const* const slots = reinterpret_cast<std::uintptr_t const*>(vtable);
    auto const        same  = [&](std::size_t slot, SignatureId id) { return slots[slot] == resolve(id); };
    // The update slot may already belong to another mod, so it is chained and not compared.
    if (!same(client::GetLocalPlayer, SignatureId::ClientInstanceGetLocalPlayer)
        || !same(client::GetMinecraftGame, SignatureId::ClientInstanceGetMinecraftGame)
        || !same(client::GetGuiScale, SignatureId::ClientInstanceGetGuiScale)) {
        RADIAL_LOG(ERROR, "unexpected ClientInstance layout");
        return false;
    }
    mSlot = nullptr;
    // getGameConnectionInfo(): ldrb w8, [x0, #0x978] ... add x1, x0, #0x6f8. The value is read in place, not copied.
    auto const info   = slots[client::GetGameConnectionInfo];
    mConnectionLayout = code(info, 4) == 0x3965E008u && code(info, 8) == 0x911BE001u;
    if (!mConnectionLayout) RADIAL_LOG(WARN, "connection info not recognized: presets will not switch by server");
    return true;
}

bool GameLink::swap(UpdateFn expected, UpdateFn replacement) const {
    long const pageSize = sysconf(_SC_PAGESIZE);
    if (pageSize <= 0 || !mSlot) return false;
    auto const  address = reinterpret_cast<std::uintptr_t>(mSlot);
    auto* const page    = reinterpret_cast<void*>(address - address % static_cast<std::uintptr_t>(pageSize));
    if (mprotect(page, static_cast<std::size_t>(pageSize), PROT_READ | PROT_WRITE) != 0) return false;
    bool const changed =
        __atomic_compare_exchange_n(mSlot, &expected, replacement, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    mprotect(page, static_cast<std::size_t>(pageSize), PROT_READ);
    return changed;
}

bool GameLink::install(UpdateFn detour) {
    if (mSlot) return true;
    auto const vtable = decodeAddress(resolve(SignatureId::ClientInstanceVtableAddress));
    mSlot               = reinterpret_cast<UpdateFn*>(vtable + client::Update * sizeof(void*));
    auto const original = __atomic_load_n(mSlot, __ATOMIC_ACQUIRE);
    if (original) {
        mOriginal = original; // before the detour can run
        if (swap(original, detour)) return true;
    }
    mSlot = nullptr;
    return false;
}

void GameLink::uninstall(UpdateFn detour) {
    // When another mod has chained on top of us the slot is left alone and the detour keeps forwarding.
    if (mSlot && swap(detour, mOriginal)) mSlot = nullptr;
}

void* GameLink::localPlayer(void* c) {
    void* const p = reinterpret_cast<void* (*)(void*)>(resolve(SignatureId::ClientInstanceGetLocalPlayer))(c);
    return plausible(p) ? p : nullptr;
}

ServerIdentity GameLink::identity(void* c, void* p) const {
    ServerIdentity id;
    if (!p) return id;
    id.inWorld = true;

    ConnectionInfo info;
    if (mConnectionLayout && readConnection(static_cast<std::byte*>(c) + connection::kInClient, info)) {
        auto const url = normalizeHostEndpoint(info.url), ip = normalizeHostEndpoint(info.hostIp);
        id.host       = url.host;
        id.ip         = ip.host;
        id.port       = info.port > 0 ? info.port : url.port > 0 ? url.port : ip.port;
        id.serverName = info.serverName;
        bool const loopback = (id.host.empty() || isLoopbackHost(id.host)) && (id.ip.empty() || isLoopbackHost(id.ip))
                           && id.serverName.empty();
        id.isLocal = info.type == 0 || loopback; // the same rule as on Windows
    }

    void* const lvl = field<void*>(p, player::kLevel);
    if (auto const known = resolve(SignatureId::LevelGetRuntimeActorList);
        known && plausible(lvl) && plausible(field<void*>(lvl, 0)) && slotAddress(lvl, level::GetRuntimeActorList) == known) {
        // getLevelData(): ldr x8, [x0, #0x80] ... ldr x0, [x0, #0x90]
        auto const get = slotAddress(lvl, level::GetLevelData);
        if (code(get, 0) == 0xF9404008u && code(get, 4) == 0xF9404800u) {
            auto* const data = reinterpret_cast<std::byte* (*)(void*)>(get)(lvl);
            if (plausible(data)) readString(data + level::kLevelName, id.worldName, 512);
        }
    }
    return id;
}

void GameLink::fillPlayer(void* p, PlaceholderContext& out) {
    readString(static_cast<std::byte*>(p) + player::kName, out.playerName, 256);
    auto* const position = field<float*>(p, player::kStateVector);
    if (!plausible(position)) return;
    auto const block = [](float v) { return std::isfinite(v) && std::abs(v) < 1e8f ? static_cast<int>(std::floor(v)) : 0; };
    out.x = block(position[0]);
    out.y = block(position[1]);
    out.z = block(position[2]);
}

bool GameLink::hookHud(HudTickFn detour) {
    if (mHudHooked) return true; // stays installed and forwards while the mod is off
    auto* const target = reinterpret_cast<void*>(resolve(SignatureId::HudScreenControllerTick));
    mHudHooked         = pl::memory::hook(target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(&mHudOriginal)) == 0;
    return mHudHooked;
}

bool GameLink::submit(void* controller, void* c, std::string const& line, bool command) {
    if (!plausible(controller) || !c || line.empty()) return false;
    void* const model = field<void*>(controller, hud::kModel);
    // The model has to be this client's: otherwise the layout is not the one this was written for.
    if (!plausible(model) || !plausible(field<void*>(model, 0)) || field<void*>(model, model::kClient) != c) {
        RADIAL_LOG(ERROR, "unexpected HUD layout");
        return false;
    }
    auto const id = command ? SignatureId::ScreenModelExecuteCommand : SignatureId::ScreenModelSendChatMessage;
    // Exactly what the chat screen does with a typed line, so sign-in, chat restrictions and Managed Chat apply. (A
    // chat packet of our own is dropped by worlds with Managed Chat without a word.) The game reports problems itself.
    reinterpret_cast<bool (*)(void*, std::string const&)>(resolve(id))(model, line);
    return true;
}

} // namespace radial::android
