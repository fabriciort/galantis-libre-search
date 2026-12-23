#include "actions.h"

#include "identity.h"
#include "i18n.h"
#include "json_util.h"
#include "platform.h"
#include "text.h"

namespace search_core {
namespace {

std::vector<std::string> first_available(const std::vector<std::pair<std::string, std::vector<std::string>>>& candidates)
{
    for (const auto& [binary, argv] : candidates) {
        if (which(binary))
            return argv;
    }
    return candidates.back().second;
}

} // namespace

Json ActionItem::to_json() const
{
    Json action = Json::object();
    action.insert("action_id", action_id);
    action.insert("name", name);
    action.insert("description", description);
    Json keyword_list = Json(Json::Array{});
    for (const auto& keyword : keywords)
        keyword_list.append(keyword);
    action.insert("keywords", keyword_list);
    action.insert("icon", icon);
    Json argv = Json(Json::Array{});
    for (const auto& argument : command)
        argv.append(argument);
    action.insert("command", argv);
    action.insert("external", external);
    action.insert("confirm", confirm);
    action.insert("internal", internal);
    if (!params.empty()) {
        Json plist = Json(Json::Array{});
        for (const ActionParam& param : params) {
            Json options = Json(Json::Array{});
            for (const std::string& option : param.suggestions)
                options.append(option);
            plist.append(Json::object({
                {"id", param.id},
                {"label", param.label},
                {"prefix", param.prefix},
                {"required", param.required},
                {"suggestions", options},
            }));
        }
        action.insert("params", plist);
    }
    return action;
}

ActionItem ActionItem::from_json(const Json& value)
{
    ActionItem action;
    action.action_id = json_string(value, "action_id");
    action.name = json_string(value, "name");
    action.description = json_string(value, "description");
    if (value.contains("keywords"))
        action.keywords = json_string_list(value["keywords"]);
    action.icon = json_string(value, "icon", "system-run");
    if (value.contains("command") && value["command"].isArray())
        action.command = json_string_list(value["command"]);
    action.external = json_truthy(value["external"]);
    action.confirm = json_truthy(value["confirm"]);
    action.internal = json_string(value, "internal");
    if (value.contains("params") && value["params"].isArray()) {
        for (const Json& p : value["params"].toArray()) {
            if (!p.isObject())
                continue;
            ActionParam param;
            param.id = json_string(p, "id");
            param.label = json_string(p, "label");
            param.prefix = json_string(p, "prefix");
            param.required = !p.contains("required") || p["required"].toBool();
            if (p.contains("suggestions"))
                param.suggestions = json_string_list(p["suggestions"]);
            if (!param.id.empty() && !param.label.empty())
                action.params.push_back(std::move(param));
        }
    }
    return action;
}

std::vector<ActionItem> get_actions()
{
    std::vector<ActionItem> actions;

    auto add = [&](ActionItem action) { actions.push_back(std::move(action)); };

    // The keywords carry English and Portuguese, so both work in any language.
    add({"action:reindex", tr("Rebuild Search Index"),
         tr("Updates the SQLite FTS5 index of files and folders right away"),
         {"reindex", "index", "rebuild search index", "update", "atualizar", "indice", "busca", "arquivos",
          "reindexar arquivos da busca"},
         "view-refresh", {}, "reindex", {}});
    add({"action:settings", tr("Search Preferences"),
         tr("Adjust the appearance, search, folders, shortcuts and privacy"),
         {"settings", "search preferences", "preferencias da busca", "preferencias", "config", "privacy",
          "privacidade", "busca"},
         "preferences-system", {}, "open_settings", {}});
    add({"action:clear_clipboard", tr("Clear Clipboard History"), tr("Erases the copied items kept on this computer"),
         {"clipboard", "clear clipboard history", "limpar historico da area de transferencia", "limpar", "clear",
          "transferencia", "privacy", "privacidade"},
         "edit-clear", {}, "clear_clipboard", {}});
    add({"action:terminal", tr("Open Terminal"), tr("Starts the terminal emulator of Cutefish / Debian"),
         {"terminal", "open terminal", "abrir terminal", "shell", "console", "bash", "zsh", "cmd"},
         "utilities-terminal",
         first_available({{"cutefish-terminal", {"cutefish-terminal"}},
                          {"x-terminal-emulator", {"x-terminal-emulator"}},
                          {"konsole", {"konsole"}},
                          {"gnome-terminal", {"gnome-terminal"}},
                          {"xterm", {"xterm"}}}),
         "", {}});
    add({"action:files", tr("Open File Manager (Home)"), tr("Opens your home folder in the file manager"),
         {"finder", "files", "open file manager", "abrir gerenciador de arquivos", "arquivos", "home", "folder",
          "pasta", "cutefish-filemanager"},
         "system-file-manager", {"xdg-open", home_directory()}, "", {}});
    add({"action:system_settings", trc("action", "System Settings"), tr("Opens the settings of CutefishOS / Debian"),
         {"system settings", "ajustes", "configuracoes", "configuracoes do sistema", "sistema", "preferences",
          "preferencias"},
         "preferences-system",
         first_available({{"cutefish-settings", {"cutefish-settings"}},
                          {"systemsettings", {"systemsettings"}},
                          {"gnome-control-center", {"gnome-control-center"}},
                          {"xdg-open", {"xdg-open", "settings://"}}}),
         "", {}});
    add({"action:screenshot", tr("Take Screenshot"), tr("Captures the screen with the system tool"),
         {"screenshot", "take screenshot", "capture", "capturar tela", "print", "captura", "tela", "grim", "spectacle"},
         "applets-screenshooter",
         first_available({{"cutefish-screenshot", {"cutefish-screenshot"}},
                          {"spectacle", {"spectacle"}},
                          {"grim", {"grim"}},
                          {"gnome-screenshot", {"gnome-screenshot", "-i"}},
                          {"xfce4-screenshooter", {"xfce4-screenshooter"}}}),
         "", {}});
    add({"action:volume_mute", tr("Mute / Unmute Audio"),
         tr("Toggles the mute of the default audio output (PipeWire / PulseAudio)"),
         {"mute", "unmute", "sound", "mudo", "audio", "som", "volume", "silenciar", "ativar audio"},
         "audio-volume-muted",
         first_available({{"wpctl", {"wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "toggle"}},
                          {"pactl", {"pactl", "set-sink-mute", "@DEFAULT_SINK@", "toggle"}},
                          {"amixer", {"amixer", "set", "Master", "toggle"}}}),
         "", {}});
    add({"action:empty_trash", tr("Empty Trash"), tr("Removes the files from your trash (XDG Trash)"),
         {"trash", "empty trash", "lixeira", "esvaziar", "esvaziar lixeira", "empty", "delete", "apagar"}, "user-trash",
         {"gio", "trash", "--empty"},
         "", {}});
    add({"action:lock", tr("Lock Screen"), tr("Locks your session through logind / Cutefish"),
         {"lock", "lock screen", "bloquear", "bloquear tela", "tela", "screen", "trancar"}, "system-lock-screen",
         first_available({{"cutefish-screenlocker", {"cutefish-screenlocker"}},
                          {"loginctl", {"loginctl", "lock-session"}}}),
         "", {}});
    add({"action:sleep", tr("Suspend Computer"), tr("Puts the system to sleep (systemctl suspend)"),
         {"sleep", "suspender", "suspender computador", "suspend", "suspend computer", "dormir"}, "system-suspend",
         {"systemctl", "suspend"}, "", {}});
    add({"action:reboot", tr("Restart Computer"), tr("Restarts Debian 13 / CutefishOS safely"),
         {"reboot", "restart", "restart computer", "reiniciar", "reiniciar computador"}, "system-reboot",
         {"systemctl", "reboot"}, "", {}});
    add({"action:shutdown", tr("Shut Down Computer"), tr("Turns the system off safely (systemctl poweroff)"),
         {"shutdown", "shut down", "shut down computer", "turn off", "poweroff", "desligar", "desligar computador"},
         "system-shutdown", {"systemctl", "poweroff"}, "", {}});

    return actions;
}

void notify_desktop(const std::string& title, const std::string& body)
{
    if (which("notify-send"))
        spawn_detached({"notify-send", "-a", kProductName, "--", title, body});
}

std::pair<bool, std::string> execute_action(const ActionItem& action)
{
    if (action.command.empty())
        return {false, tr("The action has no command.")};
    if (!spawn_detached(action.command)) {
        const std::string detail = join(action.command, " ");
        notify_desktop(tr("The action failed"), format(tr("{name}: {message}"), {{"name", action.name}, {"message", detail}}));
        return {false, format(tr("Failed: {command}"), {{"command", detail}})};
    }
    notify_desktop(tr("Action completed"), action.name);
    return {true, tr("Done!")};
}

} // namespace search_core
