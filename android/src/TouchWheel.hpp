// Fingers -> RadialController. Host tested.
//
// Hold the button, flick towards a slot, let go: the slot runs. A short tap on the button instead leaves the wheel
// open while the game stays playable, and slots are tapped directly. Releasing over a submenu opens it and leaves the wheel open as well.
#pragma once

#include "Layout.hpp"
#include "core/RadialController.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace radial::android {

// MotionEvent action codes.
inline constexpr int kActionDown = 0, kActionUp = 1, kActionMove = 2, kActionCancel = 3, kActionPointerDown = 5,
                     kActionPointerUp = 6;

// The part of the shared config that decides how a wheel opens is fixed on phones.
inline RadialConfig touchConfig(RadialConfig cfg) {
    cfg.activationMode     = ActivationMode::Hold;
    cfg.holdDelayMs        = 0;
    cfg.executeOnRelease   = true;
    cfg.executeOnLeftClick = true;
    return cfg;
}

class TouchWheel {
public:
    static constexpr int64_t kTapMs   = 300;
    static constexpr float   kTapSlop = 9.0f;  // units
    static constexpr float   kSettle  = 12.0f; // units a finger must travel to choose in a menu that opened under it
    static constexpr int64_t kSettleMs = 150;
    static constexpr float   kGain    = 1.5f;  // pointer travel per finger travel while holding
    static constexpr float   kCore    = 0.55f; // RadialController::onMouseDelta's own factor

    // Returns true when the event is ours and must not reach the game. A finger keeps the owner it had when it went
    // down. `cfg` is touchConfig(...). `mayStart` is asked only when a new finger could be ours.
    template <class MayStart>
    bool onTouch(int action, int finger, float x, float y, int64_t now, Layout const& layout, RadialController& wheel,
                 RadialConfig const& cfg, ResolvedLang lang, MayStart&& mayStart) {
        switch (action) {
        case kActionDown: // the first finger of a new gesture: whatever we remember is stale
            forget(wheel);
            [[fallthrough]];
        case kActionPointerDown: return down(finger, x, y, now, layout, wheel, cfg, lang, mayStart);
        case kActionMove:
            if (finger != mFinger) return false;
            move(x, y, now, layout, wheel, cfg);
            return true;
        case kActionUp:
        case kActionPointerUp:
            if (finger != mFinger) return false;
            mFinger = -1;
            up(x, y, now, layout, wheel, cfg, lang);
            mPress = Press::None;
            return true;
        case kActionCancel:
            if (finger != mFinger) return false;
            mFinger = -1;
            mPress  = Press::None;
            wheel.cancelWheel();
            // The launcher drops the whole event for one "true", and the game must hear that its own fingers are gone.
            return false;
        default: return finger == mFinger;
        }
    }

    // The wheel is open without a finger holding it.
    bool latched(RadialController const& wheel) const noexcept { return wheel.isWheelOpen() && mPress != Press::Hold; }
    bool holding() const noexcept { return mPress == Press::Hold; }
    bool buttonPressed() const noexcept { return mPress == Press::Hold; }

private:
    enum class Press { None, Hold, Wheel, Previous, Next, Button };

    static bool hitsButton(float x, float y, Layout const& l) noexcept { return l.button.contains(x, y, l.button.r * 0.15f); }

    void forget(RadialController& wheel) {
        if (mPress == Press::Hold) wheel.cancelWheel();
        mFinger = -1;
        mPress  = Press::None;
    }

    template <class MayStart>
    bool down(int finger, float x, float y, int64_t now, Layout const& l, RadialController& wheel, RadialConfig const& cfg,
              ResolvedLang lang, MayStart& mayStart) {
        if (mFinger >= 0 || !l.valid()) return false;
        bool const open = wheel.isWheelOpen();
        bool const hit  = hitsButton(x, y, l);
        if (!open && !hit) return false;
        if (!mayStart()) {
            wheel.cancelWheel();
            return false;
        }
        mFinger = finger;
        mX = mStartX = x;
        mY = mStartY = y;
        mStart       = now;
        mMenu        = wheel.submenuPath();
        mPreset      = wheel.activePresetIndex();
        mSettling = mOpenedUnder = false;
        if (open) {
            if (cfg.presets.size() > 1 && l.previous.contains(x, y, 4 * l.unit)) mPress = Press::Previous;
            else if (cfg.presets.size() > 1 && l.next.contains(x, y, 4 * l.unit)) mPress = Press::Next;
            else if (l.wheel.contains(x, y, 6 * l.unit)) {
                mPress = Press::Wheel;
                point(x, y, now, l, wheel, cfg);
            } else if (hit) mPress = Press::Button;
            else { // the rest of the screen stays the game's: walking and looking around go on
                mFinger = -1;
                return false;
            }
            return true;
        }
        mPress = Press::Hold;
        wheel.onActivationDown(cfg, now, lang);
        mMenu = wheel.submenuPath();
        return true;
    }

    void move(float x, float y, int64_t now, Layout const& l, RadialController& wheel, RadialConfig const& cfg) {
        if (mPress == Press::Hold) {
            notice(wheel);
            if (settled(x, y, now, l, wheel)) {
                float const k = kGain / (kCore * l.unit);
                wheel.onMouseDelta((x - mX) * k, (y - mY) * k, cfg, now);
                if (wheel.hoveredIndex() >= 0) mOpenedUnder = false;
            }
        } else if (mPress == Press::Wheel && sameMenu(wheel)) {
            point(x, y, now, l, wheel, cfg);
        }
        mX = x;
        mY = y;
    }

    // Submenus open by themselves while a finger rests on them. What is under that finger afterwards was not chosen.
    bool sameMenu(RadialController const& wheel) const { return wheel.submenuPath() == mMenu && wheel.activePresetIndex() == mPreset; }
    void notice(RadialController const& wheel) {
        if (sameMenu(wheel)) return;
        mMenu     = wheel.submenuPath();
        mPreset   = wheel.activePresetIndex();
        mSettling = mOpenedUnder = true;
        mAnchorX = mX;
        mAnchorY = mY;
    }
    bool settled(float x, float y, int64_t now, Layout const& l, RadialController const& wheel) {
        if (!mSettling) return true;
        if (now - wheel.openedAtMs() < kSettleMs) { // the rest of the movement that opened it
            mAnchorX = x;
            mAnchorY = y;
            return false;
        }
        float const dx = x - mAnchorX, dy = y - mAnchorY, d = std::hypot(dx, dy), need = kSettle * l.unit;
        if (d < need) return false;
        mSettling = false;
        mX = mAnchorX + dx * need / d; // only what goes beyond counts
        mY = mAnchorY + dy * need / d;
        return true;
    }

    void up(float x, float y, int64_t now, Layout const& l, RadialController& wheel, RadialConfig const& cfg, ResolvedLang lang) {
        switch (mPress) {
        case Press::Hold: {
            if (!wheel.isWheelOpen()) return;
            move(x, y, now, l, wheel, cfg);
            if (wheel.hoveredIndex() < 0) {
                bool const tap = now - mStart <= kTapMs && std::hypot(x - mStartX, y - mStartY) <= kTapSlop * l.unit;
                // A submenu that just opened stays, however the timing worked out; back in the middle still cancels.
                if (!tap && !mOpenedUnder) wheel.cancelWheel();
                return;
            }
            auto const snapshot = wheel.buildSnapshot(cfg, now);
            auto const i        = static_cast<std::size_t>(wheel.hoveredIndex());
            if (i < snapshot.visibleSlots.size() && snapshot.visibleSlots[i].type == ActionType::Submenu) {
                if (!wheel.onLeftClick(cfg, now, lang)) wheel.cancelWheel(); // an empty submenu
            } else {
                wheel.onActivationUp(cfg, now, lang);
            }
            return;
        }
        case Press::Wheel:
            if (!wheel.isWheelOpen() || !sameMenu(wheel)) return;
            if (l.wheel.contains(x, y, 6 * l.unit)) point(x, y, now, l, wheel, cfg);
            else if (wheel.hoveredIndex() >= 0) { // dragged off the wheel: nothing is chosen
                centre(now, wheel, cfg);
                return;
            }
            if (wheel.hoveredIndex() >= 0) wheel.onLeftClick(cfg, now, lang);
            else if (std::hypot(x - l.wheel.x, y - l.wheel.y) <= l.inner) wheel.onBackOrCancel(now);
            return;
        case Press::Previous:
            if (l.previous.contains(x, y, 8 * l.unit)) wheel.cyclePreset(-1, cfg, now, lang);
            return;
        case Press::Next:
            if (l.next.contains(x, y, 8 * l.unit)) wheel.cyclePreset(1, cfg, now, lang);
            return;
        case Press::Button:
            if (hitsButton(x, y, l)) wheel.cancelWheel();
            return;
        case Press::None: return;
        }
    }

    // Puts the controller's pointer under the finger. The hub counts as "nothing chosen", whatever the dead zone is.
    static void point(float x, float y, int64_t now, Layout const& l, RadialController& wheel, RadialConfig const& cfg) {
        float dx = (x - l.wheel.x) / l.unit, dy = (y - l.wheel.y) / l.unit;
        float const d = std::hypot(dx, dy);
        if (d * l.unit <= l.inner) {
            dx = dy = 0.0f;
        } else if (float const least = cfg.deadzoneRadius + 1.0f; d < least) {
            dx *= least / d;
            dy *= least / d;
        }
        set(dx, dy, now, wheel, cfg);
    }
    static void centre(int64_t now, RadialController& wheel, RadialConfig const& cfg) { set(0, 0, now, wheel, cfg); }
    static void set(float dx, float dy, int64_t now, RadialController& wheel, RadialConfig const& cfg) {
        float const k = 1.0f / (kCore * cfg.flickSensitivity);
        wheel.onMouseDelta((dx - wheel.pointerX()) * k, (dy - wheel.pointerY()) * k, cfg, now);
    }

    int     mFinger = -1;
    Press   mPress  = Press::None;
    float   mX = 0, mY = 0, mStartX = 0, mStartY = 0;
    int64_t mStart = 0;
    std::vector<int> mMenu; // the menu the finger is choosing from
    int     mPreset   = 0;
    bool    mSettling = false, mOpenedUnder = false;
    float   mAnchorX = 0, mAnchorY = 0;
};

} // namespace radial::android
