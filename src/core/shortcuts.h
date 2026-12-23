// Cutefish compositor Shortcuts1 helpers.
#pragma once

#include "json_util.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search_core {

// The command the compositor binds to the global shortcut.

struct ShortcutBinding {
    int keycode = 0; // Linux evdev code when known
    uint32_t keysym = 0;
    int modifiers = 0; // Cutefish bitmask: 1=Shift, 2=Ctrl, 4=Alt, 8=Super
    std::string label;
};

struct ShortcutConflict {
    bool has_conflict = false;
    std::string action_name;
};

std::string format_shortcut_label(uint32_t keysym, int modifiers, std::string_view key_name = {});

// Calls a method of org.cutefish.Shortcuts1 and returns the JSON document the
// compositor encoded in the reply. Throws std::runtime_error on failure.
Json shortcut_call(std::string_view method, const std::vector<std::string>& arguments = {});

// Queries the currently registered global shortcut for kShortcutCommand.
std::optional<ShortcutBinding> current_shortcut();
// Checks whether another action already owns (keysym, modifiers).
ShortcutConflict check_shortcut_conflict(uint32_t keysym, int modifiers);
// Sets a specific global shortcut after checking for conflicts.
Json set_shortcut(int keycode, uint32_t keysym, int modifiers, std::string_view label = {});

// Registers Super+Space (or Alt+Space) for kShortcutCommand, or removes it.
Json shortcut(bool remove = false);

// The shortcut that cutefish-search, the previous name, had.
struct LegacyShortcut {
    std::string title;
    std::vector<ShortcutBinding> keys;
};
std::optional<LegacyShortcut> find_legacy_shortcut(const Json& actions);
// Moves it to this program with the same keys, from the compositor or from the
// copy that the package made before the old one was removed. Returns true if
// anything changed; throws like shortcut_call().
bool adopt_legacy_shortcut();

// The slots of the shortcuts created here: the command and the title are both
// ours. One the user made for the same command, under another name, is not.
std::vector<std::string> created_shortcut_slots(const Json& actions);
// Removes those shortcuts, for the removal of the package. False when the
// compositor refused one; throws like shortcut_call().
bool release_created_shortcuts();

} // namespace search_core
