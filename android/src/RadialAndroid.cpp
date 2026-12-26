// RadialCommandMod for Android: entry point, threads and files.
//
// Threads: touches and settings arrive on the Android UI thread, everything that talks to the game happens in
// ClientInstance::update and the HUD's tick, which the game runs on one thread. `mMutex` guards the shared state; neither the game nor Java is called while it is held.
#include "CrashGuard.hpp"
#include "Fingers.hpp"
#include "GameLink.hpp"
#include "LauncherState.hpp"
#include "Layout.hpp"
#include "Log.hpp"
#include "SettingsMenu.hpp"
#include "Signatures.hpp"
#include "Target.hpp"
#include "TouchSettings.hpp"
#include "TouchWheel.hpp"
#include "WheelView.hpp"
#include "core/RadialController.h"

#include <pl/Input.hpp>
#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <span>
#include <thread>

namespace radial::android {
namespace {

int64_t nowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string cleanMessage(std::string_view s) {
    std::string out;
    for (char const c : s) {
        if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F) out.push_back(c);
    }
    auto const first = out.find_first_not_of(' ');
    if (first == std::string::npos) return {};
    out = out.substr(first, out.find_last_not_of(' ') - first + 1);
    return truncateUtf8Bytes(out, 256);
}

std::string dateStamp() {
    auto const now = std::time(nullptr);
    std::tm    local{};
    localtime_r(&now, &local);
    char buf[32];
    return {buf, std::strftime(buf, sizeof(buf), "%Y%m%d-%H%M%S", &local)};
}

} // namespace

class Mod {
public:
    static Mod& instance() {
        // Never destroyed: the launcher keeps the library loaded and its input callbacks cannot be removed.
        static Mod* const mod = new Mod;
        return *mod;
    }

    bool load(pl::mod::ModContext&) { return true; }

    bool enable(pl::mod::ModContext& context) {
        std::lock_guard lifecycle(mLifecycle);
        if (mActive) return true;
        mFolder = context.configDir();
        if (!supported()) return false;
        if (!mPrepared && !prepare(context.javaVm())) return mSkipped;
        {
            std::scoped_lock lock(mFiles, mMutex);
            loadAtStart();
        }
        if (!registerMenu()) {
            RADIAL_LOG(ERROR, "could not register in the Mod Menu");
            return false;
        }
        if (!mGame.install(updateDetour)) {
            pl::modmenu::unregisterModule(ModuleId);
            RADIAL_LOG(ERROR, "could not hook ClientInstance::update");
            return false;
        }
        if (!mGame.hookHud(hudDetour)) RADIAL_LOG(ERROR, "could not hook the HUD: nothing can be sent");
        mStarts.fetch_add(1, std::memory_order_acq_rel);
        mActive = true;
        RADIAL_LOG(INFO, "enabled (%s for Minecraft %s)", ModVersion, MinecraftVersion);
        return true;
    }

    bool disable(pl::mod::ModContext&) { return stop(); }
    bool unload(pl::mod::ModContext&) { return stop(); }

private:
    struct Running {
        std::atomic_uint& count;
        explicit Running(std::atomic_uint& c) : count(c) { count.fetch_add(1, std::memory_order_acq_rel); }
        ~Running() { count.fetch_sub(1, std::memory_order_acq_rel); }
    };

    // Once per process: finds everything the mod needs.
    bool prepare(JavaVM* vm) {
        mSkipped = mGuard.tripped(mFolder / "starting.txt");
        if (mSkipped) {
            RADIAL_LOG(WARN, "the game ended early last time: staying off for this start");
            mLauncher.init(vm); // for the language
            registerNotice();
            return false;
        }
        if (!mLauncher.init(vm)) {
            RADIAL_LOG(ERROR, "this launcher version is not supported");
            return false;
        }
        resolveAll();
        bool usable = true;
        for (std::size_t i = 0; i < SignatureCount; ++i) {
            auto const id = static_cast<SignatureId>(i);
            if (resolve(id)) continue;
            RADIAL_LOG(ERROR, "signature not found: %s", signatureName(id).data());
            usable = usable && !signatureRequired(id);
        }
        if (!usable || !mGame.init()) return false;
        pl::input::registerTouchCallback([this](pl::input::TouchEvent const& e) { return onTouch(e); });
        mPrepared = true;
        return true;
    }

    bool stop() {
        std::lock_guard lifecycle(mLifecycle);
        if (!mActive.exchange(false)) {
            if (mSkipped) pl::modmenu::unregisterModule(ModuleId);
            return true;
        }
        mGame.uninstall(updateDetour);
        auto const deadline = nowMs() + 500;
        while (mRunning.load(std::memory_order_acquire) != 0 && nowMs() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        saveIfDue(nowMs(), true);
        pl::modmenu::unregisterModule(ModuleId);
        mGuard.clear();
        // An update that takes longer than the wait above may still be running, so what belongs to the game thread is
        // left to it: the next start makes it begin afresh (mStarts).
        std::lock_guard lock(mMutex);
        mController.cancelWheel();
        mController.clearPendingActions();
        mLines.clear();
        return true;
    }

    bool supported() const {
        // <instance>/mods/RadialCommandMod/config -> <instance>/metadata/profile.json
        std::ifstream file(mFolder.parent_path().parent_path().parent_path() / "metadata/profile.json");
        auto const    json    = nlohmann::json::parse(file, nullptr, false);
        std::string   version = "(unknown)";
        if (json.is_object() && json.contains("versionName") && json["versionName"].is_string()) {
            version = json["versionName"].get<std::string>();
        }
        if (version == MinecraftVersion) return true;
        RADIAL_LOG(ERROR, "Minecraft %s is not supported (this build is for %s)", version.c_str(), MinecraftVersion);
        return false;
    }

    // ---- state shared by both threads: call with mMutex held ----

    ResolvedLang lang() const { return resolveUiLanguage(mConfig.language, mLauncher.japanese()); }
    char const*  t(char const* ja, char const* en) const { return lang() == ResolvedLang::Ja ? ja : en; }

    // mFiles as well. A file that cannot be used is set aside before anything may be written in its place.
    void loadAtStart() {
        auto const file   = mFolder / "config.json";
        auto       loaded = loadConfigFile(file);
        if (!loaded.warning.empty()) RADIAL_LOG(WARN, "config.json: %s", loaded.warning.c_str());
        mConfig = std::move(loaded.config);
        mOnDisk = loaded.corrupted ? std::nullopt : contentsOf(file); // unreadable: like a file somebody else put there
        if (loaded.corrupted) {
            toastLocked(t("config.json を読めないため初期設定で動いています", "config.json is unreadable: using the defaults"), 6000);
        }
        mTouch = {};
        loadTouch();
        mSaveAt = loaded.existed && !loaded.corrupted ? 0 : 1; // write the defaults, so that there is a file to edit
        configChanged(nowMs());
    }

    // mFiles as well. Keeps the current values when there is no usable file.
    void loadTouch() {
        auto const file = mFolder / "touch.json";
        mTouchOnDisk    = loadTouchSettings(file, mTouch) ? contentsOf(file) : std::nullopt;
    }

    // mFiles. A file that is not the one this mod knows was put there, or could not be read: it is kept under another
    // name before a new one is written. False when that fails.
    static bool setAside(std::filesystem::path const& file, std::optional<std::string> const& known, bool& kept) {
        std::error_code ec;
        if (!std::filesystem::exists(file, ec) || (known && contentsOf(file) == known)) return true;
        auto aside = file;
        aside += ".replaced-" + dateStamp();
        std::filesystem::rename(file, aside, ec);
        if (ec) return false;
        kept = true;
        return true;
    }

    // The whole file; nothing when there is none (or it cannot be read, which is the same to the caller).
    static std::optional<std::string> contentsOf(std::filesystem::path const& file) {
        std::ifstream in(file, std::ios::binary);
        if (!in) return std::nullopt;
        return std::string(std::istreambuf_iterator<char>(in), {});
    }

    // mFiles as well. Keeps the current settings when the file cannot be used.
    void reload() {
        auto loaded = loadConfigFile(mFolder / "config.json");
        if (!loaded.existed || loaded.corrupted) {
            RADIAL_LOG(WARN, "config.json not reloaded: %s", loaded.existed ? loaded.warning.c_str() : "no such file");
            toastLocked((loaded.existed ? t("読み直せません。今の設定を続けます: ", "Not reloaded, keeping the current settings: ")
                                        : t("config.json がありません。今の設定を続けます", "No config.json, keeping the current settings"))
                            + loaded.warning, 5000);
            return;
        }
        mConfig = std::move(loaded.config);
        loadTouch();
        mSaveAt = 0;
        mOnDisk = contentsOf(mFolder / "config.json");
        mMenu.select(0);
        mController.cancelWheel();
        configChanged(nowMs());
        toastLocked(t("設定を読み直しました", "Settings reloaded"));
    }

    // mFiles as well.
    void reset() {
        auto const stamp  = ".bak-" + dateStamp();
        auto       config = mFolder / "config.json", touch = mFolder / "touch.json";
        config += stamp;
        touch += stamp;
        if (!saveConfigFile(config, mConfig) || !saveTouchSettings(touch, mTouch)) { // never throw away the only copy
            toastLocked(t("バックアップできないため中止しました", "Not reset: could not back up"));
            return;
        }
        mConfig = makeDefaultConfig();
        mTouch  = {};
        mMenu.select(0);
        mController.cancelWheel();
        mSaveAt = 1;
        configChanged(nowMs());
        toastLocked(t("初期設定に戻しました", "Reset to the defaults"));
    }

    void configChanged(int64_t now) {
        mTouchConfig = touchConfig(mConfig);
        mController.setConfig(mTouchConfig, now);
        mDirty = true;
    }

    void moveButton(bool horizontal, std::string_view value) {
        auto const  surface = pl::modmenu::getHudSurfaceSize();
        auto const  layout  = computeLayout(surface.width, surface.height, mTouchConfig, mTouch);
        float const corner  = std::strtof(std::string(value).c_str(), nullptr);
        if (!layout.valid() || !std::isfinite(corner)) return;
        (horizontal ? mTouch.buttonX : mTouch.buttonY) = (corner + layout.button.r) / (horizontal ? surface.width : surface.height);
        mTouch.sanitize();
    }

    void toastLocked(std::string text, int duration = 2200) {
        mController.showToast(std::move(text), nowMs(), duration);
        mDirty = true;
    }

    // ---- Android UI thread ----

    bool onTouch(pl::input::TouchEvent const& e) {
        if (!mActive.load(std::memory_order_acquire) || !mModuleOn.load(std::memory_order_acquire)) return false;
        auto const surface = pl::modmenu::getHudSurfaceSize();
        // The launcher is asked before locking, and only for a finger that could be ours.
        bool allowed = false;
        if (e.action == kActionDown || e.action == kActionPointerDown) {
            bool wanted;
            {
                std::lock_guard lock(mMutex);
                auto const      layout = computeLayout(surface.width, surface.height, mTouchConfig, mTouch);
                wanted                 = mController.isWheelOpen() || layout.button.contains(e.x, e.y, layout.button.r);
            }
            allowed = wanted && mInWorld.load(std::memory_order_acquire) && mLauncher.hudVisible() && mLauncher.overlayVisible()
                   && !mLauncher.menuInUse().value_or(false);
        }
        bool ours;
        {
            std::lock_guard lock(mMutex);
            auto const      layout = computeLayout(surface.width, surface.height, mTouchConfig, mTouch);
            ours                   = mWheel.onTouch(
                e.action, e.pointerId, e.x, e.y, nowMs(), layout, mController, mTouchConfig, lang(), [&] { return allowed; }
            );
            if (ours) mDirty = true;
        }
        GameTouch touch;
        if (!mFingers.update(e.action, e.pointerId, e.x, e.y, ours, nowMs(), touch)) return ours;
        // Instead of the original. That one is let through if it fails, so that the game never misses a finger going up.
        return mLauncher.touchGame(touch) || ours;
    }

    bool registerMenu() {
        pl::modmenu::ModuleInfo info;
        info.moduleId    = ModuleId;
        info.displayName = "RadialCommandMod";
        info.description = mLauncher.japanese() ? "ボタンを押したまま振って、コマンドやチャットを実行" : "Hold and flick to run commands and chat";
        info.defaultEnabled = true;
        info.onToggle       = [this](std::string_view, bool on) {
            mModuleOn = on;
            std::lock_guard lock(mMutex);
            mController.cancelWheel();
            mController.clearPendingActions();
            mLines.clear();
            mDirty = true;
        };
        info.onConfigChanged = [this](std::string_view, std::string_view key, std::string_view value) { onSetting(key, value); };
        mModuleOn            = true;
        if (!pl::modmenu::registerModule(info)) return false;
        publishSchema();
        return true;
    }

    // Says in the Mod Menu why nothing happens. Nothing else is running then.
    void registerNotice() {
        bool const              ja = mLauncher.japanese();
        pl::modmenu::ModuleInfo info;
        info.moduleId       = ModuleId;
        info.displayName    = ja ? "RadialCommandMod（停止中）" : "RadialCommandMod (off)";
        info.description    = ja ? "前回、開始直後にゲームが終了したため、今回だけ停止しています。ゲームを起動し直すと有効になります。"
                                 : "The game ended right after the mod started last time, so it is off for this run. Restart the game to use it.";
        info.defaultEnabled = true;
        if (!pl::modmenu::registerModule(info)) RADIAL_LOG(WARN, "could not show the notice");
    }

    void publishSchema() {
        std::lock_guard one(mPublishing); // the newest page must be the last one sent
        std::string     json;
        {
            std::lock_guard lock(mMutex);
            mMenu.setInUse(mController.activePresetIndex());
            json         = mMenu.schema(mConfig, mTouch, mController.currentServer(), lang());
            mSchemaStale = false;
        }
        if (pl::modmenu::setConfigSchemaJson(ModuleId, json)) return;
        // The launcher would go on showing the previous page, which edits something else by now.
        RADIAL_LOG(ERROR, "the launcher refused the settings page (%zu bytes)", json.size());
        pl::modmenu::clearConfigSchema(ModuleId);
        std::lock_guard lock(mMutex);
        toastLocked(t("設定画面を表示できません。config.json を直接編集してください", "The settings page cannot be shown. Edit config.json instead"), 5000);
    }

    void onSetting(std::string_view key, std::string_view value) {
        if (!mActive.load(std::memory_order_acquire)) return;
        bool rebuild = false;
        {
            // Taken before mMutex: a save that is under way must not land on top of what is read or reset here.
            std::unique_lock files(mFiles, std::defer_lock);
            if (key.starts_with("file.")) files.lock();
            std::lock_guard lock(mMutex);
            auto            now = nowMs();
            if (key == "buttonX" || key == "buttonY") { // the HUD editor moves the button's top left corner, in pixels
                moveButton(key == "buttonX", value);
                mSaveAt = now + 800;
            } else {
                using Result      = SettingsMenu::Result;
                auto const result = mMenu.apply(key, value, mConfig, mTouch, mController.currentServer(), lang());
                switch (result) {
                case Result::Ignored: return;
                case Result::Value: mSchemaStale = true; break;
                case Result::Structure: rebuild = true; break;
                case Result::Reload:
                    reload();
                    rebuild = true;
                    break;
                case Result::Reset:
                    reset();
                    rebuild = true;
                    break;
                case Result::UsePreset:
                    mController.selectPreset(mMenu.selected(), mTouchConfig, now, true, lang());
                    mDirty = rebuild = true;
                    break;
                case Result::MatchPreset:
                    configChanged(now); // the rules may be new
                    mController.selectPreset(-1, mTouchConfig, now, false, lang());
                    mDirty = rebuild = true;
                    break;
                }
                if (result != Result::Reload && result != Result::Reset) {
                    // Looking around in the page must not write the file: a new one may be waiting to be read.
                    if (!mMenu.changed()) now = 0;
                    else mSaveAt = now + 800;
                }
            }
            if (now != 0) configChanged(now);
        }
        if (rebuild) publishSchema();
    }

    // ---- game thread ----

    static bool updateDetour(void* client, bool first, bool second) {
        auto&      mod = instance();
        Running    running(mod.mRunning);
        bool const result = mod.mGame.callOriginal(client, first, second);
        if (client && mod.mActive.load(std::memory_order_acquire)) mod.update(client);
        return result;
    }

    void update(void* client) {
        auto const now = nowMs();
        if (auto const starts = mStarts.load(std::memory_order_acquire); starts != mSeenStarts) {
            mSeenStarts = starts;
            mDrawn.clear();
            mPublishedServer.clear();
            mPublishedPreset = -1;
            mLastProbe = 0;
            std::lock_guard lock(mMutex);
            mDirty = true;
        }
        void* const player = GameLink::localPlayer(client);
        if (player && !mSeenWorld) { // the first contact with a world is the moment to watch
            mSeenWorld = true;
            mGuard.watch(now);
        }
        mGuard.tick(now);

        bool const inWorld      = player != nullptr;
        bool const worldChanged = mInWorld.exchange(inWorld, std::memory_order_acq_rel) != inWorld;
        if (worldChanged) mFastProbeUntil = now + 3000; // the server's details arrive shortly after the player
        if (worldChanged || now - mLastProbe >= (now < mFastProbeUntil ? 250 : 1000)) {
            mLastProbe          = now;
            auto const identity = mGame.identity(client, player);
            std::lock_guard lock(mMutex);
            mController.updateServerIdentity(identity, mTouchConfig, now, lang());
            if (int const preset = mController.activePresetIndex(); preset != mPublishedPreset) {
                mPublishedPreset = preset;
                mSchemaStale     = true;
                mDirty           = true;
            }
            if (auto fingerprint = identity.fingerprint(); fingerprint != mPublishedServer) {
                mPublishedServer = std::move(fingerprint);
                RADIAL_LOG(INFO, "connection: in world %d, local %d, address %d, server name %d, world name %d -> preset %d", identity.inWorld,
                           identity.isLocal, !identity.host.empty() || !identity.ip.empty(), !identity.serverName.empty(),
                           !identity.worldName.empty(), mController.activePresetIndex());
                mSchemaStale     = true;
                mDirty           = true;
            }
        }

        bool const visible = player && mModuleOn.load(std::memory_order_acquire) && mLauncher.hudVisible();
        std::vector<QueuedAction> due;
        {
            std::lock_guard lock(mMutex);
            if (!visible && mController.isWheelOpen()) {
                mController.cancelWheel();
                mDirty = true;
            }
            mController.update(mTouchConfig, now);
            due = mController.pollDueActions(now);
        }
        for (auto const& action : due) run(player, action);
        mClient = client;
        // The HUD's tick picks lines up at once; one that is still here has no HUD to go through.
        if (std::lock_guard lock(mMutex); !mLines.empty() && (!player || now - mLines.front().since > 2000)) {
            mLines.clear();
            RADIAL_LOG(WARN, "could not send: the HUD is not running");
            if (player) toastLocked(t("送信できませんでした", "Could not send"));
        }

        draw(now);
        saveIfDue(now, false);
        // Replacing the page takes the field away that is typed in, so this waits until the menu is known to be closed.
        if (mSchemaStale.load(std::memory_order_acquire) && now - mLastSchemaCheck >= 1000) {
            mLastSchemaCheck = now;
            if (!mLauncher.menuInUse().value_or(true)) publishSchema();
        }
    }

    void draw(int64_t now) {
        auto const                    surface = pl::modmenu::getHudSurfaceSize();
        std::vector<Primitive>        view;
        pl::modmenu::HudEditorElement element;
        {
            std::lock_guard lock(mMutex);
            bool const      resized = surface.width != mSurface.width || surface.height != mSurface.height;
            if (!mDirty && !resized && !mAnimating) return;
            auto const layout = computeLayout(surface.width, surface.height, mTouchConfig, mTouch);
            if (!layout.valid()) return; // the overlay has no size yet
            auto const snapshot = mController.buildSnapshot(mTouchConfig, now);
            mDirty              = false;
            mSurface            = surface;
            mAnimating          = snapshot.open || snapshot.toast.has_value();
            ViewState const state{true, mWheel.holding(), mWheel.latched(mController), mWheel.holding()};
            view                 = buildView(snapshot, layout, mTouchConfig, mTouch, state, lang());
            element.elementId    = "button";
            element.displayName  = "RadialCommandMod";
            element.positionKeyX = "buttonX";
            element.positionKeyY = "buttonY";
            element.x            = layout.button.x - layout.button.r;
            element.y            = layout.button.y - layout.button.r;
            element.width = element.height = layout.button.r * 2;
            element.snapFlags              = pl::modmenu::HudSnapElements | pl::modmenu::HudSnapScreenCenter;
        }
        if (view == mDrawn) return;
        std::vector<pl::modmenu::DrawCommand> commands;
        commands.reserve(view.size());
        for (auto const& p : view) commands.push_back(convert(p));
        pl::modmenu::submitDrawCommands(ModuleId, commands);
        pl::modmenu::submitHudEditorElements(ModuleId, std::span<pl::modmenu::HudEditorElement const>(&element, 1));
        mDrawn = std::move(view);
    }

    static pl::modmenu::DrawCommand convert(Primitive const& p) {
        using Type = pl::modmenu::DrawCommandType;
        pl::modmenu::DrawCommand c;
        c.x     = p.x;
        c.y     = p.y;
        c.color = p.color;
        c.size  = p.size;
        switch (p.kind) {
        case Primitive::Kind::Text:
            c.type = Type::Text;
            c.w    = -2.0f; // centred on x; y is the baseline
            c.text = p.text;
            break;
        case Primitive::Kind::Rect:
            c.type = Type::RectFilled;
            c.w    = p.x2;
            c.h    = p.y2;
            c.x3   = p.x3;
            break;
        case Primitive::Kind::Circle: c.type = Type::CircleFilled; break;
        case Primitive::Kind::Triangle:
            c.type = Type::TriangleFilled;
            c.w    = p.x2;
            c.h    = p.y2;
            c.x3   = p.x3;
            c.y3   = p.y3;
            break;
        case Primitive::Kind::Line:
            c.type = Type::Line;
            c.w    = p.x2 - p.x;
            c.h    = p.y2 - p.y;
            break;
        }
        return c;
    }

    static std::size_t hudDetour(void* controller) {
        auto&             mod = instance();
        Running           running(mod.mRunning);
        std::size_t const result = mod.mGame.callHudOriginal(controller);
        if (mod.mActive.load(std::memory_order_acquire)) mod.sendLines(controller);
        return result;
    }

    // Inside the HUD's tick, which runs on the same thread as update().
    void sendLines(void* controller) {
        std::vector<Line> lines;
        {
            std::lock_guard lock(mMutex);
            if (mLines.empty()) return;
            lines.swap(mLines);
        }
        if (!mSentOnce) { // the first line is the other moment to watch
            mSentOnce = true;
            mGuard.watch(nowMs());
        }
        for (auto const& line : lines) {
            {
                // Things may have changed while the line was waiting for the HUD.
                std::lock_guard lock(mMutex);
                if (!mActive || !mModuleOn) return;
                if (nowMs() - line.since > 2000 || line.server != mController.currentServer().fingerprint()
                    || (!line.command && !mConfig.allowChat)) {
                    toastLocked(t("送信できませんでした", "Could not send"));
                    continue;
                }
            }
            if (GameLink::submit(controller, mClient, line.text, line.command)) {
                RADIAL_LOG(INFO, "%s handed to the game", line.command ? "command" : "chat");
                continue;
            }
            std::lock_guard lock(mMutex);
            toastLocked(t("送信できませんでした", "Could not send"));
        }
    }

    void run(void* player, QueuedAction const& action) {
        if (!player) return;
        PlaceholderContext context;
        GameLink::fillPlayer(player, context);
        {
            std::lock_guard lock(mMutex);
            context.serverLabel = mController.currentServer().displayLabel();
            context.worldName   = mController.currentServer().worldName;
        }
        std::string text = cleanMessage(expandPlaceholders(action.value, context));
        if (text.empty()) return;
        {
            std::lock_guard lock(mMutex);
            if (action.type == ActionType::Chat && !mConfig.allowChat) {
                toastLocked(t("チャットの送信はオフです（Mod Menu でオンにできます）", "Sending chat is off (turn it on in the Mod Menu)"), 3000);
                return;
            }
            mController.announceSent(action, text);
        }
        if (action.type != ActionType::Chat) {
            if (text.front() != '/') text.insert(text.begin(), '/');
            if (text == "/") return;
            if (text == "/rc" || text.starts_with("/rc ")) {
                runOwn(text.size() > 4 ? std::string_view(text).substr(4) : std::string_view{});
                return;
            }
            if (action.type == ActionType::ClientCommand) {
                std::lock_guard lock(mMutex);
                toastLocked(t("Android 版にはない操作です: ", "Not available on Android: ") + text);
                return;
            }
        }
        std::lock_guard lock(mMutex);
        if (!mActive || !mModuleOn) return; // turned off since the action was taken from the queue
        mLines.push_back({std::move(text), action.type != ActionType::Chat, nowMs(), mController.currentServer().fingerprint()});
    }

    // /rc ...: the mod's own commands, as far as they make sense here.
    void runOwn(std::string_view rest) {
        if (rest == "editor" || rest == "edit") {
            pl::modmenu::requestOpenMenu();
            return;
        }
        auto const       now = nowMs();
        std::scoped_lock lock(mFiles, mMutex);
        mDirty = true;
        if (rest == "status") {
            auto const s = mController.buildSnapshot(mTouchConfig, now);
            toastLocked(s.serverDisplay + "  /  " + s.presetName, 3000);
        } else if (rest == "reload") {
            reload();
            mSchemaStale = true;
        } else if (rest == "auto") {
            mController.selectPreset(-1, mTouchConfig, now, false, lang());
        } else if (rest.starts_with("preset ")) {
            int const i = findPresetIndex(mTouchConfig, rest.substr(7));
            if (i >= 0) mController.selectPreset(i, mTouchConfig, now, true, lang());
            else toastLocked(t("プリセットがありません", "No such preset"));
        } else {
            toastLocked(t("Android 版にはない操作です: /rc ", "Not available on Android: /rc ") + std::string(rest));
        }
    }

    void saveIfDue(int64_t now, bool force) {
        {
            std::lock_guard lock(mMutex); // almost always the end of it
            if (mSaveAt == 0 || (!force && now < mSaveAt)) return;
        }
        RadialConfig    config;
        TouchSettings   touch;
        std::lock_guard files(mFiles);
        {
            std::lock_guard lock(mMutex);
            if (mSaveAt == 0) return;
            mSaveAt = 0;
            config  = mConfig;
            touch   = mTouch;
        }
        sanitizeConfig(config);
        auto const file = mFolder / "config.json", touchFile = mFolder / "touch.json";
        bool       kept = false;
        bool const savedConfig = setAside(file, mOnDisk, kept) && saveConfigFile(file, config);
        if (savedConfig) mOnDisk = contentsOf(file);
        bool const savedTouch = setAside(touchFile, mTouchOnDisk, kept) && saveTouchSettings(touchFile, touch);
        if (savedTouch) mTouchOnDisk = contentsOf(touchFile);
        std::lock_guard lock(mMutex);
        if (savedConfig && savedTouch) {
            mSaveFailed = false;
            if (kept) toastLocked(t("元の設定ファイルは .replaced-日時 に残しました", "The settings file found there was kept as .replaced-<date>"), 5000);
            return;
        }
        if (mSaveAt == 0) mSaveAt = now + 15000; // try again
        if (mSaveFailed) return;
        mSaveFailed = true;
        RADIAL_LOG(ERROR, "could not save the settings");
        toastLocked(t("設定を保存できませんでした（あとで再試行します）", "Could not save the settings (will try again)"), 4000);
    }

    std::mutex            mLifecycle;
    std::filesystem::path mFolder;
    GameLink              mGame;
    LauncherState         mLauncher;
    CrashGuard            mGuard;
    bool                  mPrepared = false, mSkipped = false;
    std::atomic_bool      mActive{false}, mModuleOn{true}, mInWorld{false}, mSchemaStale{false};
    std::atomic_uint      mRunning{0}, mStarts{0};

    std::mutex       mPublishing; // taken before mMutex
    std::mutex       mFiles; // the setting files; taken before mMutex
    std::optional<std::string> mOnDisk, mTouchOnDisk; // config.json and touch.json as last read or written; with mFiles
    std::mutex       mMutex;
    RadialConfig     mConfig, mTouchConfig; // as saved / as used by the wheel
    TouchSettings    mTouch;
    RadialController mController;
    TouchWheel       mWheel;
    SettingsMenu     mMenu;
    int64_t          mSaveAt    = 0; // 0: nothing to save
    bool             mSaveFailed = false;
    bool             mDirty     = true;
    bool             mAnimating = false;

    Fingers mFingers; // UI thread only

    struct Line {
        std::string text;
        bool        command;
        int64_t     since;
        std::string server; // where it was meant to go
    };

    std::vector<Line>  mLines;           // waiting for the HUD's tick; with mMutex
    std::atomic<void*> mClient{nullptr}; // the client of the last update

    // game thread only
    bool                        mSeenWorld = false, mSentOnce = false;
    unsigned                    mSeenStarts = 0;
    int64_t                     mLastProbe = 0, mFastProbeUntil = 0, mLastSchemaCheck = 0;
    std::string                 mPublishedServer;
    int                         mPublishedPreset = -1;
    pl::modmenu::HudSurfaceSize mSurface{};
    std::vector<Primitive>      mDrawn;
};

} // namespace radial::android

using RadialAndroidMod = radial::android::Mod;
PL_REGISTER_MOD(RadialAndroidMod, RadialAndroidMod::instance())
