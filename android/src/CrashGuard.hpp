// If the game dies while the mod touches it for the first time, the next start leaves the mod off once. Host tested.
#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace radial::android {

class CrashGuard {
public:
    static constexpr int64_t kWatchMs = 8000;

    // True when the previous run ended while it was being watched. Clears the mark, so only one start is skipped.
    bool tripped(std::filesystem::path file) {
        mFile = std::move(file);
        std::error_code ec;
        bool const      found = std::filesystem::exists(mFile, ec);
        if (found) std::filesystem::remove(mFile, ec);
        return found;
    }
    void watch(int64_t now) {
        std::lock_guard lock(mMutex);
        if (mUntil == 0) std::ofstream(mFile, std::ios::trunc) << "The game ended while RadialCommandMod was starting.\n";
        mUntil = now + kWatchMs;
    }
    void tick(int64_t now) {
        std::lock_guard lock(mMutex);
        if (mUntil != 0 && now >= mUntil) remove();
    }
    void clear() {
        std::lock_guard lock(mMutex);
        remove();
    }

private:
    void remove() {
        if (mUntil == 0) return;
        mUntil = 0;
        std::error_code ec;
        std::filesystem::remove(mFile, ec);
    }

    std::mutex            mMutex; // the game thread watches, stopping the mod clears
    std::filesystem::path mFile;
    int64_t               mUntil = 0;
};

} // namespace radial::android
