// Host tests for the parts of the Android port that need neither the game nor the launcher.
// `AndroidLogicTests --dump <folder>` also writes a few screens as JSON for scripts/preview.py.
#include "Fingers.hpp"
#include "GameMemory.hpp"
#include "SettingsMenu.hpp"
#include "TouchWheel.hpp"
#include "WheelView.hpp"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <fstream>
#include <set>

using namespace radial;
using namespace radial::android;

namespace {

int checks = 0, failures = 0;
#define CHECK(x) \
    do { \
        ++checks; \
        if (!(x)) { \
            ++failures; \
            std::printf("FAILED %d: %s\n", __LINE__, #x); \
        } \
    } while (0)

constexpr float kW = 2712, kH = 1220; // Xiaomi 13T
constexpr auto  kLang = ResolvedLang::Ja;

struct Rig {
    RadialConfig     config = touchConfig(makeDefaultConfig());
    TouchSettings    touch;
    Layout           layout = computeLayout(kW, kH, config, touch);
    RadialController wheel;
    TouchWheel       fingers;
    int64_t          now     = 10000;
    bool             allowed = true;

    bool send(int action, float x, float y, int finger = 0) {
        return fingers.onTouch(action, finger, x, y, now, layout, wheel, config, kLang, [&] { return allowed; });
    }
    void wait(int ms) {
        now += ms;
        wheel.update(config, now);
    }
    // Where slot `i` of `n` is on the screen.
    std::pair<float, float> at(int i, int n, float units = 62) const {
        float const a = -1.5707963f + 6.2831853f * static_cast<float>(i) / static_cast<float>(n);
        return {layout.wheel.x + std::cos(a) * units * layout.unit, layout.wheel.y + std::sin(a) * units * layout.unit};
    }
    void tap(float x, float y) {
        send(kActionDown, x, y);
        wait(60);
        send(kActionUp, x, y);
    }
    void openWithTap() {
        tap(layout.button.x, layout.button.y);
        wait(200);
    }
    std::vector<QueuedAction> due() { return wheel.pollDueActions(now); }
};

void testHoldAndFlick() {
    Rig r;
    float const bx = r.layout.button.x, by = r.layout.button.y;
    CHECK(!r.send(kActionDown, 300, 900)); // the game's joystick
    CHECK(r.send(kActionPointerDown, bx, by, 1));
    CHECK(r.wheel.isWheelOpen() && r.fingers.holding());
    CHECK(!r.send(kActionMove, 310, 880, 0)); // still the game's
    CHECK(r.send(kActionMove, bx, by - 40, 1));
    CHECK(r.send(kActionMove, bx, by - 130, 1));
    CHECK(r.wheel.hoveredIndex() == 0);
    r.wait(100);
    CHECK(!r.send(kActionPointerUp, 310, 880, 0));
    CHECK(r.send(kActionPointerUp, bx, by - 130, 1));
    auto const due = r.due();
    CHECK(due.size() == 1 && due[0].value == "/hub" && due[0].type == ActionType::Command);
    CHECK(!r.wheel.isWheelOpen());
    CHECK(!r.send(kActionDown, 600, 600)); // nothing of ours is left on screen
}

void testReturnToCentreCancels() {
    Rig r;
    float const bx = r.layout.button.x, by = r.layout.button.y;
    r.send(kActionDown, bx, by);
    r.send(kActionMove, bx, by - 130);
    r.send(kActionMove, bx, by);
    r.wait(500);
    r.send(kActionUp, bx, by);
    CHECK(r.due().empty() && !r.wheel.isWheelOpen());
}

void testTapLatches() {
    Rig r;
    r.openWithTap();
    CHECK(r.wheel.isWheelOpen() && r.fingers.latched(r.wheel) && r.due().empty());
    r.wait(3000);
    CHECK(r.wheel.isWheelOpen());
    auto const [x, y] = r.at(2, 8);
    r.tap(x, y);
    auto const due = r.due();
    CHECK(due.size() == 1 && due[0].value == "/spawn");
    CHECK(!r.wheel.isWheelOpen());
}

void testLatchedOutsideAndHub() {
    Rig r;
    r.openWithTap();
    CHECK(!r.send(kActionDown, 200, 1100)); // walking while choosing
    CHECK(!r.send(kActionMove, 220, 1050));
    auto const [x, y] = r.at(0, 8);
    CHECK(r.send(kActionPointerDown, x, y, 1));
    CHECK(!r.send(kActionMove, 230, 1040, 0) && r.send(kActionMove, x, y, 1));
    CHECK(r.wheel.isWheelOpen());
    CHECK(r.send(kActionPointerUp, x, y, 1) && !r.wheel.isWheelOpen());
    auto const due = r.due();
    CHECK(due.size() == 1 && due[0].value == "/hub");
    CHECK(!r.send(kActionUp, 230, 1040));
    r.wait(400);
    r.openWithTap();
    r.tap(r.layout.wheel.x, r.layout.wheel.y);
    CHECK(!r.wheel.isWheelOpen() && r.due().empty());
    r.wait(400);
    r.openWithTap();
    r.tap(r.layout.button.x, r.layout.button.y); // the button closes it as well
    CHECK(!r.wheel.isWheelOpen() && r.due().empty());
}

// Plays events the way the launcher delivers them and records what the game gets to see.
struct GameSide {
    Fingers                fingers;
    std::vector<GameTouch> sent;
    std::vector<int>       original; // actions passed on unchanged
    struct P {
        int   id;
        float x, y;
        bool  ours;
    };
    void event(int action, std::vector<P> const& pointers, std::size_t index = 0) {
        bool consumed = false;
        for (std::size_t i = 0; i < pointers.size(); ++i) {
            if (action != kActionMove && action != kActionCancel && i != index) continue;
            auto const& p = pointers[i];
            GameTouch   t;
            bool const  replaced = fingers.update(action, p.id, p.x, p.y, p.ours, 777, t);
            if (replaced) sent.push_back(t);
            consumed = consumed || replaced || (p.ours && action != kActionCancel);
        }
        if (!consumed) original.push_back(action);
    }
};

void testFingers() {
    { // walking first, then the wheel
        GameSide g;
        g.event(kActionDown, {{0, 100, 900, false}});
        g.event(kActionMove, {{0, 110, 890, false}});
        g.event(kActionPointerDown, {{0, 110, 890, false}, {1, 2500, 400, true}}, 1);
        CHECK(g.sent.empty() && g.original.size() == 2);
        g.event(kActionMove, {{0, 120, 880, false}, {1, 2500, 390, true}});
        CHECK(g.sent.size() == 1 && g.sent[0].action == kActionMove && g.sent[0].fingers.size() == 1 && g.sent[0].fingers[0].x == 120);
        g.event(kActionPointerDown, {{0, 120, 880, false}, {1, 2500, 390, true}, {2, 1500, 500, false}}, 2);
        CHECK(g.sent.size() == 2 && g.sent[1].action == kActionPointerDown && g.sent[1].index == 1 && g.sent[1].fingers.size() == 2);
        g.event(kActionPointerUp, {{0, 121, 880, false}, {1, 2500, 390, true}, {2, 1500, 500, false}}, 0);
        CHECK(g.sent.size() == 3 && g.sent[2].action == kActionPointerUp && g.sent[2].index == 0 && g.sent[2].fingers.size() == 2);
        g.event(kActionPointerUp, {{1, 2500, 390, true}, {2, 1500, 500, false}}, 0);
        CHECK(g.sent.size() == 3 && g.original.size() == 2); // the wheel's finger left: nothing to tell
        g.event(kActionMove, {{2, 1510, 500, false}});
        g.event(kActionUp, {{2, 1510, 500, false}});
        CHECK(g.sent.size() == 3 && g.original.size() == 4 && g.original.back() == kActionUp);
    }
    { // the wheel first: the game's first finger has to begin a gesture, and end it when it is the last
        GameSide g;
        g.event(kActionDown, {{0, 2500, 400, true}});
        g.event(kActionMove, {{0, 2500, 390, true}});
        g.event(kActionPointerDown, {{0, 2500, 390, true}, {1, 100, 900, false}}, 1);
        CHECK(g.sent.size() == 1 && g.sent[0].action == kActionDown && g.sent[0].index == 0 && g.sent[0].fingers.size() == 1 && g.sent[0].downTime == 777);
        g.event(kActionMove, {{0, 2500, 380, true}, {1, 120, 880, false}});
        CHECK(g.sent.size() == 2 && g.sent[1].fingers[0].id == 1 && g.sent[1].fingers[0].y == 880);
        g.event(kActionPointerUp, {{0, 2500, 380, true}, {1, 125, 870, false}}, 1);
        CHECK(g.sent.size() == 3 && g.sent[2].action == kActionUp && g.sent[2].fingers[0].x == 125);
        g.event(kActionUp, {{0, 2500, 380, true}});
        CHECK(g.sent.size() == 3 && g.original.empty());
    }
    { // pointers in any order; every position is the current one, once per event
        GameSide g;
        g.event(kActionDown, {{0, 1, 1, false}});
        g.event(kActionPointerDown, {{0, 1, 1, false}, {1, 2, 2, true}}, 1);
        g.event(kActionPointerDown, {{0, 1, 1, false}, {1, 2, 2, true}, {2, 3, 3, false}}, 2);
        g.sent.clear();
        g.event(kActionMove, {{2, 30, 31, false}, {0, 10, 11, false}, {1, 20, 21, true}});
        g.event(kActionMove, {{1, 22, 23, true}, {2, 32, 33, false}, {0, 12, 13, false}});
        CHECK(g.sent.size() == 2);
        CHECK(g.sent[0].fingers[0].id == 0 && g.sent[0].fingers[0].x == 10 && g.sent[0].fingers[1].x == 30);
        CHECK(g.sent[1].fingers[0].x == 12 && g.sent[1].fingers[1].x == 32);
        // Finger 2 vanished without a word: the others go on after one event.
        g.event(kActionMove, {{0, 14, 15, false}, {1, 24, 25, true}});
        g.event(kActionMove, {{0, 16, 17, false}, {1, 26, 27, true}});
        CHECK(g.sent.size() == 3 && g.sent[2].fingers.size() == 1 && g.sent[2].fingers[0].x == 16);
        g.event(kActionCancel, {{0, 16, 17, false}, {1, 26, 27, true}});
        CHECK(g.sent.size() == 3 && g.original.back() == kActionCancel);
        g.event(kActionDown, {{0, 5, 5, false}});
        CHECK(g.original.back() == kActionDown);
    }
}

void testDragOffWheelChoosesNothing() {
    Rig r;
    r.openWithTap();
    auto const [x, y] = r.at(0, 8);
    r.send(kActionDown, x, y);
    CHECK(r.wheel.hoveredIndex() == 0);
    r.send(kActionMove, 100, 100);
    r.send(kActionUp, 100, 100);
    CHECK(r.due().empty() && r.wheel.isWheelOpen());
}

void testSubmenu() {
    Rig r; // slot 1 of the default preset is "Quick Chat"
    float const bx = r.layout.button.x, by = r.layout.button.y;
    r.send(kActionDown, bx, by);
    r.send(kActionMove, bx + 90, by - 90);
    CHECK(r.wheel.hoveredIndex() == 1);
    r.wait(100);
    r.send(kActionUp, bx + 90, by - 90); // before it opens by itself
    CHECK(r.wheel.isWheelOpen() && r.wheel.buildSnapshot(r.config, r.now).inSubmenu && r.fingers.latched(r.wheel));
    r.wait(200);
    r.tap(r.layout.wheel.x, r.layout.wheel.y); // hub: back
    CHECK(r.wheel.isWheelOpen() && !r.wheel.buildSnapshot(r.config, r.now).inSubmenu);
    r.wait(200);
    auto [x, y] = r.at(1, 8);
    r.tap(x, y);
    r.wait(200);
    std::tie(x, y) = r.at(0, 6);
    r.tap(x, y);
    auto const due = r.due();
    CHECK(due.size() == 1 && due[0].type == ActionType::Chat && due[0].value == "gg");

    Rig h; // holding: hovering opens it, and the flick goes on from there
    h.send(kActionDown, bx, by);
    h.send(kActionMove, bx + 90, by - 90);
    h.wait(400);
    CHECK(h.wheel.buildSnapshot(h.config, h.now).inSubmenu);
    h.wait(200);
    h.send(kActionMove, bx + 90, by - 220);
    h.send(kActionUp, bx + 90, by - 220);
    auto const chat = h.due();
    CHECK(chat.size() == 1 && chat[0].value == "gg");
}

// A second tap right after a submenu opened falls into the core's grace period; it must not go back or run anything.
void testImpatientTapInSubmenu() {
    Rig r;
    r.openWithTap();
    auto [x, y] = r.at(1, 8);
    r.tap(x, y);
    r.now += 10;
    std::tie(x, y) = r.at(0, 6);
    r.send(kActionDown, x, y);
    r.now += 10;
    r.send(kActionUp, x, y);
    CHECK(r.wheel.isWheelOpen() && r.wheel.buildSnapshot(r.config, r.now).inSubmenu && r.due().empty());
}

// What a finger rests on when a submenu opens by itself was not chosen.
void testSubmenuOpensUnderFinger() {
    for (int ms = 100; ms <= 2000; ms += 20) {
        Rig r;
        r.openWithTap();
        auto const [x, y] = r.at(1, 8);
        r.send(kActionDown, x, y);
        for (int t = 0; t < ms; t += 20) {
            r.wait(20);
            r.send(kActionMove, x + static_cast<float>(t / 20 % 3), y);
        }
        r.send(kActionUp, x, y);
        CHECK(r.due().empty() && r.wheel.isWheelOpen() && !r.wheel.submenuPath().empty());
        r.wait(200);
        auto const [cx, cy] = r.at(1, 6); // a tap of its own does choose
        r.tap(cx, cy);
        CHECK(r.due().size() == 1);
    }
    for (int ms = 100; ms <= 1200; ms += 10) { // holding the button: the same result whenever it is released
        Rig r;
        float const bx = r.layout.button.x, by = r.layout.button.y;
        r.send(kActionDown, bx, by);
        r.send(kActionMove, bx + 90, by - 90);
        float drift = 0;
        for (int t = 0; t < ms; t += 10) {
            r.wait(10);
            if (t > 300 && t < 440) drift += 6; // the finger is still slowing down
            r.send(kActionMove, bx + 90 + drift, by - 90 - drift);
        }
        r.send(kActionUp, bx + 90 + drift, by - 90 - drift);
        CHECK(r.due().empty() && r.wheel.isWheelOpen() && !r.wheel.submenuPath().empty());
    }
    Rig r; // choosing in the submenu and going back to the middle cancels
    float const bx = r.layout.button.x, by = r.layout.button.y;
    r.send(kActionDown, bx, by);
    r.send(kActionMove, bx + 90, by - 90);
    r.wait(400);
    r.wait(200);
    r.send(kActionMove, bx + 90, by - 250);
    CHECK(r.wheel.hoveredIndex() == 0);
    r.send(kActionMove, bx + 90, by - 140);
    CHECK(r.wheel.hoveredIndex() < 0);
    r.send(kActionUp, bx + 90, by - 140);
    CHECK(r.due().empty() && !r.wheel.isWheelOpen());
}

void testPresetArrows() {
    Rig r;
    r.openWithTap();
    r.tap(r.layout.next.x, r.layout.next.y);
    CHECK(r.wheel.activePresetIndex() == 1 && r.wheel.isWheelOpen());
    r.wait(100);
    r.tap(r.layout.previous.x, r.layout.previous.y);
    CHECK(r.wheel.activePresetIndex() == 0);
}

void testNotAllowedAndCancel() {
    Rig r;
    r.allowed = false;
    CHECK(!r.send(kActionDown, r.layout.button.x, r.layout.button.y));
    CHECK(!r.wheel.isWheelOpen());
    r.allowed = true;
    r.openWithTap();
    r.allowed = false; // the launcher's menu opened on top
    CHECK(!r.send(kActionDown, r.layout.wheel.x, r.layout.wheel.y - 200));
    CHECK(!r.wheel.isWheelOpen());
    r.allowed = true;
    r.send(kActionDown, r.layout.button.x, r.layout.button.y);
    r.send(kActionMove, r.layout.button.x, r.layout.button.y - 130);
    CHECK(!r.send(kActionCancel, r.layout.button.x, r.layout.button.y - 130));
    CHECK(!r.wheel.isWheelOpen() && r.due().empty());
    // The world was left while the finger was down: its release is still ours, and harmless.
    r.send(kActionDown, r.layout.button.x, r.layout.button.y);
    r.wheel.cancelWheel();
    CHECK(r.send(kActionUp, r.layout.button.x, r.layout.button.y));
    CHECK(!r.wheel.isWheelOpen() && r.due().empty());
}

void testPhonesIgnoreDesktopModes() {
    auto c                = makeDefaultConfig();
    c.activationMode      = ActivationMode::Toggle;
    c.holdDelayMs         = 400;
    c.executeOnRelease    = false;
    auto const t          = touchConfig(c);
    CHECK(t.activationMode == ActivationMode::Hold && t.holdDelayMs == 0 && t.executeOnRelease && t.executeOnLeftClick);
}

void testLayoutFits() {
    for (auto const& [w, h] : {std::pair{2712.0f, 1220.0f}, {1280.0f, 720.0f}, {2560.0f, 1600.0f}, {1220.0f, 2712.0f}, {800.0f, 480.0f}}) {
        for (float scale : {0.6f, 1.0f, 1.6f}) {
            for (float radius : {50.0f, 92.0f, 180.0f}) {
                auto c        = makeDefaultConfig();
                c.outerRadius = radius;
                sanitizeConfig(c);
                TouchSettings t;
                t.wheelScale = scale;
                t.buttonX    = 1;
                auto const l = computeLayout(w, h, c, t);
                CHECK(l.wheel.y - l.wheel.r >= 0 && l.captionY + 9 * l.unit <= h && l.wheel.x - l.wheel.r >= 0);
                CHECK(l.button.x + l.button.r <= w + 0.01f);
            }
        }
    }
    CHECK(!computeLayout(0, 0, makeDefaultConfig(), {}).valid());
}

void testView() {
    for (int count = 2; count <= 12; ++count) {
        Rig r;
        auto& slots = r.config.presets[0].slots;
        slots.assign(static_cast<std::size_t>(count), RadialSlot(slots[0]));
        slots[0].label = "とても長い名前の項目をここに入れてみる";
        r.openWithTap();
        auto const [x, y] = r.at(count - 1, count);
        r.send(kActionDown, x, y);
        r.wait(200);
        auto const view = buildView(r.wheel.buildSnapshot(r.config, r.now), r.layout, r.config, r.touch, {true, false, true, false}, kLang);
        CHECK(view.size() > 20 && view.size() < 1000); // the launcher refuses more than 4096
        for (auto const& p : view) {
            for (float v : {p.x, p.y, p.x2, p.y2, p.x3, p.y3, p.size}) CHECK(std::isfinite(v) && v > -9000 && v < 9000);
            if (p.kind == Primitive::Kind::Triangle) CHECK(p.color >> 24 == 255); // overlapping pieces must be opaque
            if (p.kind != Primitive::Kind::Text) continue;
            float const half = textWidth(p.text) * p.size / 2;
            CHECK(p.x - half >= 0 && p.x + half <= kW);
            if (r.layout.wheel.contains(p.x, p.y) && count > 2) CHECK(r.layout.wheel.contains(p.x - half, p.y, 20) && r.layout.wheel.contains(p.x + half, p.y, 20));
        }
    }
    CHECK(buildView({}, {}, makeDefaultConfig(), {}, {}, kLang).empty());
}

// The labels people start with must be readable in full, on the menus they are on.
void testDefaultLabelsFit() {
    auto const check = [](std::vector<RadialSlot> const& slots) {
        Rig r;
        r.config.presets[0].slots = slots;
        r.openWithTap();
        for (auto const& p : buildView(r.wheel.buildSnapshot(r.config, r.now), r.layout, r.config, r.touch, {true, false, true, false}, kLang)) {
            CHECK(p.kind != Primitive::Kind::Text || !p.text.ends_with(".."));
        }
    };
    for (auto const& preset : makeDefaultConfig().presets) {
        check(preset.slots);
        for (auto const& s : preset.slots) {
            if (s.type == ActionType::Submenu) check(s.children);
        }
    }
}

void testMenu() {
    using Result = SettingsMenu::Result;
    SettingsMenu   menu;
    auto           cfg = makeDefaultConfig();
    TouchSettings  touch;
    ServerIdentity server;
    auto const     set = [&](char const* k, std::string const& v) { return menu.apply(k, v, cfg, touch, server, kLang); };
    // The same rules as the launcher's ValidateConfigSchemaJson.
    auto const valid = [&] {
        auto const                  json = nlohmann::json::parse(menu.schema(cfg, touch, server, kLang), nullptr, false);
        static std::set<std::string> const types{"toggle", "slider_int", "slider_float", "choice", "text", "multiline_text", "button", "info", "section"};
        std::set<std::string>       ids, categories;
        if (!json.is_object() || json["version"] != 2 || json["nodes"].size() > 512) return false;
        for (auto const& c : json["categories"]) categories.insert(c["id"].get<std::string>());
        for (auto const& n : json["nodes"]) {
            if (!ids.insert(n["id"].get<std::string>()).second || !categories.contains(n["category"].get<std::string>())) return false;
            if (n["type"] == "text") return false; // Enter crashes the launcher in these
            if (!types.contains(n["type"].get<std::string>()) || n["key"].get<std::string>().empty()) return false;
            if (!n.contains("options")) continue;
            std::set<std::string> values;
            bool                  current = false;
            for (auto const& o : n["options"]) {
                if (!values.insert(o["value"].get<std::string>()).second) return false;
                current = current || o["value"] == n["current_value"];
            }
            if (!current) return false; // the page would show nothing selected
        }
        return true;
    };
    CHECK(valid());
    // Looking around is not a change; it must not write the file.
    for (auto const& [k, v] : {std::pair{"slot", "2"}, {"preset", "1"}, {"preset.servers", "0"}, {"rule", "0"}, {"file.reset", "true"}, {"slot.label", "Hub"}}) {
        set(k, v);
        CHECK(!menu.changed());
    }
    set("slot", "0");
    CHECK(set("slot.label", "ロビー") == Result::Value && cfg.presets[0].slots[0].label == "ロビー");
    CHECK(set("slot.value", "/lobby 1") == Result::Value && cfg.presets[0].slots[0].value == "/lobby 1");
    CHECK(set("slot", "1/2") == Result::Structure && valid());
    CHECK(set("slot.value", "hello") == Result::Value && cfg.presets[0].slots[1].children[2].value == "hello");
    CHECK(set("slot.earlier", "true") == Result::Structure && cfg.presets[0].slots[1].children[1].value == "hello");
    CHECK(set("slot.add", "true") == Result::Structure && cfg.presets[0].slots[1].children.size() == 7 && valid());
    CHECK(set("slot.type", "macro") == Result::Structure && valid());
    CHECK(set("slot.steps", "gg\n[250] /hub\n\n  [bad] x") == Result::Value);
    auto const& steps = cfg.presets[0].slots[1].children[2].steps;
    CHECK(steps.size() == 3 && steps[1].delayMs == 250 && steps[1].type == ActionType::Command && steps[0].type == ActionType::Chat);
    CHECK(SettingsMenu::stepsToText(steps) == "gg\n[250] /hub\n[bad] x");
    // Every step keeps its type and text when another line is edited.
    std::vector<MacroStep> const all{{ActionType::Command, "hub", 0}, {ActionType::Command, "/hub", 5}, {ActionType::Chat, "/not a command", 0},
                                     {ActionType::Chat, "[100] nice", 0}, {ActionType::Chat, "[100] nice", 30}, {ActionType::Chat, "\"hi\"", 0},
                                     {ActionType::Chat, "!/x", 0}, {ActionType::Chat, "[0] hello", 0}, {ActionType::Chat, "[-1] hello", 7}, {ActionType::Chat, "[bad] x", 0}, {ActionType::ClientCommand, "/rc status", 0}, {ActionType::ClientCommand, "foo", 9}};
    auto const read = SettingsMenu::stepsFromText(SettingsMenu::stepsToText(all));
    CHECK(read.size() == all.size());
    for (std::size_t i = 0; i < std::min(read.size(), all.size()); ++i) {
        CHECK(read[i].type == all[i].type && read[i].delayMs == all[i].delayMs);
        CHECK(read[i].value == all[i].value || read[i].value == "/" + all[i].value);
    }
    // A line that becomes a macro stays what it was: a command without its slash must not turn into chat.
    for (auto const& [type, value] : {std::pair{"command", "msg Alice hi"}, std::pair{"chat", "/not a command"}, std::pair{"client", "/rc status"}}) {
        RadialConfig one = makeDefaultConfig();
        SettingsMenu page;
        auto const   change = [&](char const* key, char const* v) { return page.apply(key, v, one, touch, server, kLang); };
        change("slot.type", "macro"); // leaves whatever the default slot is
        change("slot.type", "macro");
        auto& slot = one.presets[0].slots[0];
        slot       = RadialSlot{};
        slot.type  = *parseActionType(type);
        slot.value = value;
        CHECK(change("slot.type", "macro") == Result::Structure && slot.steps.size() == 1);
        CHECK(!slot.steps.empty() && slot.steps[0].type == *parseActionType(type) && slot.steps[0].value == value);
        auto const again = SettingsMenu::stepsFromText(SettingsMenu::stepsToText(slot.steps));
        CHECK(again.size() == 1 && again[0].type == *parseActionType(type));
    }
    // No line break is kept, and typing never rebuilds the page: without its field, Enter coming up crashes the launcher.
    set("preset.name", "Before");
    CHECK(set("preset.name", "My\nworld\r\n") == Result::Value && cfg.presets[0].name == "Myworld" && menu.changed());
    CHECK(set("preset.name", "Myworld\n") == Result::Value && !menu.changed());
    CHECK(set("preset.name", "Myworld2") == Result::Value); // typing goes on undisturbed
    CHECK(set("rule.port", "x\n") == Result::Ignored);
    CHECK(set("slot.label", "Lobby\n") == Result::Value && cfg.presets[0].slots[1].children[2].label == "Lobby");
    auto const page   = nlohmann::json::parse(menu.schema(cfg, touch, server, kLang));
    int        fields = 0;
    for (auto const& n : page["nodes"]) {
        if (n["type"] != "multiline_text" && n["type"] != "text") continue;
        CHECK(n["placeholder"].get<std::string>() == SettingsMenu::kFieldMarkUtf8 && valid());
        auto const key   = n["key"].get<std::string>();
        auto const typed = n["current_value"].get<std::string>() + "\n";
        CHECK(set("file.reset", "true") == Result::Structure); // also while a question is open
        auto const result = set(key.c_str(), typed.c_str());
        CHECK(result == Result::Value || result == Result::Ignored);
        set("auto", cfg.autoSwitchPreset ? "true" : "false");
        ++fields;
    }
    CHECK(fields >= 3);
    CHECK(set("slot.steps", "gg\n[250] /hub\n[bad] x\n") == Result::Value); // lines mean something here
    // A field must be rebuilt although the new slot looks the same to the schema.
    auto const field = [&] {
        auto const json = nlohmann::json::parse(menu.schema(cfg, touch, server, kLang));
        for (auto const& n : json["nodes"]) {
            if (n["id"] == "slot.label") return n.dump();
        }
        return std::string{};
    };
    CHECK(!field().empty() && field() != field());
    // Losing the steps has to be confirmed, and anything else takes the question back.
    CHECK(set("slot.type", "submenu") == Result::Structure && cfg.presets[0].slots[1].children[2].type == ActionType::Macro && valid());
    CHECK(set("slot.label", "x") == Result::Value);
    CHECK(set("slot.type", "submenu") == Result::Structure && cfg.presets[0].slots[1].children[2].steps.size() == 3);
    CHECK(set("slot.type", "submenu") == Result::Structure && cfg.presets[0].slots[1].children[2].children.size() == 2 && valid());
    CHECK(set("slot.type", "chat") == Result::Structure && cfg.presets[0].slots[1].children[2].type == ActionType::Chat); // untouched: no question
    CHECK(set("file.reset", "true") == Result::Structure && set("auto", "true") == Result::Structure);
    CHECK(set("file.reset", "true") == Result::Structure && valid() && set("file.reset", "true") == Result::Reset);
    CHECK(set("file.reset", "true") == Result::Structure); // asks again the next time
    CHECK(set("slot.type", "submenu") == Result::Structure);
    CHECK(set("slot", "99/99/99") == Result::Structure && valid());
    CHECK(set("slot", "") == Result::Structure && valid());
    for (int i = 0; i < 20; ++i) set("slot.delete", "true");
    CHECK(cfg.presets[0].slots.size() == 2 && valid()); // the minimum
    for (int i = 0; i < 20; ++i) set("slot.add", "true");
    CHECK(cfg.presets[0].slots.size() == static_cast<std::size_t>(kMaxSlotsPerMenu) && valid());

    server.inWorld = true;
    server.isLocal = false;
    server.host    = "play.example.net";
    server.port    = 19132;
    CHECK(set("preset.add", "true") == Result::Structure && cfg.presets.size() == 5 && valid());
    CHECK(set("rule.here", "true") == Result::MatchPreset && cfg.presets[4].serverRules.size() == 1);
    CHECK(matchPresetForServer(cfg, server).presetIndex == 4 && valid());
    CHECK(set("rule.port", "99999") == Result::Ignored && set("rule.port", "") == Result::Value);
    CHECK(set("rule.delete", "true") == Result::Structure && cfg.presets[4].serverRules.empty() && valid());
    server.host = "";
    CHECK(set("rule.here", "true") == Result::Structure && cfg.presets[4].serverRules.empty()); // would match everything
    CHECK(!menu.changed());
    server.worldName = "Friend's world"; // a friend's world: neither an address nor a server name
    CHECK(set("rule.here", "true") == Result::MatchPreset && menu.changed() && matchPresetForServer(cfg, server).presetIndex == 4);
    CHECK(set("rule.delete", "true") == Result::Structure);
    server.serverName = "Some server";
    CHECK(set("rule.here", "true") == Result::MatchPreset && matchPresetForServer(cfg, server).presetIndex == 4);
    CHECK(set("rule.delete", "true") == Result::Structure);
    CHECK(set("preset.default", "true") == Result::Structure && cfg.defaultPresetId == cfg.presets[4].id);
    for (int i = 0; i < 9; ++i) set("preset.delete", "true");
    CHECK(cfg.presets.size() == 1 && cfg.defaultPresetId == cfg.presets[0].id && valid());

    { // the largest menu tree the file format allows
        auto big = makeDefaultConfig();
        auto fill = [](auto&& self, std::vector<RadialSlot>& slots, int depth) -> void {
            slots.assign(static_cast<std::size_t>(kMaxSlotsPerMenu), RadialSlot{"x", "", ActionType::Command, "/x"});
            if (depth == 3) return;
            for (auto& s : slots) {
                s.type = ActionType::Submenu;
                self(self, s.children, depth + 1);
            }
        };
        fill(fill, big.presets[0].slots, 0);
        std::swap(cfg, big);
        set("preset", "0");
        for (char const* path : {"0", "3/4", "11/11/11", "5/6/7/8"}) {
            CHECK(set("slot", path) == Result::Structure && valid());
            auto const  json  = nlohmann::json::parse(menu.schema(cfg, touch, server, kLang));
            std::size_t count = 0;
            for (auto const& n : json["nodes"]) count += n.contains("options") ? n["options"].size() : 0;
            CHECK(count < 2048);
            for (auto const& n : json["nodes"]) CHECK(n["id"] != "slot" || n["current_value"] == path);
        }
        std::swap(cfg, big);
        set("preset", "0");
    }

    { // editing a preset and using it are two things, and the page offers both
        auto const has = [&](char const* id) {
            auto const json = nlohmann::json::parse(menu.schema(cfg, touch, server, kLang));
            return std::any_of(json["nodes"].begin(), json["nodes"].end(), [&](auto const& n) { return n["id"] == id; });
        };
        cfg = makeDefaultConfig();
        menu.setInUse(0);
        CHECK(set("preset", "3") == Result::Structure && menu.selected() == 3 && has("preset.use") && valid());
        CHECK(set("preset.use", "true") == Result::UsePreset && !menu.changed());
        menu.setInUse(3);
        CHECK(!has("preset.use") && set("preset.match", "true") == Result::MatchPreset);
        // A rule made for this place wins over the preset that was picked by hand.
        Rig            r;
        ServerIdentity home;
        home.inWorld   = true;
        home.worldName = "Home";
        r.wheel.updateServerIdentity(home, cfg, r.now);
        r.wheel.selectPreset(1, cfg, r.now, true);
        server = home;
        set("preset.servers", "2");
        CHECK(set("rule.here", "true") == Result::MatchPreset);
        r.wheel.setConfig(cfg, r.now);
        r.wheel.selectPreset(-1, cfg, r.now, false);
        CHECK(r.wheel.activePresetIndex() == 2 && !r.wheel.isManualOverride());
    }

    CHECK(set("button.size", "999") == Result::Value && touch.buttonSize == 40.0f);
    CHECK(set("button.size", "nan") == Result::Ignored && set("wheel.font", "abc") == Result::Ignored);
    CHECK(set("wheel.submenu", "0") == Result::Value && cfg.submenuHoverMs == 0);
    CHECK(cfg.allowChat); // on unless turned off
    CHECK(set("chat", "false") == Result::Structure && !cfg.allowChat && menu.changed() && valid());
    CHECK(set("chat", "true") == Result::Structure && cfg.allowChat && valid());
    CHECK(set("auto", "false") == Result::Value && !cfg.autoSwitchPreset);
    CHECK(set("no.such.key", "1") == Result::Ignored);
    CHECK(set("language", "en") == Result::Structure && cfg.language == UiLanguage::En);
    // What the menu produces survives the shared file format.
    RadialConfig back;
    CHECK(parseConfigJson(serializeConfigJson(cfg), back) && serializeConfigJson(back) == serializeConfigJson(cfg));
}

// A libc++ string as the game lays it out.
void putString(std::byte* at, std::string const& s, bool heap) {
    std::memset(at, 0, 24);
    if (!heap) {
        at[0] = static_cast<std::byte>(s.size() * 2);
        std::memcpy(at + 1, s.data(), s.size());
        return;
    }
    std::uint64_t const capacity = 64 | 1, size = s.size();
    char const* const   data     = s.data();
    std::memcpy(at, &capacity, 8);
    std::memcpy(at + 8, &size, 8);
    std::memcpy(at + 16, &data, 8);
}

void testConnection() {
    alignas(8) std::byte info[0x288]{};
    ConnectionInfo out;
    CHECK(!readConnection(info, out)); // empty optional
    std::string const url = "geo.hivebedrock.network.example";
    info[0x280]           = std::byte{1};
    field<std::int16_t>(info, 0) = 1;
    putString(info + 0x20, "203.0.113.7", false);
    putString(info + 0x38, url, true);
    putString(info + 0x68, "The Hive", false);
    field<std::int32_t>(info, 0x84) = 19132;
    CHECK(readConnection(info, out) && out.hostIp == "203.0.113.7" && out.url == url && out.serverName == "The Hive" && out.port == 19132 && out.type == 1);
    field<std::uint64_t>(info, 0x40) = 1u << 30; // absurd size
    CHECK(!readConnection(info, out));
    putString(info + 0x38, url, true);
    field<std::uint64_t>(info, 0x48) = 8; // bad pointer
    CHECK(!readConnection(info, out));
    putString(info + 0x38, "", false);
    info[0x280] = std::byte{7}; // not a bool
    CHECK(!readConnection(info, out));
    CHECK(!readConnection(nullptr, out));
}

void testFiles() {
    auto const folder = std::filesystem::temp_directory_path() / "radial-android-test";
    std::filesystem::remove_all(folder);
    TouchSettings t;
    t.buttonX = 0.25f;
    TouchSettings back;
    CHECK(saveTouchSettings(folder / "touch.json", t) && loadTouchSettings(folder / "touch.json", back) && back == t);
    std::ofstream(folder / "touch.json") << "{\"buttonX\": \"x\", \"buttonSize\": 1e9";
    CHECK(!loadTouchSettings(folder / "touch.json", back) && back == t);
    CHECK(!loadTouchSettings(folder / "missing.json", back) && back == t);
    std::filesystem::remove_all(folder);
}

// Kana and kanji are three-byte UTF-8 sequences that start with E3 to E9.
bool hasJapanese(std::string_view text) {
    return std::any_of(text.begin(), text.end(), [](char c) { auto const u = static_cast<unsigned char>(c); return u >= 0xE3 && u <= 0xE9; });
}

void testEnglish() {
    CHECK(hasJapanese("閉じる") && !hasJapanese("Close"));
    RadialConfig   cfg = makeDefaultConfig();
    TouchSettings  touch;
    ServerIdentity server;
    SettingsMenu   menu;
    auto const     clean = [&] {
        auto page = nlohmann::json::parse(menu.schema(cfg, touch, server, ResolvedLang::En));
        for (auto& n : page["nodes"]) {
            if (n["id"] == "language") n.erase("options"); // languages are listed under their own names
        }
        return !hasJapanese(page.dump());
    };
    auto const set = [&](char const* key, char const* value) { menu.apply(key, value, cfg, touch, server, ResolvedLang::En); };
    for (std::size_t p = 0; p < cfg.presets.size(); ++p) {
        set("preset", std::to_string(p).c_str());
        for (std::size_t i = 0; i < cfg.presets[p].slots.size(); ++i) {
            set("slot", std::to_string(i).c_str());
            CHECK(clean());
        }
    }
    set("preset.add", "true");
    set("rule.add", "true");
    set("chat", "false");
    for (char const* type : {"chat", "client_command", "macro", "submenu", "submenu", "macro", "macro"}) { // with its questions
        set("slot.type", type);
        CHECK(clean());
    }
    set("file.reset", "true");
    CHECK(clean());

    Rig r;
    r.openWithTap();
    CHECK(r.wheel.isWheelOpen());
    for (bool const chat : {true, false}) {
        r.config.allowChat = chat;
        for (ViewState const state : {ViewState{true, true, false, true}, ViewState{true, false, true, false}}) {
            for (auto const& p : buildView(r.wheel.buildSnapshot(r.config, r.now), r.layout, r.config, r.touch, state, ResolvedLang::En)) {
                CHECK(!hasJapanese(p.text));
            }
        }
    }
}

void dump(std::filesystem::path const& file, Rig& r, bool toast = false) {
    r.wait(200);
    if (toast) r.wheel.showToast("プリセット: The Hive（自動）", r.now, 2000);
    ViewState const state{true, r.fingers.holding(), r.fingers.latched(r.wheel), r.fingers.holding()};
    auto            out = nlohmann::json::array();
    for (auto const& p : buildView(r.wheel.buildSnapshot(r.config, r.now), r.layout, r.config, r.touch, state, kLang)) {
        out.push_back({static_cast<int>(p.kind), p.x, p.y, p.x2, p.y2, p.x3, p.y3, p.size, p.color, p.text});
    }
    std::ofstream(file, std::ios::binary) << out.dump();
}

void dumpAll(std::filesystem::path const& folder) {
    std::filesystem::create_directories(folder);
    {
        Rig r;
        dump(folder / "idle.json", r, true);
        r.send(kActionDown, r.layout.button.x, r.layout.button.y);
        r.send(kActionMove, r.layout.button.x + 5, r.layout.button.y - 130);
        dump(folder / "hold.json", r);
    }
    {
        Rig r;
        r.openWithTap();
        dump(folder / "latched.json", r);
        auto const [x, y] = r.at(1, 8);
        r.tap(x, y);
        dump(folder / "submenu.json", r);
        r.config.allowChat = false;
        dump(folder / "submenu_off.json", r);
    }
    {
        Rig r;
        auto& slots = r.config.presets[0].slots;
        slots.resize(12, RadialSlot(slots[0]));
        slots[10].label = "ゲームモード切替";
        slots[3].label  = "テレポート";
        r.openWithTap();
        auto const [x, y] = r.at(3, 12);
        r.send(kActionDown, x, y);
        dump(folder / "twelve.json", r);
    }
    {
        Rig r;
        r.wheel.selectPreset(3, r.config, r.now, true, kLang);
        r.openWithTap();
        dump(folder / "local.json", r);
    }
}

} // namespace

int main(int argc, char** argv) {
    testHoldAndFlick();
    testReturnToCentreCancels();
    testTapLatches();
    testLatchedOutsideAndHub();
    testFingers();
    testEnglish();
    testDragOffWheelChoosesNothing();
    testSubmenu();
    testImpatientTapInSubmenu();
    testSubmenuOpensUnderFinger();
    testPresetArrows();
    testNotAllowedAndCancel();
    testPhonesIgnoreDesktopModes();
    testLayoutFits();
    testView();
    testDefaultLabelsFit();
    testMenu();
    testConnection();
    testFiles();
    if (argc == 3 && std::string_view(argv[1]) == "--dump") dumpAll(argv[2]);
    std::printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
