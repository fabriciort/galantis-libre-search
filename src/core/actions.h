// Simple system actions, and the description of the ones offered by
// galantis-libre-actions (see action_service.h).
#pragma once

#include "json_util.h"

#include <string>
#include <utility>
#include <vector>

namespace search_core {

struct ActionParam {
    std::string id;
    std::string label;
    std::string prefix;
    bool required = true;
    std::vector<std::string> suggestions;
};

struct ActionItem {
    std::string action_id;
    std::string name;
    std::string description;
    std::vector<std::string> keywords;
    std::string icon = "system-run";
    std::vector<std::string> command; // program and arguments, never a shell line
    std::string internal; // "reindex", "clear_clipboard" or "open_settings"
    std::vector<ActionParam> params;
    bool external = false; // run by galantis-libre-actions
    bool confirm = false;

    Json to_json() const;
    static ActionItem from_json(const Json& value);
};

// The actions that the search runs by itself.
std::vector<ActionItem> get_actions();

void notify_desktop(const std::string& title, const std::string& body);
std::pair<bool, std::string> execute_action(const ActionItem& action);

} // namespace search_core
