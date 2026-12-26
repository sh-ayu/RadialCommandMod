#include "LauncherState.hpp"

#include "Log.hpp"
#include "SettingsMenu.hpp"

#include <android/looper.h>
#include <dlfcn.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <string_view>

namespace radial::android {
namespace {

class Env {
public:
    explicit Env(JavaVM* vm) : mVm(vm) {
        if (vm && vm->GetEnv(reinterpret_cast<void**>(&mEnv), JNI_VERSION_1_6) == JNI_EDETACHED) {
            mAttached = vm->AttachCurrentThread(&mEnv, nullptr) == JNI_OK;
            if (!mAttached) mEnv = nullptr;
        }
        if (mEnv && mEnv->PushLocalFrame(64) != JNI_OK) {
            mEnv->ExceptionClear();
            release();
        }
    }
    ~Env() {
        if (!mEnv) return;
        if (mEnv->ExceptionCheck()) mEnv->ExceptionClear();
        mEnv->PopLocalFrame(nullptr);
        release();
    }
    Env(Env const&)            = delete;
    Env& operator=(Env const&) = delete;
    explicit operator bool() const noexcept { return mEnv != nullptr; }
    JNIEnv* operator->() const noexcept { return mEnv; }
    bool    failed() const {
        if (!mEnv->ExceptionCheck()) return false;
        mEnv->ExceptionClear();
        return true;
    }

private:
    void release() {
        if (mAttached) mVm->DetachCurrentThread();
        mAttached = false;
        mEnv      = nullptr;
    }
    JavaVM* mVm;
    JNIEnv* mEnv      = nullptr;
    bool    mAttached = false;
};

} // namespace

bool LauncherState::init(JavaVM* vm) {
    mVm = vm;
    if (void* const library = dlopen("libpreloader.so", RTLD_NOW | RTLD_NOLOAD)) {
        auto const find = [&](char const* name) { return reinterpret_cast<Flag>(dlsym(library, name)); };
        mHud   = find("Java_org_levimc_launcher_preloader_PreloaderInput_nativeIsHudScreenOpen");
        mMenu  = find("Java_org_levimc_launcher_preloader_PreloaderInput_nativeIsShowingMenu");
        mPause = find("Java_org_levimc_launcher_preloader_PreloaderInput_nativeIsPauseMenuOpen");
        dlclose(library); // stays loaded: this library links against it
    }
    if (!mHud || !mMenu || !mPause) return false;

    Env env(vm);
    if (!env) return false;
    if (jclass const locale = env->FindClass("java/util/Locale")) {
        auto const    get      = env->GetStaticMethodID(locale, "getDefault", "()Ljava/util/Locale;");
        auto const    language = get ? env->GetMethodID(locale, "getLanguage", "()Ljava/lang/String;") : nullptr;
        jobject const current  = language ? env->CallStaticObjectMethod(locale, get) : nullptr;
        auto const    text     = current ? static_cast<jstring>(env->CallObjectMethod(current, language)) : nullptr;
        if (!env.failed() && text) {
            if (char const* const s = env->GetStringUTFChars(text, nullptr)) {
                mJapanese = std::string_view(s) == "ja";
                env->ReleaseStringUTFChars(text, s);
            }
        }
    }
    env.failed();
    if (jclass const manager = env->FindClass("org/levimc/launcher/core/mods/inbuilt/overlay/InbuiltOverlayManager")) {
        auto const instance =
            env->GetStaticMethodID(manager, "getInstance", "()Lorg/levimc/launcher/core/mods/inbuilt/overlay/InbuiltOverlayManager;");
        auto const showing = instance ? env->GetMethodID(manager, "isModMenuShowing", "()Z") : nullptr;
        auto const editing = showing ? env->GetFieldID(manager, "hudEditorMode", "Z") : nullptr;
        if (editing) {
            mInstance = instance;
            mShowing  = showing;
            mEditing  = editing;
            mManager  = static_cast<jclass>(env->NewGlobalRef(manager));
            if (!env.failed() && mManager) mActivity = env->GetFieldID(manager, "activity", "Landroid/app/Activity;");
        }
    }
    env.failed();
    if (mManager) {
        mOverlay          = env->GetFieldID(mManager, "hudOverlay", "Lorg/levimc/launcher/core/mods/inbuilt/overlay/HudOverlay;");
        jclass const view = mOverlay ? env->FindClass("android/view/View") : nullptr;
        mVisibility       = view ? env->GetMethodID(view, "getVisibility", "()I") : nullptr;
        env.failed();
    }
    if (mActivity) {
        bool ok = true;
        // Each lookup only runs while the ones before it succeeded: no JNI call may follow a pending exception.
        auto const cls = [&](char const* name) {
            jclass const c      = ok ? env->FindClass(name) : nullptr;
            auto const   global = c ? static_cast<jclass>(env->NewGlobalRef(c)) : nullptr;
            ok                  = global != nullptr && !env.failed();
            return global;
        };
        auto const method = [&](jclass c, char const* name, char const* type, bool isStatic = false) {
            jmethodID const m = !ok ? nullptr : isStatic ? env->GetStaticMethodID(c, name, type) : env->GetMethodID(c, name, type);
            ok                = m != nullptr;
            return m;
        };
        auto const member = [&](jclass c, char const* name, char const* type) {
            jfieldID const f = ok ? env->GetFieldID(c, name, type) : nullptr;
            ok               = f != nullptr;
            return f;
        };
        mActivityClass = cls("org/levimc/launcher/core/minecraft/MinecraftActivity");
        mEvent         = cls("android/view/MotionEvent");
        mProperties    = cls("android/view/MotionEvent$PointerProperties");
        mCoords        = cls("android/view/MotionEvent$PointerCoords");
        mObtain        = method(mEvent, "obtain",
                                "(JJII[Landroid/view/MotionEvent$PointerProperties;[Landroid/view/MotionEvent$PointerCoords;IIFFIIII)"
                                "Landroid/view/MotionEvent;", true);
        mRecycle       = method(mEvent, "recycle", "()V");
        mNewProperties = method(mProperties, "<init>", "()V");
        mNewCoords     = method(mCoords, "<init>", "()V");
        mId            = member(mProperties, "id", "I");
        mTool          = member(mProperties, "toolType", "I");
        mX             = member(mCoords, "x", "F");
        mY             = member(mCoords, "y", "F");
        mPressure      = member(mCoords, "pressure", "F");
        mSize          = member(mCoords, "size", "F");
        mDispatch      = method(mActivityClass, "dispatchTouchEventToGame", "(Landroid/view/MotionEvent;)Z");
        env.failed();
        if (!mDispatch) {
            for (auto* const c : {&mActivityClass, &mEvent, &mProperties, &mCoords}) {
                if (*c) env->DeleteGlobalRef(*c);
                *c = nullptr;
            }
        }
    }
    if (mManager) initFields(env.operator->());
    if (mWake < 0) RADIAL_LOG(WARN, "the settings page's text fields cannot be looked after");
    if (!mDispatch) RADIAL_LOG(WARN, "other fingers cannot move while the wheel is held");
    if (!mManager) RADIAL_LOG(WARN, "the launcher's menu state is not available");
    return true;
}

void LauncherState::initFields(JNIEnv* env) {
    if (gettid() != getpid()) return; // only the UI thread may touch views, and this is how to get back to it
    ALooper* const looper = ALooper_forThread();
    if (!looper) return;
    bool       ok  = true; // no JNI call may follow a pending exception
    auto const cls = [&](char const* name) {
        jclass const c      = ok ? env->FindClass(name) : nullptr;
        auto const   global = c ? static_cast<jclass>(env->NewGlobalRef(c)) : nullptr;
        if (c) env->DeleteLocalRef(c);
        ok = global != nullptr;
        return global;
    };
    auto const method = [&](jclass c, char const* name, char const* type) {
        jmethodID const m = ok ? env->GetMethodID(c, name, type) : nullptr;
        ok                = m != nullptr;
        return m;
    };
    auto const member = [&](jclass c, char const* name, char const* type) {
        jfieldID const f = ok ? env->GetFieldID(c, name, type) : nullptr;
        ok               = f != nullptr;
        return f;
    };
    mMenuOverlay         = member(mManager, "modMenuOverlay", "Lorg/levimc/launcher/core/mods/inbuilt/overlay/ModMenuOverlay;");
    jclass const overlay = ok ? env->FindClass("org/levimc/launcher/core/mods/inbuilt/overlay/ModMenuOverlay") : nullptr;
    ok                   = overlay != nullptr;
    mMenuView            = member(overlay, "overlayView", "Landroid/view/View;");
    mGroup               = cls("android/view/ViewGroup");
    mEdit                = cls("android/widget/EditText");
    mView                = cls("android/view/View");
    mChildCount          = method(mGroup, "getChildCount", "()I");
    mChildAt             = method(mGroup, "getChildAt", "(I)Landroid/view/View;");
    mHint                = method(mEdit, "getHint", "()Ljava/lang/CharSequence;");
    mGetIme              = method(mEdit, "getImeOptions", "()I");
    mSetIme              = method(mEdit, "setImeOptions", "(I)V");
    mSetId               = method(mView, "setId", "(I)V");
    mSetDown             = method(mView, "setNextFocusDownId", "(I)V");
    mSetForward          = method(mView, "setNextFocusForwardId", "(I)V");
    mNewId               = ok ? env->GetStaticMethodID(mView, "generateViewId", "()I") : nullptr;
    ok                   = mNewId != nullptr;
    jclass const object  = ok ? env->FindClass("java/lang/Object") : nullptr;
    ok                   = object != nullptr;
    mToString            = method(object, "toString", "()Ljava/lang/String;");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (!ok) return;
    int const fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (fd < 0) return;
    // This object and the library stay for as long as the process.
    if (ALooper_addFd(looper, fd, ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, onWake, this) == 1) mWake = fd;
    else close(fd);
}

void LauncherState::tendFields() const noexcept {
    if (mWake >= 0) eventfd_write(mWake, 1);
}

int LauncherState::onWake(int fd, int, void* self) {
    eventfd_t count;
    eventfd_read(fd, &count);
    if (int const fields = static_cast<LauncherState const*>(self)->tendFieldsNow()) RADIAL_LOG(INFO, "looked after %d text field(s)", fields);
    return 1; // keep listening
}

int LauncherState::tendFieldsNow() const {
    Env env(mVm);
    if (!env) return 0;
    jobject const manager = env->CallStaticObjectMethod(mManager, mInstance);
    if (env.failed() || !manager) return 0;
    if (!env->CallBooleanMethod(manager, mShowing) || env.failed()) return 0;
    jobject const overlay = env->GetObjectField(manager, mMenuOverlay);
    jobject const root    = overlay ? env->GetObjectField(overlay, mMenuView) : nullptr;
    int const     fields  = root ? tendFieldsIn(env.operator->(), root, 0) : 0;
    env.failed();
    return fields;
}

int LauncherState::tendFieldsIn(JNIEnv* env, jobject view, int depth) const {
    if (env->IsInstanceOf(view, mEdit)) {
        constexpr jint kDone = 6; // EditorInfo.IME_ACTION_DONE
        if (env->CallIntMethod(view, mGetIme) == kDone) return 0;
        jobject const hint = env->ExceptionCheck() ? nullptr : env->CallObjectMethod(view, mHint);
        if (env->ExceptionCheck() || !hint) return 0;
        auto const text = static_cast<jstring>(env->CallObjectMethod(hint, mToString));
        env->DeleteLocalRef(hint);
        if (env->ExceptionCheck() || !text) return 0;
        constexpr std::u16string_view mark   = SettingsMenu::kFieldMark;
        jchar                         chars[mark.size()];
        bool                          ours   = env->GetStringLength(text) == static_cast<jsize>(mark.size());
        if (ours) {
            env->GetStringRegion(text, 0, static_cast<jsize>(mark.size()), chars);
            for (std::size_t i = 0; i < mark.size(); ++i) ours = ours && chars[i] == mark[i];
        }
        env->DeleteLocalRef(text);
        if (!ours) return 0; // other mods' fields and the launcher's own are left alone
        // Should Enter still arrive as a key, the next field is this one, which has the focus and can keep it.
        jint const id = env->CallStaticIntMethod(mView, mNewId);
        if (env->ExceptionCheck()) return 0;
        env->CallVoidMethod(view, mSetId, id);
        if (!env->ExceptionCheck()) env->CallVoidMethod(view, mSetDown, id);
        if (!env->ExceptionCheck()) env->CallVoidMethod(view, mSetForward, id);
        if (!env->ExceptionCheck()) env->CallVoidMethod(view, mSetIme, kDone);
        return env->ExceptionCheck() ? 0 : 1;
    }
    if (depth >= 40 || !env->IsInstanceOf(view, mGroup)) return 0;
    int        fields = 0;
    jint const count  = env->CallIntMethod(view, mChildCount);
    for (jint i = 0; i < count && !env->ExceptionCheck(); ++i) {
        jobject const child = env->CallObjectMethod(view, mChildAt, i);
        if (env->ExceptionCheck() || !child) break;
        fields += tendFieldsIn(env, child, depth + 1);
        env->DeleteLocalRef(child);
    }
    return fields;
}

bool LauncherState::hudVisible() const noexcept {
    return mHud && mHud(nullptr, nullptr) && !mMenu(nullptr, nullptr) && !mPause(nullptr, nullptr);
}

std::optional<bool> LauncherState::menuInUse() const {
    if (!mManager) return std::nullopt;
    Env env(mVm);
    if (!env) return std::nullopt;
    jobject const manager = env->CallStaticObjectMethod(mManager, mInstance);
    if (env.failed() || !manager) return std::nullopt;
    bool const showing = env->CallBooleanMethod(manager, mShowing);
    if (env.failed()) return std::nullopt;
    return showing || env->GetBooleanField(manager, mEditing);
}

bool LauncherState::overlayVisible() const {
    if (!mVisibility) return true;
    Env env(mVm);
    if (!env) return true;
    jobject const manager = env->CallStaticObjectMethod(mManager, mInstance);
    if (env.failed() || !manager) return true;
    jobject const overlay = env->GetObjectField(manager, mOverlay);
    if (!overlay) return false;
    jint const visibility = env->CallIntMethod(overlay, mVisibility);
    return env.failed() || visibility == 0; // View.VISIBLE
}

bool LauncherState::touchGame(GameTouch const& touch) const {
    auto const& fingers = touch.fingers;
    if (!mDispatch || fingers.empty()) return false;
    Env env(mVm);
    if (!env || env->EnsureLocalCapacity(static_cast<jint>(fingers.size()) * 2 + 16) != JNI_OK) return false;
    jobject const manager  = env->CallStaticObjectMethod(mManager, mInstance);
    if (env.failed() || !manager) return false;
    jobject const activity = env->GetObjectField(manager, mActivity);
    if (!activity || !env->IsInstanceOf(activity, mActivityClass)) return false;
    auto const count      = static_cast<jsize>(fingers.size());
    auto const properties = env->NewObjectArray(count, mProperties, nullptr);
    if (env.failed() || !properties) return false;
    auto const coords = env->NewObjectArray(count, mCoords, nullptr);
    if (env.failed() || !coords) return false;
    for (jsize i = 0; i < count; ++i) {
        auto const&   f = fingers[static_cast<std::size_t>(i)];
        jobject const p = env->NewObject(mProperties, mNewProperties);
        if (env.failed() || !p) return false;
        jobject const c = env->NewObject(mCoords, mNewCoords);
        if (env.failed() || !c) return false;
        env->SetIntField(p, mId, f.id);
        env->SetIntField(p, mTool, 1); // TOOL_TYPE_FINGER
        env->SetFloatField(c, mX, f.x);
        env->SetFloatField(c, mY, f.y);
        env->SetFloatField(c, mPressure, 1.0f);
        env->SetFloatField(c, mSize, 1.0f);
        env->SetObjectArrayElement(properties, i, p);
        env->SetObjectArrayElement(coords, i, c);
    }
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t); // SystemClock.uptimeMillis()
    jlong const   now   = static_cast<jlong>(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
    jobject const event = env->CallStaticObjectMethod(
        mEvent, mObtain, touch.downTime ? jlong{touch.downTime} : now, now, jint{touch.action | touch.index << 8}, jint{count}, properties, coords, jint{0}, jint{0}, 1.0, 1.0, jint{0}, jint{0}, jint{0x1002}, jint{0}
    ); // SOURCE_TOUCHSCREEN
    if (env.failed() || !event) return false;
    env->CallBooleanMethod(activity, mDispatch, event);
    bool const sent = !env.failed();
    env->CallVoidMethod(event, mRecycle);
    return sent;
}

} // namespace radial::android
