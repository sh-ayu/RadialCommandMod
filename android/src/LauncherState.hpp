// What the launcher shows right now. Its overlay is drawn only over the game's HUD, and touches must follow.
#pragma once

#include "Fingers.hpp"

#include <jni.h>

#include <optional>

namespace radial::android {

class LauncherState {
public:
    // On a thread that runs launcher Java code (load/enable), so that its classes can be found.
    bool init(JavaVM* vm);

    // The world is on screen without any menu over it. Any thread.
    bool hudVisible() const noexcept;
    // The launcher's Mod Menu or HUD editor is in use; nothing when that cannot be told. Attaches the thread for a
    // moment when needed.
    std::optional<bool> menuInUse() const;
    // The overlay the wheel is drawn on is showing; the player can hide it. True when that cannot be told.
    bool overlayVisible() const;
    // Sends the game a touch event of its own. False when it did not get there. Android UI thread.
    [[nodiscard]] bool touchGame(GameTouch const& touch) const;
    bool japanese() const noexcept { return mJapanese; }

private:
    using Flag = jboolean (*)(JNIEnv*, jclass);

    JavaVM*   mVm       = nullptr;
    Flag      mHud      = nullptr;
    Flag      mMenu     = nullptr;
    Flag      mPause    = nullptr;
    jclass    mManager  = nullptr; // InbuiltOverlayManager; absent in an unknown launcher
    jmethodID mInstance = nullptr;
    jmethodID mShowing  = nullptr;
    jfieldID  mEditing  = nullptr;
    jfieldID  mActivity = nullptr;
    jfieldID  mOverlay = nullptr;
    jmethodID mVisibility = nullptr;

    // For touchGame(); all set or mDispatch is null.
    jclass    mActivityClass = nullptr, mEvent = nullptr, mProperties = nullptr, mCoords = nullptr;
    jmethodID mDispatch = nullptr, mObtain = nullptr, mRecycle = nullptr, mNewProperties = nullptr, mNewCoords = nullptr;
    jfieldID  mId = nullptr, mTool = nullptr, mX = nullptr, mY = nullptr, mPressure = nullptr, mSize = nullptr;

    bool      mJapanese = false;
};

} // namespace radial::android
