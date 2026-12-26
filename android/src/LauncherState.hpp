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
    // Has the UI thread look after the settings page's text fields. LeviLauncher 1.7.8 does not say what the keyboard's
    // "Done" does in them, so Android turns it into Enter and looks for the next field: the keyboard stays open, or the
    // launcher crashes ("focus search returned a view that wasn't able to take focus!"). Here Done closes the keyboard.
    // New fields appear whenever the page is built or scrolled, so this has to be called again and again. Any thread.
    void tendFields() const noexcept;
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

    // For tendFields(); all set or mWake is -1.
    static int onWake(int fd, int events, void* self);
    void       initFields(JNIEnv* env);
    int        tendFieldsNow() const;
    int        tendFieldsIn(JNIEnv* env, jobject view, int depth) const;

    int       mWake = -1; // eventfd in the UI thread's looper
    jfieldID  mMenuOverlay = nullptr, mMenuView = nullptr;
    jclass    mGroup = nullptr, mEdit = nullptr, mView = nullptr;
    jmethodID mChildCount = nullptr, mChildAt = nullptr, mHint = nullptr, mGetIme = nullptr, mSetIme = nullptr;
    jmethodID mSetId = nullptr, mNewId = nullptr, mSetDown = nullptr, mSetForward = nullptr, mToString = nullptr;

    bool      mJapanese = false;
};

} // namespace radial::android
