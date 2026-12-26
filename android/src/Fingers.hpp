// Separates the wheel's finger from the game's. Host tested.
//
// Android puts all fingers into one event, and the launcher passes on or drops events as a whole. Dropping one for the
// wheel's finger would freeze the others; passing it on would show the game a finger it must not see. So while the
// wheel owns a finger, the game is sent events of its own that contain only its fingers, starting and ending properly.
#pragma once

#include <algorithm>
#include <iterator>
#include <vector>

namespace radial::android {

struct Finger {
    int   id;
    float x, y;
    bool  ours;
    bool  seen = false; // reported in the current move event
};

struct GameTouch {
    int                 action = 0; // MotionEvent action code, without the pointer index
    int                 index  = 0; // the finger that went down or up
    std::vector<Finger> fingers;    // in id order, as Android has them
    long long           downTime = 0;
};

class Fingers {
public:
    // Call for every callback, with what was decided about it and the uptime in ms. True when `out` has to be sent to
    // the game and the original event must not reach it.
    bool update(int action, int id, float x, float y, bool ours, long long now, GameTouch& out) {
        auto const find = [&] { return std::find_if(mDown.begin(), mDown.end(), [&](Finger const& f) { return f.id == id; }); };
        switch (action) {
        case 0: // ACTION_DOWN: a new gesture
            mDown.clear();
            [[fallthrough]];
        case 5: { // ACTION_POINTER_DOWN
            if (auto const old = find(); old != mDown.end()) mDown.erase(old);
            bool const first = count(false) == 0;
            mDown.insert(std::find_if(mDown.begin(), mDown.end(), [&](Finger const& f) { return f.id > id; }), {id, x, y, ours});
            if (ours) return false;
            if (first) mDownTime = now;
            return count(true) > 0 && fill(first ? 0 : 5, id, out);
        }
        case 2: { // ACTION_MOVE: one call for each finger in the event, in any order
            auto at = find();
            if (at == mDown.end()) return false;
            if (at->seen) { // the next event already: fingers the last one did not have are gone
                std::erase_if(mDown, [](Finger const& f) { return !f.seen; });
                for (auto& f : mDown) f.seen = false;
                at = find();
            }
            at->x    = x;
            at->y    = y;
            at->seen = true;
            if (!std::all_of(mDown.begin(), mDown.end(), [](Finger const& f) { return f.seen; })) return false;
            for (auto& f : mDown) f.seen = false;
            return count(true) > 0 && count(false) > 0 && fill(2, id, out);
        }
        case 1: // ACTION_UP
        case 6: { // ACTION_POINTER_UP
            auto const at = find();
            if (at == mDown.end()) return false;
            at->x = x;
            at->y = y;
            bool const send = !at->ours && count(true) > 0 && fill(count(false) == 1 ? 1 : 6, id, out);
            mDown.erase(at);
            return send;
        }
        case 3: // ACTION_CANCEL reaches the game as it is
            mDown.clear();
            return false;
        default: return false;
        }
    }

private:
    std::ptrdiff_t count(bool ours) const {
        return std::count_if(mDown.begin(), mDown.end(), [&](Finger const& f) { return f.ours == ours; });
    }
    bool fill(int action, int id, GameTouch& out) const {
        out = {action, 0, {}, mDownTime};
        for (auto const& f : mDown) {
            if (f.ours) continue;
            if (f.id == id && action != 2) out.index = static_cast<int>(out.fingers.size());
            out.fingers.push_back(f);
        }
        return true;
    }

    std::vector<Finger> mDown; // in id order
    long long           mDownTime = 0;
};

} // namespace radial::android
