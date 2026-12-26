#include "SettingsMenu.hpp"

#include "core/EditorModel.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <optional>

namespace radial::android {
namespace {

using Json   = nlohmann::ordered_json;
using Result = SettingsMenu::Result;

std::string number(float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(v));
    return buf;
}

std::optional<float> parseFloat(std::string_view s) {
    std::string const owned(s);
    char*             end = nullptr;
    float const       v   = std::strtof(owned.c_str(), &end);
    if (end == owned.c_str() || *end || !std::isfinite(v)) return std::nullopt;
    return v;
}

std::optional<int> parseInt(std::string_view s) {
    int        v = 0;
    auto const r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size()) return std::nullopt;
    return v;
}

std::string pathText(std::vector<int> const& path) {
    std::string out;
    for (int i : path) out += (out.empty() ? "" : "/") + std::to_string(i);
    return out;
}

std::vector<int> parsePath(std::string_view s) {
    std::vector<int> out;
    while (!s.empty()) {
        auto const cut  = s.find('/');
        auto const part = parseInt(s.substr(0, cut));
        if (!part || *part < 0) return {};
        out.push_back(*part);
        if (cut == std::string_view::npos) break;
        s.remove_prefix(cut + 1);
    }
    return out;
}

RadialSlot newSlot(bool ja) {
    RadialSlot s;
    s.label = ja ? "新しい項目" : "New slot";
    s.value = "/";
    return s;
}

// Changing one of these must never rebuild the page. The value arrives while Enter is still down; without its field the
// focus goes to the Mod Menu's search box, and Enter coming up there crashes LeviLauncher 1.7.8.
bool isTextField(std::string_view key) {
    return key == "slot.label" || key == "slot.value" || key == "slot.steps" || key == "preset.name" || key == "rule.host"
        || key == "rule.name" || key == "rule.world" || key == "rule.port" || key == "rule.priority";
}

bool hasContents(RadialSlot const& s) {
    if (s.type == ActionType::Macro) return !s.steps.empty();
    return s.type == ActionType::Submenu && std::any_of(s.children.begin(), s.children.end(), [](RadialSlot const& c) {
        return c.value != "/" || c.type != ActionType::Command; // not as newSlot() makes them
    });
}

std::size_t countSlots(std::vector<RadialSlot> const& slots) {
    std::size_t n = slots.size();
    for (auto const& s : slots) {
        if (s.type == ActionType::Submenu) n += countSlots(s.children);
    }
    return n;
}

// Slots of a menu and its submenus, in reading order.
void listSlots(std::vector<RadialSlot> const& slots, std::vector<int>& path, std::string const& prefix, Json& out) {
    for (std::size_t i = 0; i < slots.size(); ++i) {
        path.push_back(static_cast<int>(i));
        std::string const place = prefix + std::to_string(i + 1);
        out.push_back({{"value", pathText(path)}, {"label", place + ". " + slots[i].label}});
        if (slots[i].type == ActionType::Submenu) listSlots(slots[i].children, path, place + "-", out);
        path.pop_back();
    }
}

class Page {
public:
    explicit Page(bool ja) : mJa(ja) {}
    Json nodes = Json::array();

    char const* t(char const* ja, char const* en) const noexcept { return mJa ? ja : en; }
    void        category(char const* id) { mCategory = id; }

    Json& node(char const* type, std::string key, std::string title, std::string description = {}) {
        Json n{{"id", key}, {"key", key}, {"category", mCategory}, {"type", type}, {"title", std::move(title)}};
        if (!description.empty()) n["description"] = std::move(description);
        nodes.push_back(std::move(n));
        return nodes.back();
    }
    void section(char const* id, std::string title, std::string description = {}) { node("section", id, std::move(title), std::move(description)); }
    void info(char const* id, std::string title, std::string description) { node("info", id, std::move(title), std::move(description)); }
    void button(char const* key, std::string title) { node("button", key, std::move(title)); }
    void toggle(char const* key, std::string title, bool value, std::string description = {}) {
        node("toggle", key, std::move(title), std::move(description))["current_value"] = value ? "true" : "false";
    }
    void slider(char const* key, std::string title, float value, float lo, float hi, float step, char const* unit = "") {
        auto& n            = node("slider_float", key, std::move(title));
        n["current_value"] = number(value);
        n["min_value"]     = number(lo);
        n["max_value"]     = number(hi);
        n["step"]          = number(step);
        n["unit"]          = unit;
    }
    void integer(char const* key, std::string title, int value, int lo, int hi, int step, char const* unit, std::string description = {}) {
        auto& n            = node("slider_int", key, std::move(title), std::move(description));
        n["current_value"] = std::to_string(value);
        n["min_value"]     = std::to_string(lo);
        n["max_value"]     = std::to_string(hi);
        n["step"]          = std::to_string(step);
        n["unit"]          = unit;
    }
    // Always "multiline_text": in a "text" field, Enter makes LeviLauncher 1.7.8 look for the next field to focus and
    // crash ("focus search returned a view that wasn't able to take focus!").
    void text(char const* key, std::string title, std::string const& value, int maxLength, std::string description = {}) {
        auto& n            = node("multiline_text", key, std::move(title), std::move(description));
        n["current_value"] = value;
        n["placeholder"]   = SettingsMenu::kFieldMarkUtf8;
        n["max_length"]    = maxLength + 1; // room for the line break that Enter adds
    }
    Json& choice(char const* key, std::string title, std::string value, char const* style, Json options) {
        auto& n            = node("choice", key, std::move(title));
        n["style"]         = style;
        n["current_value"] = std::move(value);
        n["options"]       = std::move(options);
        return n;
    }

private:
    bool        mJa;
    char const* mCategory = "";
};

Json option(std::string value, std::string label) { return {{"value", std::move(value)}, {"label", std::move(label)}}; }

} // namespace

std::string SettingsMenu::stepsToText(std::vector<MacroStep> const& steps) {
    std::string out;
    for (auto const& s : steps) {
        if (!out.empty()) out += '\n';
        std::string value = s.value;
        for (char& c : value) {
            if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        }
        value.erase(0, std::min(value.find_first_not_of(' '), value.size()));
        value.erase(value.find_last_not_of(' ') + 1); // sending trims both ends as well
        if (s.delayMs > 0) out += "[" + std::to_string(s.delayMs) + "] ";
        if (s.type == ActionType::Chat) {
            // Quoted only when it would be read as something else.
            auto const again = stepsFromText(value);
            bool const same  = again.size() == 1 && again[0].type == ActionType::Chat && again[0].delayMs == 0 && again[0].value == value;
            if (!value.empty() && !same) out += '"';
        } else {
            if (!value.starts_with('/')) value.insert(value.begin(), '/'); // it is sent with one either way
            if (s.type == ActionType::ClientCommand && !value.starts_with("/rc ")) out += '!';
        }
        out += value;
    }
    return out;
}

std::vector<MacroStep> SettingsMenu::stepsFromText(std::string_view text) {
    std::vector<MacroStep> out;
    auto const trim = [](std::string_view s) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
        return s;
    };
    while (!text.empty() && out.size() < static_cast<std::size_t>(kMaxMacroSteps)) {
        auto const cut  = text.find('\n');
        auto       line = trim(text.substr(0, cut));
        text.remove_prefix(cut == std::string_view::npos ? text.size() : cut + 1);
        MacroStep step;
        if (auto const close = line.find(']'); !line.empty() && line.front() == '[' && close != std::string_view::npos) {
            if (auto const ms = parseInt(trim(line.substr(1, close - 1)))) {
                step.delayMs = std::clamp(*ms, 0, 10000);
                line         = trim(line.substr(close + 1));
            }
        }
        if (line.empty()) continue;
        if (line.front() == '"') {
            line.remove_prefix(1);
            if (line.empty()) continue;
            step.type  = ActionType::Chat;
            step.value = std::string(line);
            out.push_back(std::move(step));
            continue;
        }
        if (line.starts_with("!/")) {
            step.type  = ActionType::ClientCommand;
            step.value = std::string(line.substr(1));
            out.push_back(std::move(step));
            continue;
        }
        step.type  = line.starts_with("/rc ") ? ActionType::ClientCommand : line.front() == '/' ? ActionType::Command : ActionType::Chat;
        step.value = std::string(line);
        out.push_back(std::move(step));
    }
    return out;
}

void SettingsMenu::clamp(RadialConfig const& cfg) {
    mPreset = std::clamp(mPreset, 0, std::max(0, static_cast<int>(cfg.presets.size()) - 1));
    if (cfg.presets.empty()) {
        mSlot.clear();
        return;
    }
    auto const& preset = cfg.presets[static_cast<std::size_t>(mPreset)];
    if (mSlot.empty()) mSlot = {0};
    auto const* menu = &preset.slots;
    for (std::size_t depth = 0; depth < mSlot.size(); ++depth) {
        if (menu->empty()) {
            mSlot.resize(depth);
            break;
        }
        mSlot[depth]  = std::clamp(mSlot[depth], 0, static_cast<int>(menu->size()) - 1);
        auto const& s = (*menu)[static_cast<std::size_t>(mSlot[depth])];
        if (depth + 1 < mSlot.size() && s.type != ActionType::Submenu) {
            mSlot.resize(depth + 1);
            break;
        }
        menu = &s.children;
    }
    mRule = std::clamp(mRule, 0, std::max(0, static_cast<int>(preset.serverRules.size()) - 1));
}

std::vector<RadialSlot>* SettingsMenu::siblings(RadialConfig& cfg) {
    clamp(cfg);
    if (cfg.presets.empty() || mSlot.empty()) return nullptr;
    auto* menu = &cfg.presets[static_cast<std::size_t>(mPreset)].slots;
    for (std::size_t depth = 0; depth + 1 < mSlot.size(); ++depth) menu = &(*menu)[static_cast<std::size_t>(mSlot[depth])].children;
    return menu;
}

RadialSlot* SettingsMenu::slot(RadialConfig& cfg) {
    auto* const menu = siblings(cfg);
    return menu && !menu->empty() ? &(*menu)[static_cast<std::size_t>(mSlot.back())] : nullptr;
}

Result SettingsMenu::applySlot(std::string_view key, std::string_view value, RadialConfig& cfg, ResolvedLang lang) {
    bool const ja = lang == ResolvedLang::Ja;
    if (key == "slot") {
        mSlot = parsePath(value);
        clamp(cfg);
        return Result::Structure;
    }
    auto* const menu = siblings(cfg);
    auto* const s    = slot(cfg);
    if (!menu || !s) return Result::Ignored;
    auto const index = static_cast<std::ptrdiff_t>(mSlot.back());
    auto const count = static_cast<std::ptrdiff_t>(menu->size());

    if (key == "slot.label") {
        s->label = truncateUtf8Bytes(value, 48);
        return Result::Value;
    }
    if (key == "slot.value") {
        s->value = truncateUtf8Bytes(value, 512);
        // The second line on Windows repeats the command; keep it from describing the old one.
        if (s->type == ActionType::Command || s->type == ActionType::ClientCommand) s->subtitle = truncateUtf8Bytes(value, 48);
        return Result::Value;
    }
    if (key == "slot.steps") {
        s->steps = stepsFromText(value);
        return Result::Value;
    }
    if (key == "slot.cooldown") {
        auto const v = parseInt(value);
        if (!v) return Result::Ignored;
        s->cooldownMs = *v < 0 ? -1 : std::min(*v, 10000);
        return Result::Value;
    }
    if (key == "slot.color") {
        if (!value.empty() && !parseHexColor(value)) return Result::Ignored;
        s->color = std::string(value);
        return Result::Structure;
    }
    if (key == "slot.type") {
        auto const type = parseActionType(value);
        if (!type || *type == s->type) return Result::Ignored;
        if (*type == ActionType::Submenu && static_cast<int>(mSlot.size()) > kMaxSubmenuDepth) return Result::Structure;
        // Only the current type's contents are saved, so leaving one that has some has to be meant.
        if (hasContents(*s) && mConfirm != "slot.type:" + std::string(value)) {
            mConfirm = "slot.type:" + std::string(value);
            return Result::Structure;
        }
        if (s->type == ActionType::Submenu) s->children.clear();
        if (s->type == ActionType::Macro) s->steps.clear();
        // The step keeps its type: read again as text, a command written without its slash would become public chat.
        bool const isLine = s->type == ActionType::Command || s->type == ActionType::Chat || s->type == ActionType::ClientCommand;
        if (*type == ActionType::Macro && isLine && s->steps.empty() && s->value.size() > 1) s->steps = {{s->type, s->value, 0}};
        if (*type == ActionType::Submenu && s->children.empty()) s->children = {newSlot(ja), newSlot(ja)};
        s->type     = *type;
        s->subtitle = {};
        return Result::Structure;
    }
    if (key == "slot.add") {
        if (count >= kMaxSlotsPerMenu) return Result::Structure;
        menu->insert(menu->begin() + index + 1, newSlot(ja));
        ++mSlot.back();
        return Result::Structure;
    }
    if (key == "slot.delete") {
        if (count > kMinSlotsPerMenu) menu->erase(menu->begin() + index);
        clamp(cfg);
        return Result::Structure;
    }
    if (key == "slot.earlier" || key == "slot.later") {
        auto const other = (index + (key == "slot.later" ? 1 : count - 1)) % count; // the wheel is round
        std::swap((*menu)[static_cast<std::size_t>(index)], (*menu)[static_cast<std::size_t>(other)]);
        mSlot.back() = static_cast<int>(other);
        return Result::Structure;
    }
    return Result::Ignored;
}

Result SettingsMenu::applyServer(
    std::string_view key, std::string_view value, RadialConfig& cfg, ServerIdentity const& server
) {
    clamp(cfg);
    if (cfg.presets.empty()) return Result::Ignored;
    auto& preset = cfg.presets[static_cast<std::size_t>(mPreset)];
    auto& rules  = preset.serverRules;
    if (key == "rule") {
        mRule = parseInt(value).value_or(0);
        clamp(cfg);
        return Result::Structure;
    }
    if (key == "rule.add" || key == "rule.here") {
        if (static_cast<int>(rules.size()) >= kMaxRulesPerPreset) return Result::Structure;
        ServerRule r;
        r.priority = 100;
        if (key == "rule.here") {
            if (!server.inWorld) return Result::Structure;
            r.scope = server.isLocal ? ConnectionScope::Local : ConnectionScope::External;
            if (server.isLocal) r.worldNamePattern = server.worldName;
            else r.hostPattern = suggestHostPattern(server);
            if (!server.isLocal && r.hostPattern.empty()) (server.serverName.empty() ? r.worldNamePattern : r.serverNamePattern) = server.serverName.empty() ? server.worldName : server.serverName;
            // A rule without any pattern would match every server.
            if (r.hostPattern.empty() && r.serverNamePattern.empty() && r.worldNamePattern.empty()) return Result::Structure;
        }
        rules.push_back(std::move(r));
        mRule = static_cast<int>(rules.size()) - 1;
        return key == "rule.here" ? Result::MatchPreset : Result::Structure; // it has to win over a preset picked by hand
    }
    if (rules.empty()) return Result::Ignored;
    auto& r = rules[static_cast<std::size_t>(mRule)];
    if (key == "rule.delete") {
        rules.erase(rules.begin() + mRule);
        clamp(cfg);
        return Result::Structure;
    }
    if (key == "rule.scope") {
        auto const scope = parseConnectionScope(value);
        if (!scope) return Result::Ignored;
        r.scope = *scope;
        return Result::Value;
    }
    if (key == "rule.port" || key == "rule.priority") {
        auto const v = value.empty() ? std::optional<int>(0) : parseInt(value);
        if (!v) return Result::Ignored;
        if (key == "rule.port") {
            if (*v < 0 || *v > 65535) return Result::Ignored;
            r.port = *v;
        } else r.priority = std::clamp(*v, -1000, 1000);
        return Result::Value;
    }
    auto* const pattern = key == "rule.host" ? &r.hostPattern : key == "rule.name" ? &r.serverNamePattern : key == "rule.world" ? &r.worldNamePattern : nullptr;
    if (!pattern) return Result::Ignored;
    *pattern = truncateUtf8Bytes(value, 128);
    return Result::Value;
}

Result SettingsMenu::apply(
    std::string_view key, std::string_view value, RadialConfig& cfg, TouchSettings& touch, ServerIdentity const& server, ResolvedLang lang
) {
    // Enter in a field that holds one line: the line break is left out here, and goes from the field when the page is
    // next rebuilt.
    std::string line;
    if (key != "slot.steps" && value.find_first_of("\r\n") != std::string_view::npos) {
        std::copy_if(value.begin(), value.end(), std::back_inserter(line), [](char c) { return c != '\r' && c != '\n'; });
        value = line;
    }
    auto const asked  = mConfirm;
    auto const before = serializeConfigJson(cfg);
    auto const places = touch;
    auto const result = change(key, value, cfg, touch, server, lang);
    mChanged          = !(places == touch) || before != serializeConfigJson(cfg);
    if (mConfirm != asked) return result; // it asks now
    // Anything else in between takes the question back, and the page must not go on showing it.
    if (asked.empty() || result == Result::Ignored) return result;
    mConfirm.clear();
    return result == Result::Value && !isTextField(key) ? Result::Structure : result;
}

Result SettingsMenu::change(
    std::string_view key, std::string_view value, RadialConfig& cfg, TouchSettings& touch, ServerIdentity const& server, ResolvedLang lang
) {
    bool const ja = lang == ResolvedLang::Ja;
    if (key.starts_with("slot")) return applySlot(key, value, cfg, lang);
    if (key.starts_with("rule")) return applyServer(key, value, cfg, server);

    if (key == "preset" || key == "preset.servers") {
        select(parseInt(value).value_or(0));
        clamp(cfg);
        return Result::Structure;
    }
    clamp(cfg);
    if (key == "preset.use") return Result::UsePreset;
    if (key == "preset.match") return Result::MatchPreset;
    if (key == "preset.name") {
        cfg.presets[static_cast<std::size_t>(mPreset)].name = truncateUtf8Bytes(value, 48);
        return Result::Value;
    }
    if (key == "preset.add") {
        if (static_cast<int>(cfg.presets.size()) >= kMaxPresets) return Result::Structure;
        RadialPreset p;
        p.id    = "preset"; // sanitizeConfig makes it unique
        p.name  = ja ? "新しいプリセット" : "New preset";
        p.slots = {newSlot(ja), newSlot(ja), newSlot(ja), newSlot(ja)};
        cfg.presets.push_back(std::move(p));
        select(static_cast<int>(cfg.presets.size()) - 1);
        sanitizeConfig(cfg);
        return Result::Structure;
    }
    if (key == "preset.delete") {
        if (cfg.presets.size() > 1) cfg.presets.erase(cfg.presets.begin() + mPreset);
        select(0);
        sanitizeConfig(cfg);
        return Result::Structure;
    }
    if (key == "preset.default") {
        cfg.defaultPresetId = cfg.presets[static_cast<std::size_t>(mPreset)].id;
        return Result::Structure;
    }
    if (key == "file.reload") return Result::Reload;
    if (key == "file.reset") {
        if (mConfirm == "file.reset") return Result::Reset;
        mConfirm = "file.reset";
        return Result::Structure;
    }
    if (key == "button.reset") {
        TouchSettings const d;
        touch.buttonX = d.buttonX;
        touch.buttonY = d.buttonY;
        return Result::Value;
    }
    if (key == "language") {
        auto const l = parseUiLanguage(value);
        if (!l) return Result::Ignored;
        cfg.language = *l;
        return Result::Structure;
    }
    if (key == "chat") {
        cfg.allowChat = value == "true";
        return Result::Structure; // the slot page says so as well
    }
    if (key == "auto" || key == "toast") {
        (key == "auto" ? cfg.autoSwitchPreset : cfg.showPresetToast) = value == "true";
        return Result::Value;
    }
    auto const v = parseFloat(value);
    if (!v) return Result::Ignored;
    if (key == "button.size") touch.buttonSize = *v;
    else if (key == "button.opacity") touch.buttonOpacity = *v;
    else if (key == "wheel.scale") touch.wheelScale = *v;
    else if (key == "wheel.opacity") cfg.backgroundOpacity = *v;
    else if (key == "wheel.font") cfg.fontScale = *v;
    else if (key == "wheel.sensitivity") cfg.flickSensitivity = *v;
    else if (key == "wheel.submenu") cfg.submenuHoverMs = static_cast<int>(*v);
    else if (key == "wheel.cooldown") cfg.globalCooldownMs = static_cast<int>(*v);
    else return Result::Ignored;
    touch.sanitize();
    sanitizeConfig(cfg);
    return Result::Value;
}

std::string SettingsMenu::schema(RadialConfig const& cfg, TouchSettings const& touch, ServerIdentity const& server, ResolvedLang lang) {
    clamp(cfg);
    Page p(lang == ResolvedLang::Ja);

    Json presets = Json::array();
    for (std::size_t i = 0; i < cfg.presets.size(); ++i) {
        presets.push_back(option(std::to_string(i), cfg.presets[i].name + (cfg.presets[i].id == cfg.defaultPresetId ? p.t("（既定）", " (default)") : "")
                                                                 + (static_cast<int>(i) == mInUse ? p.t("（使用中）", " (in use)") : "")));
    }
    auto const& preset = cfg.presets[static_cast<std::size_t>(mPreset)];

    p.category("slots");
    p.choice("preset", p.t("プリセット", "Preset"), std::to_string(mPreset), "dropdown", presets);
    if (mPreset != mInUse) p.button("preset.use", p.t("ホイールをこのプリセットに切り替える", "Switch the wheel to this preset"));
    Json             slots = Json::array();
    std::vector<int> path;
    if (countSlots(preset.slots) <= 300) {
        listSlots(preset.slots, path, "", slots);
    } else { // more than the launcher accepts, or anyone would scroll through: the way up, this menu and the next one down
        auto const* menu = &preset.slots;
        std::string place;
        for (std::size_t depth = 0; depth < mSlot.size(); ++depth) {
            auto const& s    = (*menu)[static_cast<std::size_t>(mSlot[depth])];
            bool const  last = depth + 1 == mSlot.size();
            for (std::size_t i = 0; i < menu->size(); ++i) {
                bool const here = static_cast<int>(i) == mSlot[depth];
                if (!last && !here) continue;
                path.push_back(static_cast<int>(i));
                slots.push_back(option(pathText(path), place + std::to_string(i + 1) + ". " + (*menu)[i].label));
                if (last && here && s.type == ActionType::Submenu) {
                    for (std::size_t c = 0; c < s.children.size(); ++c) {
                        path.push_back(static_cast<int>(c));
                        slots.push_back(option(pathText(path), place + std::to_string(i + 1) + "-" + std::to_string(c + 1) + ". " + s.children[c].label));
                        path.pop_back();
                    }
                }
                path.pop_back();
            }
            path.push_back(mSlot[depth]);
            place += std::to_string(mSlot[depth] + 1) + "-";
            menu = &s.children;
        }
    }
    p.choice("slot", p.t("編集する項目", "Slot to edit"), pathText(mSlot), "dropdown", std::move(slots));
    if (auto const* const s = slot(const_cast<RadialConfig&>(cfg))) {
        p.text("slot.label", p.t("表示名", "Label"), s->label, 48);
        p.choice("slot.type", p.t("種類", "Type"), std::string(actionTypeToString(s->type)), "segmented",
                 Json::array({option(std::string(actionTypeToString(ActionType::Command)), p.t("コマンド", "Command")),
                              option(std::string(actionTypeToString(ActionType::Chat)), p.t("チャット", "Chat")),
                              option(std::string(actionTypeToString(ActionType::Macro)), p.t("連続実行", "Macro")),
                              option(std::string(actionTypeToString(ActionType::Submenu)), p.t("サブメニュー", "Submenu")),
                              option(std::string(actionTypeToString(ActionType::ClientCommand)), p.t("MODの操作", "Mod action"))}));
        if (mConfirm.starts_with("slot.type:")) {
            p.info("slot.confirm", p.t("中身が消えます", "This deletes its contents"),
                   p.t("もう一度同じ種類を選ぶと、今の中身を消して切り替えます。", "Pick the same type again to delete the current contents and switch."));
        }
        if (!cfg.allowChat && (s->type == ActionType::Chat || s->type == ActionType::Macro)) {
            p.info("slot.chat", p.t("チャットの送信はオフです", "Sending chat is off"),
                   p.t("「操作・見た目」の「ホイールからチャットを送る」をオンにすると送られます。", "Turn on \"Send chat from the wheel\" under \"Look & feel\"."));
        }
        if (s->type == ActionType::Macro) {
            p.text("slot.steps", p.t("実行内容（1行に1つ）", "Steps (one per line)"), stepsToText(s->steps), 10000,
                   p.t("「/」で始まる行はコマンド、それ以外はチャット。先頭に [250] と書くと 250ms 待ちます。",
                       "Lines starting with / are commands, others are chat. [250] in front waits 250 ms."));
        } else if (s->type == ActionType::ClientCommand) {
            p.text("slot.value", p.t("操作", "Action"), s->value, 512, "/rc editor, /rc status, /rc reload, /rc auto, /rc preset <name>");
        } else if (s->type != ActionType::Submenu) {
            p.text("slot.value", s->type == ActionType::Chat ? p.t("送信する文", "Message") : p.t("コマンド", "Command"), s->value, 512,
                   "{player} {x} {y} {z} {server} {world}");
        } else {
            p.info("slot.hint", p.t("サブメニュー", "Submenu"), p.t("中の項目は「編集する項目」から選べます。", "Pick its slots under \"Slot to edit\"."));
        }
        Json colors = Json::array();
        bool known  = s->color.empty();
        for (auto const& c : editor::kColorPalette) {
            static constexpr char const* kJa[] = {"自動", "空色", "水色", "青", "藍", "紫", "赤紫", "ピンク", "赤", "珊瑚", "橙", "琥珀", "黄", "黄緑", "緑", "白"};
            static_assert(std::size(kJa) == std::size(editor::kColorPalette));
            colors.push_back(option(c.hex, p.t(kJa[&c - editor::kColorPalette], c.name)));
            known = known || s->color == c.hex;
        }
        if (!known) colors.push_back(option(s->color, s->color));
        p.choice("slot.color", p.t("色", "Color"), s->color, "dropdown", std::move(colors));
        if (s->type != ActionType::Submenu) {
            p.integer("slot.cooldown", p.t("この項目の連打防止", "Cooldown of this slot"), std::max(s->cooldownMs, -100), -100, 5000, 100, "ms",
                      p.t("0 未満は共通の設定に従います。", "Below 0 uses the common setting."));
        }
        p.button("slot.add", p.t("後ろに項目を追加", "Add a slot after this"));
        p.button("slot.earlier", p.t("反時計回りに移動", "Move counterclockwise"));
        p.button("slot.later", p.t("時計回りに移動", "Move clockwise"));
        p.button("slot.delete", p.t("この項目を削除", "Delete this slot"));
    }

    p.category("servers");
    std::string const here = server.inWorld ? server.displayLabel() : p.t("ワールドに入っていません", "Not in a world");
    p.info("server.now", p.t("現在の接続先", "Current connection"), here);
    p.button("preset.match", p.t("接続先に合うプリセットに戻す", "Go back to the preset for this server"));
    p.toggle("auto", p.t("サーバーに合わせて自動で切り替える", "Switch presets by server"), cfg.autoSwitchPreset);
    p.choice("preset.servers", p.t("プリセット", "Preset"), std::to_string(mPreset), "dropdown", presets);
    p.text("preset.name", p.t("プリセット名", "Preset name"), preset.name, 48);
    p.button("rule.here", p.t("今の接続先でこのプリセットを使う", "Use this preset here"));
    if (!preset.serverRules.empty()) {
        Json rules = Json::array();
        for (std::size_t i = 0; i < preset.serverRules.size(); ++i) {
            auto const&       r    = preset.serverRules[i];
            std::string const what = !r.hostPattern.empty() ? r.hostPattern : !r.serverNamePattern.empty() ? r.serverNamePattern : !r.worldNamePattern.empty() ? r.worldNamePattern
                                   : r.scope == ConnectionScope::Local ? p.t("自分のワールド", "Own worlds") : p.t("条件なし", "No condition");
            rules.push_back(option(std::to_string(i), std::to_string(i + 1) + ". " + what));
        }
        auto const& r = preset.serverRules[static_cast<std::size_t>(mRule)];
        p.section("rule.section", p.t("切り替え条件", "Conditions"), p.t("* は任意の文字列。空欄は無視します。", "* matches anything. Empty fields are ignored."));
        p.choice("rule", p.t("条件", "Condition"), std::to_string(mRule), "dropdown", std::move(rules));
        p.choice("rule.scope", p.t("対象", "Applies to"), std::string(connectionScopeToString(r.scope)), "segmented",
                 Json::array({option(std::string(connectionScopeToString(ConnectionScope::Any)), p.t("すべて", "Any")),
                              option(std::string(connectionScopeToString(ConnectionScope::External)), p.t("サーバー", "Servers")),
                              option(std::string(connectionScopeToString(ConnectionScope::Local)), p.t("自分のワールド", "Own worlds"))}));
        p.text("rule.host", p.t("アドレス", "Address"), r.hostPattern, 128);
        p.text("rule.name", p.t("サーバー名", "Server name"), r.serverNamePattern, 128);
        p.text("rule.world", p.t("ワールド名", "World name"), r.worldNamePattern, 128);
        p.text("rule.port", p.t("ポート（0 = すべて）", "Port (0 = any)"), std::to_string(r.port), 5);
        p.text("rule.priority", p.t("優先度（大きい方が勝つ）", "Priority (higher wins)"), std::to_string(r.priority), 5);
        p.button("rule.delete", p.t("この条件を削除", "Delete this condition"));
    }
    p.button("rule.add", p.t("条件を追加", "Add a condition"));
    p.section("preset.section", p.t("プリセットの管理", "Presets"));
    p.button("preset.default", p.t("このプリセットを既定にする", "Make this preset the default"));
    p.button("preset.add", p.t("プリセットを追加", "Add a preset"));
    p.button("preset.delete", p.t("このプリセットを削除", "Delete this preset"));

    p.category("look");
    p.toggle("chat", p.t("ホイールからチャットを送る", "Send chat from the wheel"), cfg.allowChat,
             p.t("オフの間、チャットの項目は何も送りません。チャットは他の人にも見えます。", "While off, chat slots send nothing. Chat is visible to others."));
    p.info("button.hint", p.t("ボタンの場所", "Button position"),
           p.t("Mod Menu の HUD 編集で、ボタンを指で動かせます。", "Drag the button in the Mod Menu's HUD editor."));
    p.slider("button.size", p.t("ボタンの大きさ", "Button size"), touch.buttonSize, 12, 40, 1);
    p.slider("button.opacity", p.t("ボタンの濃さ", "Button opacity"), touch.buttonOpacity, 0.1f, 1, 0.05f);
    p.button("button.reset", p.t("ボタンを元の場所に戻す", "Reset the button's position"));
    p.slider("wheel.scale", p.t("ホイールの大きさ", "Wheel size"), touch.wheelScale, 0.6f, 1.6f, 0.05f, "x");
    p.slider("wheel.opacity", p.t("ホイールの濃さ", "Wheel opacity"), cfg.backgroundOpacity, 0.15f, 1, 0.05f);
    p.slider("wheel.font", p.t("文字の大きさ", "Text size"), cfg.fontScale, 0.5f, 1.8f, 0.05f, "x");
    p.slider("wheel.sensitivity", p.t("指の感度", "Flick sensitivity"), cfg.flickSensitivity, 0.2f, 4, 0.1f, "x");
    p.integer("wheel.submenu", p.t("サブメニューが開くまで", "Submenu opens after"), cfg.submenuHoverMs, 0, 1500, 20, "ms",
              p.t("0 で自動では開かなくなります。", "0 turns opening by itself off."));
    p.integer("wheel.cooldown", p.t("連打防止", "Cooldown"), cfg.globalCooldownMs, 0, 5000, 50, "ms");
    p.toggle("toast", p.t("実行・切り替えを画面に表示", "Show what ran and preset changes"), cfg.showPresetToast);
    p.choice("language", p.t("言語", "Language"), std::string(uiLanguageToString(cfg.language)), "segmented",
             Json::array({option("auto", p.t("自動", "Auto")), option("ja", "日本語"), option("en", "English")}));

    p.category("files");
    p.info("file.hint", "config.json", p.t("Windows版と同じ形式です。PCの config.json を MOD の config フォルダーに置いて読み込めます。",
                                             "Same format as on Windows: copy a PC's config.json into the mod's config folder."));
    p.button("file.reload", p.t("設定ファイルを読み直す", "Reload the files"));
    p.button("file.reset", mConfirm == "file.reset" ? p.t("もう一度押すと初期設定に戻ります", "Press again to reset")
                                                    : p.t("初期設定に戻す（今の設定は日時付きの .bak に残ります）", "Reset (the current files are kept as dated .bak files)"));

    // The launcher keeps a field as it is, with whatever was typed into it, while its node is unchanged.
    ++mRevision;
    for (auto& n : p.nodes) n["revision"] = mRevision;

    Json const root{
        {"version", 2},
        {"default_category", "slots"},
        {"categories", Json::array({
                           {{"id", "slots"}, {"title", p.t("項目", "Slots")}},
                           {{"id", "servers"}, {"title", p.t("サーバー", "Servers")}},
                           {{"id", "look"}, {"title", p.t("操作・見た目", "Look & feel")}},
                           {{"id", "files"}, {"title", p.t("ファイル", "Files")}},
                       })},
        {"nodes", std::move(p.nodes)},
    };
    return root.dump(-1, ' ', false, Json::error_handler_t::replace);
}

} // namespace radial::android
