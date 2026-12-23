#include "shortcuts.h"

#include "identity.h"
#include "config.h"
#include "i18n.h"
#include "platform.h"
#include "text.h"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace search_core {
namespace {

constexpr const char* kService = "org.cutefish.Shortcuts1";
constexpr const char* kObject = "/org/cutefish/Shortcuts1";
// Shown in the system keyboard settings. Together with the command it marks
// the shortcuts created here.
constexpr const char* kShortcutTitle = kProductName;
// The previous name of the program, and the titles of the shortcuts it created.
constexpr std::string_view kLegacyProgram = "/usr/bin/cutefish-search";
constexpr std::string_view kLegacyToggle = "/usr/bin/cutefish-search --toggle";
constexpr std::string_view kLegacyTitles[] = {"Cutefish Search", "Busca"};
constexpr size_t kMaxSavedShortcuts = 1 << 20;

const Json& member(const Json& object, std::string_view key)
{
    static const Json null;
    if (!object.isObject() || !object.contains(key))
        return null;
    return object[key];
}

bool truthy_member(const Json& object, std::string_view key)
{
    const Json& value = member(object, key);
    return json_truthy(value);
}

// a.get("custom", {}).get("command") == COMMAND
bool owns_command(const Json& action)
{
    const Json& custom = member(action, "custom");
    if (!custom.isObject())
        return false;
    return json_string(custom, "command") == kShortcutCommand;
}

const Json* own_action(const Json& actions)
{
    if (actions.isArray()) {
        for (const Json& action : actions.toArray()) {
            if (owns_command(action))
                return &action;
        }
    }
    return nullptr;
}

// A title that the person chose stays.
std::string adopted_title(const std::string& title)
{
    const bool created = std::find(std::begin(kLegacyTitles), std::end(kLegacyTitles), title)
        != std::end(kLegacyTitles);
    return title.empty() || created ? kShortcutTitle : title;
}

// Commands bound to the old package name keep their slot, and so the keys the
// user chose: only the program name changes. Returns true if anything changed.
bool rename_legacy_commands(const Json& actions)
{
    if (!actions.isArray())
        return false;
    const Json* own = own_action(actions);
    bool changed = false;
    for (const Json& action : actions.toArray()) {
        const Json& custom = member(action, "custom");
        if (!custom.isObject())
            continue;
        const std::string command = json_string(custom, "command");
        if (!starts_with(command, kLegacyProgram)
            || (command.size() > kLegacyProgram.size() && command[kLegacyProgram.size()] != ' '))
            continue;
        const std::string slot = json_string(action, "name");
        changed = true;
        if (command == kLegacyToggle && own) {
            if (truthy_member(*own, "accelerators")) {
                shortcut_call("removeCustomCommand", {"s", slot});
                continue;
            }
            shortcut_call("removeCustomCommand", {"s", json_string(*own, "name")});
            own = nullptr;
        }
        shortcut_call("setCustomCommand",
                      {"sss", slot, adopted_title(json_string(custom, "name")),
                       kProgram + command.substr(kLegacyProgram.size())});
    }
    return changed;
}

// Every method answers a JSON document inside a string of the bus.
Json decode_reply(const std::string& text)
{
    const auto reply = Json::parse(text);
    if (!reply)
        throw std::runtime_error("busctl: invalid JSON");
    const Json& data = member(*reply, "data");
    if (!data.isArray() || data.toArray().empty() || !data[0].isString())
        throw std::runtime_error("busctl: no data");
    const auto decoded = Json::parse(data[0].toString());
    if (!decoded)
        throw std::runtime_error("busctl: invalid JSON payload");
    return *decoded;
}

// Written by the package before the old one, which deletes its shortcut, is
// removed. See packaging/debian/config.in.
fs::path saved_shortcuts_file() { return data_dir() / "shortcuts.json"; }

std::optional<LegacyShortcut> read_saved_shortcut()
{
    std::error_code error;
    const fs::path file = saved_shortcuts_file();
    if (!fs::is_regular_file(fs::symlink_status(file, error)) || fs::file_size(file, error) > kMaxSavedShortcuts)
        return std::nullopt;
    const auto text = read_file(file);
    try {
        return text ? find_legacy_shortcut(member(decode_reply(*text), "actions")) : std::nullopt;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

} // namespace

std::string format_shortcut_label(uint32_t keysym, int modifiers, std::string_view key_name)
{
    std::vector<std::string> parts;
    if (modifiers & 8)
        parts.emplace_back("Super");
    if (modifiers & 2)
        parts.emplace_back("Ctrl");
    if (modifiers & 4)
        parts.emplace_back("Alt");
    if (modifiers & 1)
        parts.emplace_back("Shift");

    auto ascii_upper = [](std::string text) {
        for (char& c : text) {
            if (c >= 'a' && c <= 'z')
                c = static_cast<char>(c - ('a' - 'A'));
        }
        return text;
    };

    std::string key;
    if (keysym == 32 || lower(key_name) == "space")
        key = trc("key", "Space");
    else if (keysym == 65289 || lower(key_name) == "tab")
        key = "Tab";
    else if (keysym == 65293 || lower(key_name) == "return")
        key = "Enter";
    else if (!key_name.empty())
        key = key_name.size() == 1 ? ascii_upper(std::string(key_name)) : std::string(key_name);
    else if (keysym >= 33 && keysym <= 126)
        key = ascii_upper(std::string(1, static_cast<char>(keysym)));
    else
        key = format(tr("Key {code}"), {{"code", std::to_string(keysym)}});

    if (parts.empty())
        return key;
    return join(parts, "+") + "+" + key;
}

std::optional<ShortcutBinding> current_shortcut()
{
    const Json accelerators = shortcut_call("accelerators");
    const Json& actions = member(accelerators, "actions");
    if (!actions.isArray())
        return std::nullopt;
    for (const Json& action : actions.toArray()) {
        if (!owns_command(action))
            continue;
        const Json& keys = member(action, "accelerators");
        if (!keys.isArray() || keys.toArray().empty())
            return std::nullopt;
        const Json& key = keys[0];
        ShortcutBinding binding;
        binding.keysym = static_cast<uint32_t>(member(key, "keysym").toInt());
        binding.keycode = static_cast<int>(member(key, "keycode").toInt());
        binding.modifiers = static_cast<int>(member(key, "modifiers").toInt());
        const std::string key_name = json_string(key, "keyName");
        binding.label = format_shortcut_label(binding.keysym, binding.modifiers, key_name);
        return binding;
    }
    return std::nullopt;
}

ShortcutConflict check_shortcut_conflict(uint32_t keysym, int modifiers)
{
    const Json accelerators = shortcut_call("accelerators");
    const Json& actions = member(accelerators, "actions");
    if (!actions.isArray())
        return {};
    for (const Json& action : actions.toArray()) {
        if (owns_command(action))
            continue;
        const Json& keys = member(action, "accelerators");
        if (!keys.isArray())
            continue;
        for (const Json& key : keys.toArray()) {
            const uint32_t ks = static_cast<uint32_t>(member(key, "keysym").toInt());
            const int mod = static_cast<int>(member(key, "modifiers").toInt());
            if (ks == keysym && mod == modifiers) {
                std::string name = json_string(action, "name");
                const Json& custom = member(action, "custom");
                if (custom.isObject()) {
                    const std::string title = json_string(custom, "name");
                    if (!title.empty())
                        name = title;
                }
                return {true, name};
            }
        }
    }
    return {};
}

Json set_shortcut(int keycode, uint32_t keysym, int modifiers, std::string_view label)
{
    if (keysym == 0 || modifiers == 0) {
        return Json::object({{"result", "invalid"},
                             {"error", tr("Use at least one modifier key (Super, Ctrl or Alt).")}});
    }
    const ShortcutConflict conflict = check_shortcut_conflict(keysym, modifiers);
    if (conflict.has_conflict) {
        return Json::object({{"result", "conflict"},
                             {"action", conflict.action_name}});
    }

    const Json accelerators = shortcut_call("accelerators");
    const Json& actions = member(accelerators, "actions");
    const Json* own = nullptr;
    if (actions.isArray()) {
        for (const Json& action : actions.toArray()) {
            if (owns_command(action)) {
                own = &action;
                break;
            }
        }
    }

    std::string slot;
    if (own) {
        slot = json_string(*own, "name");
        const Json& existing = member(*own, "accelerators");
        if (existing.isArray()) {
            for (const Json& old_key : existing.toArray()) {
                const uint32_t old_ks = static_cast<uint32_t>(member(old_key, "keysym").toInt());
                const int old_mod = static_cast<int>(member(old_key, "modifiers").toInt());
                if (old_ks != 0)
                    shortcut_call("removeAccelerator",
                                  {"suu", slot, std::to_string(old_ks), std::to_string(old_mod)});
            }
        }
    } else {
        const Json created = shortcut_call("setCustomCommand", {"sss", "", kShortcutTitle, kShortcutCommand});
        slot = json_string(created, "action");
    }

    const Json result = shortcut_call(
        "addAccelerator",
        {"suuu", slot, std::to_string(keycode), std::to_string(keysym), std::to_string(modifiers)});
    if (json_string(result, "result") == "success") {
        const std::string text = label.empty() ? format_shortcut_label(keysym, modifiers) : std::string(label);
        return Json::object({{"result", "success"}, {"keys", text}});
    }
    if (!own)
        shortcut_call("removeCustomCommand", {"s", slot});
    return Json::object({{"result", "conflict"},
                         {"action", json_string(result, "conflict", tr("another system shortcut"))}});
}

Json shortcut_call(std::string_view method, const std::vector<std::string>& arguments)
{
    Argv argv = {"busctl", "--user", "--json=short", "call", kService, kObject, kService,
                 std::string(method)};
    for (const std::string& argument : arguments)
        argv.push_back(argument);
    const auto output = run_capture(argv, std::chrono::milliseconds(3000));
    if (!output)
        throw std::runtime_error("busctl: " + std::string(method) + ": no reply");
    if (output->status != 0)
        throw std::runtime_error("busctl: " + std::string(method) + ": exit " +
                                 std::to_string(output->status));
    return decode_reply(output->out);
}

std::optional<LegacyShortcut> find_legacy_shortcut(const Json& actions)
{
    if (!actions.isArray())
        return std::nullopt;
    for (const Json& action : actions.toArray()) {
        const Json& custom = member(action, "custom");
        const Json& keys = member(action, "accelerators");
        if (!custom.isObject() || json_string(custom, "command") != kLegacyToggle || !keys.isArray())
            continue;
        LegacyShortcut found{adopted_title(json_string(custom, "name")), {}};
        for (const Json& key : keys.toArray()) {
            const int64_t keycode = member(key, "keycode").toInt();
            const int64_t keysym = member(key, "keysym").toInt();
            const int64_t modifiers = member(key, "modifiers").toInt();
            if (keycode >= 0 && keycode <= 0xffff && keysym > 0 && keysym <= 0x1fffffff && modifiers > 0
                && modifiers <= 15)
                found.keys.push_back({static_cast<int>(keycode), static_cast<uint32_t>(keysym),
                                      static_cast<int>(modifiers), {}});
        }
        if (!found.keys.empty())
            return found;
    }
    return std::nullopt;
}

bool adopt_legacy_shortcut()
{
    // Not installed: the shortcut would point to nothing.
    if (!path_exists(kProgram))
        return false;
    Json accelerators = shortcut_call("accelerators");
    bool changed = rename_legacy_commands(member(accelerators, "actions"));
    std::error_code error;
    if (const auto saved = read_saved_shortcut()) {
        if (changed)
            accelerators = shortcut_call("accelerators");
        const Json* own = own_action(member(accelerators, "actions"));
        if (!own || !truthy_member(*own, "accelerators")) {
            const std::string slot = own
                ? json_string(*own, "name")
                : json_string(shortcut_call("setCustomCommand", {"sss", "", saved->title, kShortcutCommand}), "action");
            bool added = false;
            for (const ShortcutBinding& key : saved->keys) {
                const Json result = shortcut_call("addAccelerator",
                                                  {"suuu", slot, std::to_string(key.keycode), std::to_string(key.keysym),
                                                   std::to_string(key.modifiers)});
                added = json_string(result, "result") == "success" || added;
            }
            if (!added && !own)
                shortcut_call("removeCustomCommand", {"s", slot});
            changed = added || changed;
        }
    }
    fs::remove(saved_shortcuts_file(), error);
    return changed;
}

std::vector<std::string> created_shortcut_slots(const Json& actions)
{
    std::vector<std::string> slots;
    if (!actions.isArray())
        return slots;
    for (const Json& action : actions.toArray()) {
        if (!owns_command(action))
            continue;
        const std::string title = json_string(member(action, "custom"), "name");
        const std::string slot = json_string(action, "name");
        if (!slot.empty() && title == kShortcutTitle)
            slots.push_back(slot);
    }
    return slots;
}

bool release_created_shortcuts()
{
    const Json accelerators = shortcut_call("accelerators");
    bool released = true;
    for (const std::string& slot : created_shortcut_slots(member(accelerators, "actions"))) {
        const Json reply = shortcut_call("removeCustomCommand", {"s", slot});
        released = json_string(reply, "result") == "success" && released;
    }
    return released;
}

Json shortcut(bool remove)
{
    if (!remove)
        adopt_legacy_shortcut();
    const Json accelerators = shortcut_call("accelerators");
    const Json& actions = member(accelerators, "actions");
    const Json* own = nullptr;
    if (actions.isArray()) {
        for (const Json& action : actions.toArray()) {
            if (owns_command(action)) {
                own = &action;
                break;
            }
        }
    }

    if (remove) {
        if (!own)
            return Json::object({{"result", "absent"}});
        return shortcut_call("removeCustomCommand", {"s", json_string(*own, "name")});
    }
    if (own && truthy_member(*own, "accelerators")) {
        Json reply = Json::object();
        reply.insert("result", "registered");
        reply.insert("keys", member(*own, "accelerators"));
        return reply;
    }

    std::vector<int> used;
    if (actions.isArray()) {
        for (const Json& action : actions.toArray()) {
            const Json& keys = member(action, "accelerators");
            if (!keys.isArray())
                continue;
            for (const Json& key : keys.toArray()) {
                const int keysym = static_cast<int>(member(key, "keysym").toInt());
                const bool space = keysym == 32
                    || (key.isObject() && key.contains("keycode") && key["keycode"].toInt() == 57);
                if (!space)
                    continue;
                const int modifier = static_cast<int>(member(key, "modifiers").toInt());
                bool seen = false;
                for (const int candidate : used)
                    seen = seen || candidate == modifier;
                if (!seen)
                    used.push_back(modifier);
            }
        }
    }

    const std::pair<int, const char*> candidates[] = {
        {8, "Super+Space"},
        {4, "Alt+Space"},
    };
    for (const auto& [modifier, label] : candidates) {
        bool taken = false;
        for (const int candidate : used)
            taken = taken || candidate == modifier;
        if (taken)
            continue;
        std::string slot;
        if (own) {
            slot = json_string(*own, "name");
        } else {
            const Json created = shortcut_call("setCustomCommand", {"sss", "", kShortcutTitle, kShortcutCommand});
            slot = json_string(created, "action");
        }
        const Json result =
            shortcut_call("addAccelerator", {"suuu", slot, "57", "32", std::to_string(modifier)});
        if (json_string(result, "result") == "success") {
            Json reply = Json::object();
            reply.insert("result", "success");
            reply.insert("keys", label);
            return reply;
        }
        if (!own)
            shortcut_call("removeCustomCommand", {"s", slot});
    }
    return Json::object({{"result", "conflict"}});
}

} // namespace search_core
