#!/bin/sh
# Host tests, then the ARM64 package. Run in android/. NDK defaults to r28c of the Android SDK.
set -e
export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=core.longpaths GIT_CONFIG_VALUE_0=true
NDK=${NDK:-$(cygpath -m "$LOCALAPPDATA/Android/Sdk/ndk/28.2.13676358")}
xmake f -P . -y -p windows -a x64 -m release -o build/host >/dev/null
xmake build -P .
build/host/windows/x64/release/AndroidLogicTests.exe --dump build/preview
xmake f -P . -y -p android -a arm64-v8a -m release --ndk="$NDK" --ndk_sdkver=28 --ndk_stdcxx=c++_shared >/dev/null
xmake build -P . -v
