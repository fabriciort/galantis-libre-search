// Standalone Settings window (native Cutefish window
// controls, solid content, sidebar with the glass of the search, live apply).
#include "apps_glyph.h"
#include "core/action_service.h"
#include "core/actions.h"
#include "core/app_icon.h"
#include "core/appimage_launch.h"
#include "core/clipboard_store.h"
#include "core/config.h"
#include "core/i18n.h"
#include "identity.h"
#include "core/ipc.h"
#include "core/platform.h"
#include "core/shortcuts.h"
#include "core/text.h"
#include "core/thumbs.h"
#include "core/update.h"
#include "glass.h"
#include "settings_view.h"
#include "system_theme.h"

#include <base/event_loop.h>
#include <base/json.h>
#include <base/timer.h>
#include <ui/application.h>
#include <ui/canvas_2d.h>
#include <ui/check_box.h>
#include <ui/dialog_window.h>
#include <ui/event.h>
#include <ui/fast_blur.h>
#include <ui/file_chooser.h>
#include <ui/header_backdrop.h>
#include <ui/header_button.h>
#include <ui/icon.h>
#include <ui/icon_image.h>
#include <ui/keys.h>
#include <ui/label.h>
#include <ui/navigation_buttons.h>
#include <ui/painter.h>
#include <ui/path.h>
#include <ui/progress_bar.h>
#include <ui/row_combo_box.h>
#include <ui/scroll_view.h>
#include <ui/search_field.h>
#include <ui/segmented_control.h>
#include <ui/slider.h>
#include <ui/switch.h>
#include <ui/text_field.h>
#include <ui/theme.h>
#include <ui/toast.h>
#include <ui/view.h>
#include <ui/window.h>
#include <ui/window_header.h>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace cutefish;
using namespace cutefish::ui;
using namespace std::chrono_literals;
using namespace preferences;
using search_core::ActionItem;
using search_core::format;
using search_core::format_integer;
using search_core::format_size;
using search_core::Json;
using search_core::ShortcutBinding;
using search_core::SearchConfig;
using search_core::tr;
using search_core::trn;
using search_core::trNoop;
using search_core::UsageStateStore;

namespace {

constexpr double kDefaultWidth = 920.0;
constexpr double kDefaultHeight = 640.0;
constexpr double kMinWidth = 760.0;
constexpr double kMinHeight = 520.0;
constexpr double kSidebarWidth = 214.0;
constexpr double kHeaderHeight = 40.0;

// The tint that the search uses: its own, or the one of the dock.
double glassTintOf(const SearchConfig& config)
{
    return config.follow_dock_tint ? elegant::readDockGlassTint() : config.glass_tint / 100.0;
}

std::optional<int64_t> parseStrictInt(std::string_view raw)
{
    const std::string text = search_core::strip(raw);
    if (text.empty()) return std::nullopt;
    size_t i = (text[0] == '-' || text[0] == '+') ? 1 : 0;
    if (i >= text.size()) return std::nullopt;
    int64_t value = 0;
    const bool neg = text[0] == '-';
    for (; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9') return std::nullopt;
        const int d = text[i] - '0';
        if (value > (INT64_MAX - d) / 10) return std::nullopt;
        value = value * 10 + d;
    }
    return neg ? -value : value;
}

std::string shortPath(const std::string& raw)
{
    const std::string& home = search_core::home_directory();
    if (raw == home)
        return "~";
    if (search_core::starts_with(raw, home + "/"))
        return "~" + raw.substr(home.size());
    return raw;
}

std::string prettyPath(const std::string& raw)
{
    const std::string& home = search_core::home_directory();
    if (raw == home)
        return tr("Home folder");
    return shortPath(raw);
}

struct FolderKind {
    const char* key;
    const char* label;
    const char* icon;
};

// The folder that the system uses for documents, pictures and so on, or null.
const FolderKind* folderKind(const std::string& raw)
{
    static constexpr std::array<FolderKind, 9> kKinds{{
        {"", trNoop("Home folder"), "folder-home"},
        {"XDG_DESKTOP_DIR", trNoop("Desktop"), "user-desktop"},
        {"XDG_DOCUMENTS_DIR", trNoop("Documents"), "folder-documents"},
        {"XDG_DOWNLOAD_DIR", trNoop("Downloads"), "folder-download"},
        {"XDG_PICTURES_DIR", trNoop("Pictures"), "folder-pictures"},
        {"XDG_MUSIC_DIR", trNoop("Music"), "folder-music"},
        {"XDG_VIDEOS_DIR", trNoop("Videos"), "folder-videos"},
        {"XDG_TEMPLATES_DIR", trNoop("Templates"), "folder-templates"},
        {"XDG_PUBLICSHARE_DIR", trNoop("Public"), "folder-publicshare"},
    }};
    static const std::map<std::string, const FolderKind*> known = [] {
        const std::string home = search_core::pure_path(search_core::home_directory());
        std::map<std::string, const FolderKind*> kinds;
        if (const auto content = search_core::read_file(search_core::xdg_config_home() / "user-dirs.dirs")) {
            for (const std::string& rawLine : search_core::splitlines(*content)) {
                const std::string line = search_core::strip(rawLine);
                const size_t eq = line.find('=');
                if (line.empty() || line.front() == '#' || eq == std::string::npos)
                    continue;
                const std::string key = search_core::strip(line.substr(0, eq));
                std::string value = search_core::strip(line.substr(eq + 1));
                if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
                    value = value.substr(1, value.size() - 2);
                if (search_core::starts_with(value, "$HOME"))
                    value = home + value.substr(5);
                for (const FolderKind& kind : kKinds) {
                    if (key == kind.key && !value.empty())
                        kinds[search_core::pure_path(value)] = &kind;
                }
            }
        }
        kinds[home] = &kKinds[0]; // also when a folder of the system is the home itself
        return kinds;
    }();
    const auto it = known.find(search_core::pure_path(raw));
    return it == known.end() ? nullptr : it->second;
}

std::string localizedFolderName(const std::string& raw)
{
    if (const FolderKind* kind = folderKind(raw))
        return tr(kind->label);
    const std::string folder = search_core::pure_path(raw);
    const std::string base = search_core::path_name(folder);
    return base.empty() ? folder : base;
}

std::string folderIcon(const std::string& raw)
{
    const FolderKind* kind = folderKind(raw);
    return kind ? kind->icon : "folder";
}

std::string formatRelativeTime(double timestamp)
{
    if (timestamp <= 1.0)
        return tr("Not updated yet");
    const double now = static_cast<double>(std::time(nullptr));
    const double diff = std::max(0.0, now - timestamp);
    if (diff < 60.0)
        return tr("Updated just now");
    if (diff < 3600.0)
        return trn("Updated {n} minute ago", "Updated {n} minutes ago", static_cast<int64_t>(diff / 60.0));
    if (diff < 86400.0)
        return trn("Updated {n} hour ago", "Updated {n} hours ago", static_cast<int64_t>(diff / 3600.0));
    return trn("Updated {n} day ago", "Updated {n} days ago", static_cast<int64_t>(diff / 86400.0));
}

// The service sends codes, so its language never shows here.
std::string vacuumError(const std::string& code)
{
    if (code == "indexing")
        return tr("The index is being updated.");
    if (code == "vacuum_failed")
        return tr("The index could not be optimized now.");
    return tr("Try again in a moment.");
}

// The sections, in the order of the sidebar.
constexpr int kAppearance = 0;
constexpr int kSearch = 1;
constexpr int kFiles = 2;
constexpr int kClipboard = 3;
constexpr int kShortcuts = 4;
constexpr int kPrivacy = 5;
constexpr int kUpdates = 6;
constexpr int kActionsIcon = 7; // not a section: used by the style previews

// Original minimal stroke icons.
void drawNavIcon(Painter& p, int index, PointF center, Color color, double size = 16.0)
{
    const double s = size / 24.0;
    Path g;
    switch (index) {
    case kAppearance: // contrast circle
        g.addEllipse({4 * s, 4 * s, 16 * s, 16 * s});
        g.moveTo(12 * s, 4 * s);
        g.lineTo(12 * s, 20 * s);
        break;
    case kSearch: // lens
        g.addEllipse({4.5 * s, 4.5 * s, 12 * s, 12 * s});
        g.moveTo(15.2 * s, 15.2 * s);
        g.lineTo(20 * s, 20 * s);
        break;
    case kFiles: // folder
        g.moveTo(3 * s, 8.2 * s);
        g.quadTo(3 * s, 5.8 * s, 5.4 * s, 5.8 * s);
        g.lineTo(8.8 * s, 5.8 * s);
        g.quadTo(9.9 * s, 5.8 * s, 10.6 * s, 6.7 * s);
        g.lineTo(11.6 * s, 7.9 * s);
        g.quadTo(12.2 * s, 8.5 * s, 13.1 * s, 8.5 * s);
        g.lineTo(18.6 * s, 8.5 * s);
        g.quadTo(21 * s, 8.5 * s, 21 * s, 10.9 * s);
        g.lineTo(21 * s, 16.6 * s);
        g.quadTo(21 * s, 19 * s, 18.6 * s, 19 * s);
        g.lineTo(5.4 * s, 19 * s);
        g.quadTo(3 * s, 19 * s, 3 * s, 16.6 * s);
        g.close();
        break;
    case kClipboard: // two sheets
        g.addRoundedRect({10.2 * s, 7.8 * s, 8.8 * s, 11.4 * s}, 2.1 * s, 2.1 * s);
        g.moveTo(9.4 * s, 16 * s);
        g.lineTo(7.4 * s, 16.6 * s);
        g.quadTo(5.4 * s, 17.1 * s, 4.9 * s, 15.1 * s);
        g.lineTo(3.4 * s, 8.6 * s);
        g.quadTo(2.9 * s, 6.6 * s, 4.9 * s, 6 * s);
        g.lineTo(10.4 * s, 4.6 * s);
        g.quadTo(12.4 * s, 4.1 * s, 12.9 * s, 6.1 * s);
        g.lineTo(13.2 * s, 7 * s);
        break;
    case kShortcuts: // keyboard
        g.addRoundedRect({3 * s, 6 * s, 18 * s, 12 * s}, 3 * s, 3 * s);
        g.moveTo(7 * s, 10 * s); g.lineTo(9 * s, 10 * s);
        g.moveTo(11 * s, 10 * s); g.lineTo(13 * s, 10 * s);
        g.moveTo(15 * s, 10 * s); g.lineTo(17 * s, 10 * s);
        g.moveTo(7.5 * s, 14 * s); g.lineTo(16.5 * s, 14 * s);
        break;
    case kUpdates: // arrow into a tray
        g.moveTo(12 * s, 3.6 * s);
        g.lineTo(12 * s, 14.6 * s);
        g.moveTo(7.6 * s, 10.4 * s);
        g.lineTo(12 * s, 14.8 * s);
        g.lineTo(16.4 * s, 10.4 * s);
        g.moveTo(4 * s, 15.4 * s);
        g.lineTo(4 * s, 17.4 * s);
        g.quadTo(4 * s, 20 * s, 6.6 * s, 20 * s);
        g.lineTo(17.4 * s, 20 * s);
        g.quadTo(20 * s, 20 * s, 20 * s, 17.4 * s);
        g.lineTo(20 * s, 15.4 * s);
        break;
    case kActionsIcon: // stacked diamonds
        g.moveTo(10.8 * s, 3.9 * s);
        g.quadTo(12 * s, 3.1 * s, 13.2 * s, 3.9 * s);
        g.lineTo(19.6 * s, 7.9 * s);
        g.quadTo(20.7 * s, 8.6 * s, 19.6 * s, 9.3 * s);
        g.lineTo(13.2 * s, 13.3 * s);
        g.quadTo(12 * s, 14.1 * s, 10.8 * s, 13.3 * s);
        g.lineTo(4.4 * s, 9.3 * s);
        g.quadTo(3.3 * s, 8.6 * s, 4.4 * s, 7.9 * s);
        g.close();
        g.moveTo(3.9 * s, 13.6 * s);
        g.lineTo(10.8 * s, 18 * s);
        g.quadTo(12 * s, 18.8 * s, 13.2 * s, 18 * s);
        g.lineTo(20.1 * s, 13.6 * s);
        break;
    default: // kPrivacy: shield
        g.moveTo(12 * s, 3 * s);
        g.lineTo(19 * s, 6 * s);
        g.lineTo(19 * s, 11.5 * s);
        g.quadTo(19 * s, 17.5 * s, 12 * s, 21 * s);
        g.quadTo(5 * s, 17.5 * s, 5 * s, 11.5 * s);
        g.lineTo(5 * s, 6 * s);
        g.close();
        g.moveTo(9.2 * s, 12.2 * s);
        g.lineTo(11.1 * s, 14.1 * s);
        g.lineTo(14.9 * s, 10.1 * s);
        break;
    }
    g.translate(center.x - 12 * s, center.y - 12 * s);
    if (index == kAppearance) { // half of it is dark
        Path half;
        half.arcTo({4 * s, 4 * s, 16 * s, 16 * s}, 270, 180);
        half.close();
        half.translate(center.x - 12 * s, center.y - 12 * s);
        p.fillPath(half, color);
    }
    strokeGlyph(p, g, color, std::max(1.3, 1.8 * s));
}

struct SectionInfo {
    const char* key; // for --section, not shown
    const char* title;
    const char* change;   // what "Saved automatically" says after a restore
    int family;           // the sidebar keeps each one together
    uint32_t top, bottom; // the colours of the tile
    const char* keywords; // the filter takes English and Portuguese in any language
};

constexpr std::array<SectionInfo, 7> kSections = {{
    {"aparencia", trNoop("Appearance"),
     trNoop("Appearance section"), 0, 0x03c8e1, 0x03aac8,
     "aparência aparencia estilo tema escuro claro desfoque tingimento dock transparência transparencia vidro elegante moderno idioma "
     "appearance style theme dark light blur tint dock transparency glass elegant modern language"},
    {"busca", trNoop("Search"),
     trNoop("Search section"), 1, 0x2a9dff, 0x0a7bf0,
     "busca resultados categoria reef appimage permitir permissão permissao confiar web buscador endereço endereco dicionário dicionario internet "
     "search results category allow permission trust address dictionary online"},
    {"arquivos", trNoop("Files & Index"),
     trNoop("Files & Index section"), 1, 0xffa04f, 0xf9822b,
     "arquivos índice indice pastas incluir ignorar ocultos texto limite reindexar atualizar "
     "files index folders include ignore hidden text limit reindex update"},
    {"clipboard", trNoop("Clipboard"),
     trNoop("Clipboard section"), 1, 0x9f9ffe, 0x8480f6,
     "área de transferência area de transferencia histórico historico copiados limite limpar "
     "clipboard history copied limit clear"},
    {"atalhos", trNoop("Shortcuts"),
     trNoop("Shortcuts section"), 1, 0x6b7bee, 0x5b66d6,
     "atalhos global super espaço espaco alt ctrl personalizado conflito teclas rápidas rapidas "
     "shortcuts space custom conflict quick keys"},
    {"privacidade", trNoop("Privacy"),
     trNoop("Privacy section"), 2, 0x5d9dff, 0x3f86fb,
     "privacidade histórico historico buscas limpar aprendizado sugestões sugestoes zerar otimizar "
     "privacy history searches clear learning suggestions reset optimize"},
    {"atualizacoes", trNoop("Updates"),
     trNoop("Updates section"), 2, 0x3ccabb, 0x2fae9f,
     "atualizações atualizacoes atualizar versão versao nova novidades baixar automático automatico "
     "updates update version new news download automatic"},
}};

// The pages inside a section.
struct SubInfo {
    const char* key;
    int section;
    int sub; // a SettingsAppView::Sub
    const char* title;
};
constexpr std::array<SubInfo, 3> kSubs = {{
    {"arquivos/ignorados", kFiles, 1, trNoop("Ignored Folders and Types")},
    {"busca/appimages", kSearch, 2, trNoop("Allowed AppImages")},
    {"atalhos/teclas", kShortcuts, 3, trNoop("Quick Keys")},
}};

// An edition without the key of its releases has nothing to show in Updates.
bool sectionExists(size_t index)
{
    return static_cast<int>(index) != kUpdates || search_core::updates_available();
}

// Matches the overlay's 3-layer capsule rim (inner glow, lit hairline, dark outer edge).
void paintPreviewCapsuleRim(Painter& p, const RectF& rect, double radius, bool darkMode)
{
    const double r = std::clamp(radius, 0.0, std::min(rect.width, rect.height) * 0.5);
    if (rect.width < 4.0 || rect.height < 4.0 || r < 2.0)
        return;

    const double s = std::max(1.0, p.scale());
    const double shadeW = std::max(0.5, 1.0 / s);
    const double litStart = shadeW;
    const double litW = std::max(0.75, 1.0 / s);
    const double litEnd = litStart + litW;

    auto ringPath = [&](double a, double b) {
        Path path;
        path.setFillRule(Path::FillRule::EvenOdd);
        const RectF outer{rect.x + a, rect.y + a, rect.width - 2.0 * a, rect.height - 2.0 * a};
        if (outer.width <= 0.0 || outer.height <= 0.0)
            return path;
        const double ro = std::clamp(r - a, 0.0, std::min(outer.width, outer.height) * 0.5);
        path.addRoundedRect(outer, ro, ro);
        const RectF inner{rect.x + b, rect.y + b, rect.width - 2.0 * b, rect.height - 2.0 * b};
        if (inner.width > 0.0 && inner.height > 0.0) {
            const double ri = std::clamp(r - b, 0.0, std::min(inner.width, inner.height) * 0.5);
            path.addRoundedRect(inner, ri, ri);
        }
        return path;
    };

    auto litStops = [](double peak) -> std::vector<GradientStopF> {
        return {
            {0.000, {1.0, 1.0, 1.0, 1.000 * peak}},
            {0.250, {1.0, 1.0, 1.0, 0.419 * peak}},
            {0.500, {1.0, 1.0, 1.0, 0.000}},
            {0.750, {1.0, 1.0, 1.0, 0.256 * peak}},
            {1.000, {1.0, 1.0, 1.0, 0.350 * peak}},
        };
    };

    Path outerClip;
    outerClip.addRoundedRect(rect, r, r);
    const PointF gStart{rect.x, rect.y};
    const PointF gEnd{rect.x, rect.bottom()};
    const double glowScale = darkMode ? 1.0 : 0.35;

    Canvas2D c(p);
    c.save();
    c.clipToPath(outerClip);

    c.setComposite(Canvas2D::Composite::Screen);
    for (const auto& [a, b, alpha] : std::array<std::tuple<double, double, double>, 2>{{
             {litStart, litEnd + 1.2 / s, 0.055 * glowScale},
             {litEnd + 1.2 / s, litEnd + 2.6 / s, 0.025 * glowScale},
         }}) {
        c.save();
        c.clipToPath(ringPath(a, b));
        c.fillLinearGradient(litStops(alpha), gStart, gEnd, true, true);
        c.restore();
    }

    c.save();
    c.clipToPath(ringPath(litStart, litEnd));
    c.fillLinearGradient(litStops(0.46), gStart, gEnd, true, true);
    c.restore();

    c.setComposite(Canvas2D::Composite::SourceOver);
    const double shadePeak = darkMode ? 0.46 : 0.20;
    const std::vector<GradientStopF> shadeStops = {
        {0.000, {0.0, 0.0, 0.0, 0.300 * shadePeak}},
        {0.500, {0.0, 0.0, 0.0, 1.000 * shadePeak}},
        {1.000, {0.0, 0.0, 0.0, 0.300 * shadePeak}},
    };
    c.save();
    c.clipToPath(ringPath(0.0, shadeW));
    c.fillLinearGradient(shadeStops, gStart, gEnd, true, true);
    c.restore();

    c.restore();
}

// Rich miniature desktop wallpaper + window behind the search so live blur/theme changes pop unmistakably.
class PreviewDesktopScene : public View {
public:
    bool dark = true;

    void setDark(bool d)
    {
        if (dark != d) {
            dark = d;
            requestPaint();
        }
    }

protected:
    void paint(Painter& p) override
    {
        const double w = geometry().width;
        const double h = geometry().height;
        const RectF r{0, 0, w, h};
        if (w <= 1.0 || h <= 1.0)
            return;

        // Multi-stop diagonal desktop wallpaper.
        const Color bgTop = dark ? Color::rgb(0x0f2042) : Color::rgb(0x6fb7f0);
        const Color bgBot = dark ? Color::rgb(0x0d363c) : Color::rgb(0xdff1f7);
        p.fillRoundedRect(r, 0.0, LinearGradient::vertical(r, bgTop, bgBot));

        // Layered diagonal color ribbons for high-contrast refraction behind glass.
        Path wave1;
        wave1.moveTo(-20, h * 0.85);
        wave1.cubicTo(w * 0.22, h * 0.15, w * 0.56, h * 0.95, w + 20, h * 0.18);
        wave1.lineTo(w + 20, h + 20);
        wave1.lineTo(-20, h + 20);
        wave1.close();
        p.fillPath(wave1, Color::rgb(dark ? 0x2a6fe8 : 0x2f8cf2).withAlpha(dark ? 0.52 : 0.34));

        Path wave2;
        wave2.moveTo(w * 0.18, h + 10);
        wave2.cubicTo(w * 0.42, h * 0.08, w * 0.72, h * 0.68, w + 20, -10);
        wave2.lineTo(w + 20, h + 20);
        wave2.close();
        p.fillPath(wave2, Color::rgb(dark ? 0x1eb9a2 : 0x3ed4be).withAlpha(dark ? 0.44 : 0.36));

        p.fillEllipse({w * 0.06, -34, 190, 130}, Color::rgb(dark ? 0x7b56e6 : 0xffc66b).withAlpha(dark ? 0.48 : 0.42));
        p.fillEllipse({w * 0.66, h * 0.28, 220, 140}, Color::rgb(dark ? 0xe060a6 : 0x9b72f2).withAlpha(dark ? 0.36 : 0.28));

        // Crisp sample window positioned behind the pill/card edge so blur level is obvious.
        const RectF doc{w * 0.14, 16, w * 0.38, h - 32};
        const Color docFill = dark ? Color::rgb(0x181c28).withAlpha(0.84) : Color::rgb(0xffffff).withAlpha(0.88);
        const Color docEdge = dark ? Color::rgb(0xffffff).withAlpha(0.18) : Color::rgb(0x000000).withAlpha(0.12);
        p.fillRoundedRect(doc, 9.0, docFill);
        p.strokeRoundedRect(doc, 9.0, docEdge, 1.0);
        p.fillEllipse({doc.x + 10, doc.y + 9, 6.5, 6.5}, Color::rgb(0xff605c));
        p.fillEllipse({doc.x + 21, doc.y + 9, 6.5, 6.5}, Color::rgb(0xffbd44));
        p.fillEllipse({doc.x + 32, doc.y + 9, 6.5, 6.5}, Color::rgb(0x00ca4e));
        p.drawHorizontalLine(doc.x + 1, doc.y + 22, doc.width - 2, docEdge);

        const Color ink = dark ? Color::rgb(0xffffff) : Color::rgb(0x1a2230);
        p.fillRoundedRect({doc.x + 12, doc.y + 32, 84, 7}, 3.5, Color::rgb(0x3a90ff).withAlpha(0.90));
        for (int i = 0; i < 6; ++i) {
            const double lw = doc.width * (0.68 - (i % 3) * 0.14);
            p.fillRoundedRect({doc.x + 12, doc.y + 48 + i * 14, lw, 4.5}, 2.2, ink.withAlpha(0.55));
        }

        // Crisp high-contrast stripes on the right so blur transitions read clearly across both sides.
        for (int i = 0; i < 5; ++i) {
            const double sx = w * 0.64 + i * 32;
            const Color sc = (i % 2 == 0) ? Color::rgb(0xffb84d) : Color::rgb(0xffffff);
            p.fillRoundedRect({sx, static_cast<double>(20 + (i % 2) * 18), 14.0, h - 54.0}, 5.0, sc.withAlpha(dark ? 0.56 : 0.62));
        }

        // Small desktop folder icon on far left edge (unblurred reference outside the glass).
        const RectF fi{16, 22, 28, 22};
        p.fillRoundedRect(fi, 5.0, Color::rgb(0x4ea1ff).withAlpha(0.95));
        p.fillRoundedRect({fi.x, fi.y - 3, 12, 7}, 3.0, Color::rgb(0x73b6ff).withAlpha(0.95));
    }
};

// Live visual preview widget rendering the actual search pill & card with real frosted blur.
class AppearancePreview : public View {
public:
    AppearancePreview()
    {
        setClipsChildren(true);
        setChildClipRadius(kGroupRadius);

        m_scene = addChild<PreviewDesktopScene>();

        for (auto& slot : m_slots) {
            slot.clip = addChild<View>();
            slot.clip->setClipsChildren(true);
            slot.blur = slot.clip->addChild<FastBlurredCopy>(10.0);
            slot.scene = slot.blur->setContent<PreviewDesktopScene>();
        }

        m_fg = addChild<PreviewForeground>(*this);

        m_placeholder = m_fg->addChild<Label>(tr("Search"));
        m_placeholder->setFontSize(13.2);
        m_placeholder->setWeight(450);
        m_placeholder->setVerticallyCentered(true);

        static constexpr std::array<const char*, 3> kTitles{{trNoop("Applications"), trNoop("Files"), trNoop("Actions")}};
        static constexpr std::array<const char*, 3> kHints{{"Ctrl+1", "Ctrl+2", "Ctrl+3"}};
        for (size_t i = 0; i < 3; ++i) {
            m_rowTitles[i] = m_fg->addChild<Label>(tr(kTitles[i]));
            m_rowTitles[i]->setFontSize(12.2);
            m_rowTitles[i]->setWeight(i == 0 ? 550 : 480);
            m_rowTitles[i]->setVerticallyCentered(true);

            m_rowHints[i] = m_fg->addChild<Label>(kHints[i]);
            m_rowHints[i]->setFontSize(10.8);
            m_rowHints[i]->setTextAlignment(Label::TextAlignment::Right);
            m_rowHints[i]->setVerticallyCentered(true);
        }

        refreshState(SearchConfig{});
    }

    std::string style = "golden-gate";
    std::string theme = "auto";
    int blurStrength = SearchConfig::kDefaultBlurStrength;
    double tint = SearchConfig::kDefaultGlassTint / 100.0;
    bool dockScale = false;

    bool effectiveDark() const
    {
        return theme == "dark" ? true : theme == "light" ? false : isDarkUi();
    }

    double heightForWidth(double) const override { return 172.0; }

    void refreshState(const SearchConfig& config)
    {
        const bool oldDark = m_scene->dark;
        style = config.visual_style;
        theme = config.theme;
        blurStrength = config.blur_strength;
        tint = glassTintOf(config);
        dockScale = config.follow_dock_tint;
        const bool dark = effectiveDark();
        const double blurRadius = (blurStrength / 100.0) * 20.0;

        m_scene->setDark(dark);
        for (auto& slot : m_slots) {
            slot.scene->setDark(dark);
            slot.blur->setRadius(blurRadius);
            if (oldDark != dark)
                slot.blur->contentChanged();
        }

        const Color fg = dark ? Color::rgb(0xffffff) : Color::rgb(0x15171a);
        m_placeholder->setColor(fg.withAlpha(dark ? 0.62 : 0.56));
        for (size_t i = 0; i < 3; ++i) {
            m_rowTitles[i]->setColor(fg.withAlpha(i == 0 ? 0.96 : 0.86));
            m_rowHints[i]->setColor(fg.withAlpha(dark ? 0.48 : 0.50));
        }

        layoutPreviewParts();
        requestPaint();
        m_fg->requestPaint();
    }

protected:
    void layout() override
    {
        layoutPreviewParts();
        for (auto& slot : m_slots)
            slot.blur->contentChanged();
    }

private:
    struct GlassSlot {
        View* clip = nullptr;
        FastBlurredCopy* blur = nullptr;
        PreviewDesktopScene* scene = nullptr;
    };

    class PreviewForeground : public View {
    public:
        explicit PreviewForeground(AppearancePreview& owner) : m_owner(owner) {}

    protected:
        void paint(Painter& p) override { m_owner.paintForeground(p); }

    private:
        AppearancePreview& m_owner;
    };

    struct GeometryCache {
        bool classic = false;
        RectF pill;
        RectF card;
        std::array<RectF, 4> buttons{};
    };

    GeometryCache computeGeometry() const
    {
        GeometryCache g;
        const double w = geometry().width;
        const double h = geometry().height;
        g.classic = (style == "classic");
        if (g.classic) {
            const double pillH = 38.0;
            const double btnD = 38.0;
            const double gap = 7.0;
            const double pillW = std::clamp(w * 0.42, 180.0, 260.0);
            const double totalW = pillW + 4.0 * (gap + btnD);
            const double x0 = (w - totalW) * 0.5;
            const double y0 = (h - pillH) * 0.5;
            g.pill = {x0, y0, pillW, pillH};
            for (size_t i = 0; i < 4; ++i)
                g.buttons[i] = {x0 + pillW + gap + i * (btnD + gap), y0, btnD, btnD};
        } else {
            const double pw = std::clamp(w * 0.62, 260.0, 380.0);
            const double ph = 36.0;
            const double gap = 7.0;
            const double ch = 98.0;
            const double x0 = (w - pw) * 0.5;
            const double y0 = (h - (ph + gap + ch)) * 0.5;
            g.pill = {x0, y0, pw, ph};
            g.card = {x0, y0 + ph + gap, pw, ch};
        }
        return g;
    }

    void layoutPreviewParts()
    {
        const double w = geometry().width;
        const double h = geometry().height;
        if (w <= 2.0 || h <= 2.0)
            return;
        m_scene->setGeometry({0, 0, w, h});
        m_fg->setGeometry({0, 0, w, h});

        const GeometryCache g = computeGeometry();
        auto placeSlot = [&](size_t idx, const RectF& rect, double radius, bool visible) {
            GlassSlot& slot = m_slots[idx];
            slot.clip->setVisible(visible);
            if (!visible)
                return;
            slot.clip->setGeometry(rect);
            slot.clip->setChildClipRadius(radius);
            slot.blur->setGeometry({-rect.x, -rect.y, w, h});
        };

        placeSlot(0, g.pill, g.pill.height * 0.5, true);
        if (g.classic) {
            for (size_t i = 0; i < 4; ++i)
                placeSlot(1 + i, g.buttons[i], g.buttons[i].height * 0.5, true);
            m_placeholder->setGeometry({g.pill.x + 36, g.pill.y, std::max(0.0, g.pill.width - 48), g.pill.height});
            for (size_t i = 0; i < 3; ++i) {
                m_rowTitles[i]->setVisible(false);
                m_rowHints[i]->setVisible(false);
            }
        } else {
            placeSlot(1, g.card, 16.0, true);
            for (size_t i = 2; i < 5; ++i)
                placeSlot(i, {0, 0, 0, 0}, 0.0, false);

            m_placeholder->setGeometry({g.pill.x + 38, g.pill.y, std::max(0.0, g.pill.width - 52), g.pill.height});
            double ry = g.card.y + 4.0;
            for (size_t i = 0; i < 3; ++i) {
                m_rowTitles[i]->setVisible(true);
                m_rowHints[i]->setVisible(true);
                m_rowTitles[i]->setGeometry({g.card.x + 36, ry, std::max(0.0, g.card.width - 102), 30.0});
                m_rowHints[i]->setGeometry({g.card.right() - 62, ry, 48.0, 30.0});
                ry += 30.0;
            }
        }
    }

    void paintForeground(Painter& p)
    {
        const double w = geometry().width;
        const double h = geometry().height;
        if (w <= 2.0 || h <= 2.0)
            return;

        const bool dark = effectiveDark();
        const double dockAmount = elegant::dockGlassAmount(tint);
        const double boost = elegant::dockGlassBlend(dockAmount, -0.06, 0.04, 0.14);
        const auto tintAlpha = [&](double base) {
            return dockScale ? base + boost : std::lerp(base - 0.22, 1.0, tint);
        };
        const Color pillTint = dark ? Color::rgb(0x101218).withAlpha(tintAlpha(0.40))
                                    : Color::rgb(0xffffff).withAlpha(tintAlpha(0.44));
        const Color cardTint = dark ? Color::rgb(0x171921).withAlpha(tintAlpha(0.46))
                                    : Color::rgb(0xf8fbff).withAlpha(tintAlpha(0.50));
        const GeometryCache g = computeGeometry();
        const Color fg = dark ? Color::rgb(0xffffff) : Color::rgb(0x15171a);

        // Pill fill + 3-layer rim + lens icon
        p.fillRoundedRect(g.pill, g.pill.height * 0.5, pillTint);
        paintPreviewCapsuleRim(p, g.pill, g.pill.height * 0.5, dark);
        drawNavIcon(p, kSearch, {g.pill.x + 20, g.pill.y + g.pill.height * 0.5}, fg.withAlpha(0.78), 15.0);

        if (g.classic) {
            constexpr std::array<int, 4> kIcons{{0, kFiles, kActionsIcon, kClipboard}};
            for (size_t i = 0; i < 4; ++i) {
                const RectF& br = g.buttons[i];
                const double rad = br.height * 0.5;
                p.fillRoundedRect(br, rad, pillTint);
                paintPreviewCapsuleRim(p, br, rad, dark);
                const PointF bc{br.x + br.width * 0.5, br.y + br.height * 0.5};
                if (kIcons[i] == 0) {
                    constexpr double s = 14.0 / 24.0;
                    Path apps = appsGlyph(s);
                    apps.translate(bc.x - 12 * s, bc.y - 12 * s);
                    p.strokePath(apps, fg.withAlpha(0.84), 1.4, LineCap::Round, LineJoin::Round);
                } else {
                    drawNavIcon(p, kIcons[i], bc, fg.withAlpha(0.84), 14.0);
                }
            }
        } else {
            p.fillRoundedRect(g.card, 16.0, cardTint, Corners::Continuous);
            paintPreviewCapsuleRim(p, g.card, 16.0, dark);

            // Active selection pill on first row
            p.fillRoundedRect({g.card.x + 6, g.card.y + 4, g.card.width - 12, 30},
                              9.0, fg.withAlpha(dark ? 0.13 : 0.09));

            constexpr std::array<int, 3> kRowIcons{{0, kFiles, kActionsIcon}};
            double ry = g.card.y + 4.0;
            for (size_t i = 0; i < 3; ++i) {
                const PointF ic{g.card.x + 21, ry + 15.0};
                if (kRowIcons[i] == 0) {
                    constexpr double s = 14.0 / 24.0;
                    Path apps = appsGlyph(s);
                    apps.translate(ic.x - 12 * s, ic.y - 12 * s);
                    p.strokePath(apps, fg.withAlpha(0.88), 1.4, LineCap::Round, LineJoin::Round);
                } else {
                    drawNavIcon(p, kRowIcons[i], ic, fg.withAlpha(i == 0 ? 0.92 : 0.78), 14.0);
                }
                ry += 30.0;
            }
        }

        // Crisp outer frame
        p.strokeRoundedRect({0.5, 0.5, std::max(0.0, w - 1.0), std::max(0.0, h - 1.0)},
                            kGroupRadius, uiInk().withAlpha(isDarkUi() ? 0.11 : 0.10), 1);
    }

    PreviewDesktopScene* m_scene = nullptr;
    std::array<GlassSlot, 5> m_slots{};
    PreviewForeground* m_fg = nullptr;
    Label* m_placeholder = nullptr;
    std::array<Label*, 3> m_rowTitles{};
    std::array<Label*, 3> m_rowHints{};
};

class ShortcutCaptureView : public View {
public:
    std::function<void(int keycode, uint32_t keysym, int modifiers)> onCaptured;
    std::function<void()> onCancelled;

    ShortcutCaptureView()
    {
        m_hint = addText(*this, tr("Press the new combination (Esc cancels)"), 12, 450, followingInk(0.92));
        m_hint->setTextAlignment(Label::TextAlignment::Center);
        m_hint->setVerticallyCentered(true);
    }
    void setWaiting(bool waiting)
    {
        m_waiting = waiting;
        if (waiting) setFocus();
        requestPaint();
    }
    bool waiting() const { return m_waiting; }
    bool acceptsFocus() const override { return true; }
    bool acceptsPointer() const override { return true; }
    SizeF sizeHint() const override { return {180, 30}; }

protected:
    void layout() override { m_hint->setGeometry({12, 0, std::max(0.0, geometry().width - 24), geometry().height}); }
    void pointerPress(const PointerEvent&) override
    {
        if (m_waiting) setFocus();
    }
    bool keyPress(const KeyEvent& e) override
    {
        if (!m_waiting) return false;
        if (e.key == key::Escape && e.modifiers == 0) {
            m_waiting = false;
            requestPaint();
            if (onCancelled) onCancelled();
            return true;
        }
        // Ignore lone modifier keys until the main key is pressed.
        const bool isMod = e.key == 0xffe1 || e.key == 0xffe2 || e.key == 0xffe3 || e.key == 0xffe4
            || e.key == 0xffe9 || e.key == 0xffea || e.key == 0xffeb || e.key == 0xffec
            || e.key == 0xfe03;
        if (isMod)
            return true;
        int mods = 0;
        if (e.modifiers & ShiftModifier) mods |= 1;
        if (e.modifiers & ControlModifier) mods |= 2;
        if (e.modifiers & AltModifier) mods |= 4;
        if (e.modifiers & SuperModifier) mods |= 8;
        m_waiting = false;
        requestPaint();
        if (onCaptured) onCaptured(static_cast<int>(e.keycode), e.key, mods);
        return true;
    }
    void paint(Painter& p) override
    {
        if (!m_waiting) return;
        const RectF r{0.5, 0.5, geometry().width - 1.0, geometry().height - 1.0};
        p.fillRoundedRect(r, r.height * 0.5, Theme::current().highlight.withAlpha(0.20));
        p.strokeRoundedRect(r, r.height * 0.5, Theme::current().highlight.withAlpha(0.85), 2);
    }

private:
    Label* m_hint = nullptr;
    bool m_waiting = false;
};

struct UndoEntry {
    SearchConfig before;
    SearchConfig after;
    const char* label; // untranslated: the language may change before the undo
};

class SettingsAppView : public View {
public:
    // An AppImage may have been allowed while this window was open.
    void refreshAllowed()
    {
        if (m_place.section == kSearch && m_usageStore && m_usageStore->allowed_appimages() != m_shownAllowed)
            rebuildPage();
    }

    SettingsAppView(Window& window, const std::string& start, bool headless)
        : m_window(window)
        , m_systemTheme(Theme::current())
        , m_headless(headless)
        , m_toast(&window)
    {
        m_window.setTitle(tr("Search Preferences"));
        m_window.setMinimumSize({kMinWidth, kMinHeight});
        m_window.setUserResizable(true);
        m_window.setRestoreId(std::string(search_core::kPackage) + "-settings");
        m_window.setBackgroundColor(Color{0, 0, 0, 0});

        m_corruptOnOpen = SearchConfig::is_corrupt_json();
        m_config = SearchConfig::load();
        m_defaults = SearchConfig();
        m_shownLanguage = m_config.ui_language;
        m_languageTimer.setSingleShot(true);
        m_languageTimer.onTimeout = [this] { retranslate(); };
        applyThemeFromConfig();
        applyGlass(m_config);
        m_themeWatch = Theme::changed().connect([this] { followSystemTheme(); });

        try {
            m_usageStore = std::make_unique<UsageStateStore>();
            m_quickKeys = m_usageStore->quick_keys();
        } catch (const std::exception&) {
        }

        if (!m_headless) {
            try {
                m_currentShortcut = search_core::current_shortcut();
            } catch (const std::exception&) {
            }
        }

        setClickFocusOnly(true);
        // The header drawn over the page would show the corner of the window square.
        setClipsChildren(true);
        setChildClipRadius(Theme::current().windowRadius);
        // The page scrolls under the header, which blurs what passes below it.
        m_scroll = addChild<ScrollView>();
        m_scroll->setVerticalBarPolicy(ScrollView::BarPolicy::AsNeeded);
        m_scroll->setVerticalBarPadding(kHeaderHeight + 4, 4);
        m_scroll->setBottomCornerRadius(Theme::current().windowRadius);
        m_backdrop = addChild<HeaderBackdrop>(m_scroll);

        // Native Cutefish window header (compositor-matched controls, drag, maximize).
        m_header = addChild<WindowHeader>(kHeaderHeight);
        m_header->setButtonsCentered(true);
        m_header->setButtonMargin(12.0);
        m_header->setContentUnderButtons(true);

        m_navigation = addChild<NavigationButtons>();
        m_navigation->back()->onClicked = [this] { travel(-1); };
        m_navigation->forward()->onClicked = [this] { travel(1); };
        m_titleLabel = addText(*this, "", 14, 600, followingInk(0.95));
        m_titleLabel->setVerticallyCentered(true);

        m_statusLabel = addText(*this, "", 11.6, 400, followingMode(uiMuted));
        m_statusLabel->setVerticallyCentered(true);
        m_statusTimer.setSingleShot(true);
        m_statusTimer.onTimeout = [this] { clearStatus(); };
        m_undoBtn = addChild<PillButton>(tr("Undo"));
        m_undoBtn->setVisible(false);
        m_undoBtn->onClicked = [this] { undoLast(); };

        // Sidebar controls.
        m_searchField = addChild<SearchField>(tr("Search preferences"));
        m_searchField->setFill(ColorRecipe([](const ColorProvider&) {
            return isDarkUi() ? Color::rgb(0xffffff).withAlpha(0.09) : Color::rgb(0x000000).withAlpha(0.06);
        }));
        m_searchField->setPlaceholderColor(followingInk(0.66));
        m_searchField->onTextEdited = [this] { filterNav(); };
        m_nothingLabel = addText(*this, tr("Nothing found"), 12, 400, followingMode(uiMuted));
        m_nothingLabel->setTextAlignment(Label::TextAlignment::Center);
        m_nothingLabel->setVisible(false);

        for (size_t i = 0; i < kSections.size(); ++i) {
            const SectionInfo& info = kSections[i];
            auto* item = addChild<NavItemView>(static_cast<int>(i), drawNavIcon, Color::rgb(info.top),
                                               Color::rgb(info.bottom), tr(info.title));
            item->onClicked = [this, i] { go({static_cast<int>(i), Sub::None}); };
            m_navItems[i] = item;
        }

        m_pollTimer.onTimeout = [this] { pollIndexStatus(); };

        // The quick keys also list the actions of galantis-libre-actions.
        m_actionCatalog.refresh(std::chrono::seconds(0));
        m_updateTimer.onTimeout = [this] { showUpdateState(); };
        m_actionTimer.onTimeout = [this] {
            if (!m_actionCatalog.refresh(std::chrono::seconds(30)))
                return;
            if (m_place.section == kShortcuts)
                rebuildPage();
        };
        if (!m_headless)
            m_actionTimer.start(2s);

        m_window.setHeaderDarkMode(isDarkUi());
        m_history = {placeOf(start).value_or(Place{})};
        filterNav();
        show(m_history.front());
        refreshIndexStatus();

        if (m_corruptOnOpen && SearchConfig::has_valid_backup()) {
            setStatus(tr("The previous file was damaged. A backup copy is available."), StatusKind::Error);
            m_toast.show(tr("The previous preferences were damaged"), Toast::Long, tr("Restore Copy"), [this] {
                if (SearchConfig::restore_backup()) {
                    m_config = SearchConfig::load();
                    followLanguage();
                    notifyReloadConfig();
                    rebuildPage();
                    setStatus(tr("Backup copy restored"), StatusKind::Ok);
                }
            });
        }
    }

    // A section, or a page inside it, by its name for the command line.
    bool open(const std::string& name)
    {
        const auto place = placeOf(name);
        if (place)
            go(*place);
        return place.has_value();
    }

    void showConfirmSampleForTest()
    {
        openConfirmDialog(tr("Reset suggestions by usage?"),
                          tr("This resets the learned order of the items you open most. Your files and quick keys are kept."),
                          tr("Reset Now"), true, [] {});
    }

    bool acceptsFocus() const override { return true; }

    // Takes all the text again, in the language in use.
    void retranslate()
    {
        m_window.setTitle(tr("Search Preferences"));
        m_searchField->setPlaceholder(tr("Search preferences"));
        m_nothingLabel->setText(tr("Nothing found"));
        for (size_t i = 0; i < kSections.size(); ++i)
            m_navItems[i]->setText(tr(kSections[i].title));
        m_undoBtn->setText(tr("Undo"));
        if (!m_headless) {
            m_actionCatalog.refresh(std::chrono::seconds(0));
            try {
                m_currentShortcut = search_core::current_shortcut();
            } catch (const std::exception&) {
            }
        }
        if (m_pendingReindex)
            setStatus(tr("Saved — click Reindex Now to update the folders"), StatusKind::Warning);
        else if (!m_undoStack.empty() && !m_statusLabel->text().empty())
            setStatus(format(tr("Saved automatically: {change}"), {{"change", tr(m_undoStack.back().label)}}),
                      StatusKind::Ok);
        else
            clearStatus();
        m_titleLabel->setText(titleOf(m_place));
        rebuildPage();
        updateIndexWidgets();
        requestLayout();
    }

protected:
    bool keyPress(const KeyEvent& e) override
    {
        const uint32_t modifiers = e.modifiers & (ControlModifier | AltModifier | ShiftModifier | SuperModifier);
        if (modifiers == ControlModifier && (e.key == 'z' || e.key == 'Z')) {
            undoLast();
            return true;
        }
        if (modifiers == ControlModifier && (e.key == 'f' || e.key == 'F')) {
            m_searchField->setFocus();
            m_searchField->selectAll();
            return true;
        }
        if (modifiers == AltModifier && (e.key == key::Left || e.key == key::Right)) {
            travel(e.key == key::Left ? -1 : 1);
            return true;
        }
        return false;
    }

    void layout() override
    {
        const double w = geometry().width;
        const double h = geometry().height;

        // Sidebar
        m_searchField->setGeometry({10, kHeaderHeight + 8, kSidebarWidth - 20, 30});
        double y = kHeaderHeight + 48;
        int family = -1;
        for (size_t i = 0; i < m_navItems.size(); ++i) {
            NavItemView* item = m_navItems[i];
            if (!item->isVisible())
                continue;
            if (family >= 0 && kSections[i].family != family)
                y += 16;
            family = kSections[i].family;
            item->setGeometry({10, y, kSidebarWidth - 20, 34});
            y += 36;
        }
        m_nothingLabel->setGeometry({10, y + 8, kSidebarWidth - 20, 18});

        // Page and header
        const double pageW = std::max(0.0, w - kSidebarWidth);
        m_scroll->setGeometry({kSidebarWidth, 0, pageW, h});
        m_backdrop->setGeometry({kSidebarWidth, 0, pageW, kHeaderHeight});
        m_header->setGeometry({0, 0, w, kHeaderHeight});
        const SizeF nav = m_navigation->sizeHint();
        m_navigation->setGeometry({kSidebarWidth + 10, std::round((kHeaderHeight - nav.height) * 0.5), nav.width, nav.height});
        const double titleX = kSidebarWidth + 10 + nav.width + 12;
        double right = w - 14;
        if (m_undoBtn->isVisible()) {
            const double undoW = m_undoBtn->sizeHint().width;
            m_undoBtn->setGeometry({right - undoW, (kHeaderHeight - 28) * 0.5, undoW, 28});
            right -= undoW + 12;
        }
        const double titleW = std::min(std::ceil(m_titleLabel->sizeHint().width), std::max(0.0, right - titleX));
        m_titleLabel->setGeometry({titleX, 0, titleW, kHeaderHeight});
        const double statusRoom = std::max(0.0, right - titleX - titleW - 32);
        const double statusW = std::min(std::ceil(m_statusLabel->sizeHint().width), statusRoom);
        m_statusLabel->setGeometry({right - statusW, 0, statusW, kHeaderHeight});

        // Keep compositor blur rect synced to the resizable window body.
        m_window.setBackgroundBlur({0, 0, w, h}, Theme::current().windowRadius);
    }

    void childrenLaidOut() override
    {
        // A page made again stays where it was.
        if (const auto position = std::exchange(m_keepScroll, std::nullopt))
            m_scroll->setScrollPosition(*position);
        // The control with the focus may have gone with its page, and the
        // shortcuts of the window need one.
        if (!m_window.focusView())
            setFocus();
    }

    void paint(Painter& p) override
    {
        const double w = geometry().width;
        const double h = geometry().height;
        const Theme& theme = Theme::current();
        p.save();
        p.clipRoundedRect({0, 0, w, h}, theme.windowRadius,
                          theme.continuousCorners ? Corners::Continuous : Corners::Circular);

        // As in the settings of the system: glass in the sidebar, solid content.
        // Over the glass, a veil like the one of the pill of the search keeps the
        // sections readable when what is behind has the opposite tone.
        const RectF sidebar{0, 0, kSidebarWidth, h};
        if (!m_window.backgroundGlassAvailable())
            p.fillRect(sidebar, theme.alternateBackground);
        else
            p.fillRect(sidebar, theme.darkMode ? Color::rgb(0x1e1e22).withAlpha(0.45)
                                               : Color::rgb(0xf8faff).withAlpha(0.62));
        p.fillRect({kSidebarWidth, 0, w - kSidebarWidth, h}, theme.background);
        p.drawVerticalLine(kSidebarWidth, 0, h, uiDivider());
        p.restore();
    }

private:
    enum class StatusKind { Ok, Warning, Error };
    enum class Sub { None, Ignored, Allowed, QuickKeys };
    struct Place {
        int section = 0;
        Sub sub = Sub::None;
        PointF scroll{};
        bool same(const Place& other) const { return section == other.section && sub == other.sub; }
    };

    static std::optional<Place> placeOf(const std::string& name)
    {
        for (const SubInfo& info : kSubs) {
            if (name == info.key)
                return Place{info.section, static_cast<Sub>(info.sub)};
        }
        for (size_t i = 0; i < kSections.size(); ++i) {
            if (name == kSections[i].key && sectionExists(i))
                return Place{static_cast<int>(i), Sub::None};
        }
        return std::nullopt;
    }

    static std::string titleOf(const Place& place)
    {
        for (const SubInfo& info : kSubs) {
            if (static_cast<Sub>(info.sub) == place.sub)
                return tr(info.title);
        }
        return tr(kSections[place.section].title);
    }

    // Beside the title. What went well leaves by itself; the rest stays until
    // the next change.
    void setStatus(std::string text, StatusKind kind)
    {
        m_statusLabel->setText(std::move(text));
        m_statusLabel->setColor(followingMode(kind == StatusKind::Error ? uiDangerInk
                                              : kind == StatusKind::Warning ? uiWarningInk : uiMuted));
        if (kind == StatusKind::Ok)
            m_statusTimer.start(5s);
        else
            m_statusTimer.stop();
        requestLayout();
    }
    void clearStatus()
    {
        m_statusTimer.stop();
        m_statusLabel->setText("");
    }

    // The text changes at once; the widgets of the page only after the
    // current event, which may come from one of them.
    void followLanguage()
    {
        const std::string before = search_core::ui_language();
        search_core::use_language(m_config.ui_language);
        if (search_core::ui_language() != before || m_config.ui_language != m_shownLanguage)
            m_languageTimer.start(0ms);
        m_shownLanguage = m_config.ui_language;
    }

    void applyThemeFromConfig()
    {
        m_applyingTheme = true;
        Theme::setCurrent(themeForChoice(m_systemTheme, m_config.theme));
        m_applyingTheme = false;
    }

    // The system changed its appearance: the mode, the window buttons, the accent.
    void followSystemTheme()
    {
        if (m_applyingTheme)
            return;
        m_systemTheme = Theme::current();
        applyThemeFromConfig();
        applyGlass(m_config);
        m_window.setHeaderDarkMode(isDarkUi());
        requestPaint();
        rebuildPage();
    }

    // The glass of the search. The content is painted solid over it, so it only
    // shows in the sidebar; the outline of the window stays the one of the system.
    void applyGlass(const SearchConfig& config)
    {
        m_window.setBackgroundGlass(elegant::buildGlassMaterial(
            isDarkUi(), glassTintOf(config), config.follow_dock_tint, config.blur_strength, 0.0));
    }

    void notifyReloadConfig()
    {
        if (m_headless) return;
        search_core::send_ipc_message(search_core::ui_socket_path(), Json::object({{"op", "reload_config"}}), 0.5);
        search_core::send_ipc_message(search_core::daemon_socket_path(), Json::object({{"cmd", "reload_config"}}), 0.5);
    }

    bool commitConfigChange(const SearchConfig& next, const char* label, bool recordUndo = true,
                            bool needsReindexNotice = false)
    {
        const auto issues = next.validate();
        if (!issues.empty()) {
            setStatus(issues.front().message, StatusKind::Error);
            return false;
        }
        const SearchConfig previous = m_config;
        try {
            next.save();
        } catch (const std::exception& err) {
            setStatus(err.what(), StatusKind::Error);
            return false;
        }
        m_config = next;
        if (recordUndo) {
            m_undoStack.push_back({previous, m_config, label});
            if (m_undoStack.size() > 25)
                m_undoStack.erase(m_undoStack.begin());
            m_undoBtn->setVisible(!m_undoStack.empty());
        }
        followLanguage();
        if (previous.theme != m_config.theme) {
            applyThemeFromConfig();
            m_window.setHeaderDarkMode(isDarkUi());
            requestPaint();
        }
        if (previous.blur_strength != m_config.blur_strength || previous.theme != m_config.theme
            || previous.glass_tint != m_config.glass_tint || previous.follow_dock_tint != m_config.follow_dock_tint)
            applyGlass(m_config);
        if (previous.max_clipboard_items > m_config.max_clipboard_items && !m_headless) {
            search_core::send_ipc_message(search_core::ui_socket_path(), Json::object({{"op", "prune_clipboard"}}), 0.8);
        }
        notifyReloadConfig();
        if (needsReindexNotice) {
            m_pendingReindex = true;
            updateIndexWidgets();
            setStatus(tr("Saved — click Reindex Now to update the folders"), StatusKind::Warning);
        } else {
            setStatus(format(tr("Saved automatically: {change}"), {{"change", tr(label)}}), StatusKind::Ok);
        }
        return true;
    }

    void undoLast()
    {
        if (m_undoStack.empty()) return;
        const UndoEntry entry = m_undoStack.back();
        m_undoStack.pop_back();
        m_undoBtn->setVisible(!m_undoStack.empty());
        try {
            entry.before.save();
            m_config = entry.before;
            followLanguage();
            applyThemeFromConfig();
            applyGlass(m_config);
            m_window.setHeaderDarkMode(isDarkUi());
            notifyReloadConfig();
            rebuildPage();
            clearStatus();
            m_toast.show(format(tr("Undone: {change}"), {{"change", tr(entry.label)}}), Toast::Short);
        } catch (const std::exception& err) {
            setStatus(err.what(), StatusKind::Error);
        }
    }

    void confirmRestoreAll()
    {
        openConfirmDialog(tr("Restore all defaults?"),
                          tr("All preferences go back to their initial values. Your actions and quick keys are kept."),
                          tr("Restore All"), true, [this] {
                              SearchConfig reset;
                              if (commitConfigChange(reset, trNoop("defaults restored"), true, true)) {
                                  rebuildPage();
                                  m_toast.show(tr("Defaults restored"), Toast::Normal, tr("Undo"), [this] { undoLast(); });
                              }
                          });
    }

    void restoreCurrentSection()
    {
        SearchConfig next = m_config;
        switch (m_place.section) {
        case kAppearance:
            next.visual_style = m_defaults.visual_style;
            next.theme = m_defaults.theme;
            next.ui_language = m_defaults.ui_language;
            next.blur_strength = m_defaults.blur_strength;
            next.glass_tint = m_defaults.glass_tint;
            next.follow_dock_tint = m_defaults.follow_dock_tint;
            break;
        case kSearch:
            next.max_results_per_category = m_defaults.max_results_per_category;
            next.enable_reef_apps = m_defaults.enable_reef_apps;
            next.appimage_action = m_defaults.appimage_action;
            next.enable_plocate_fallback = m_defaults.enable_plocate_fallback;
            next.enable_web_search = m_defaults.enable_web_search;
            next.web_search_url = m_defaults.web_search_url;
            next.enable_dictionary_online = m_defaults.enable_dictionary_online;
            break;
        case kFiles:
            next.indexed_dirs = m_defaults.indexed_dirs;
            next.excluded_dirs = m_defaults.excluded_dirs;
            next.excluded_paths = m_defaults.excluded_paths;
            next.excluded_extensions = m_defaults.excluded_extensions;
            next.index_hidden_files = m_defaults.index_hidden_files;
            next.index_file_contents = m_defaults.index_file_contents;
            next.max_content_file_kb = m_defaults.max_content_file_kb;
            next.max_indexed_files = m_defaults.max_indexed_files;
            break;
        case kClipboard:
            next.enable_clipboard_history = m_defaults.enable_clipboard_history;
            next.max_clipboard_items = m_defaults.max_clipboard_items;
            break;
        case kPrivacy:
            next.save_search_history = m_defaults.save_search_history;
            break;
        case kUpdates:
            next.updates = m_defaults.updates;
            break;
        default:
            return;
        }
        if (commitConfigChange(next, kSections[m_place.section].change, true, m_place.section == kFiles)) {
            rebuildPage();
            m_toast.show(tr("Section restored"), Toast::Normal, tr("Undo"), [this] { undoLast(); });
        }
    }

    void filterNav()
    {
        const std::string q = search_core::casefold(search_core::strip(m_searchField->text()));
        int firstMatch = -1;
        for (size_t i = 0; i < kSections.size(); ++i) {
            const bool match = sectionExists(i) && (q.empty()
                    || search_core::casefold(tr(kSections[i].title)).find(q) != std::string::npos
                    || search_core::casefold(kSections[i].keywords).find(q) != std::string::npos);
            m_navItems[i]->setVisible(match);
            if (match && firstMatch < 0)
                firstMatch = static_cast<int>(i);
        }
        m_nothingLabel->setVisible(firstMatch < 0);
        requestLayout();
        if (!m_navItems[m_place.section]->isVisible() && firstMatch >= 0) {
            // Typing is not a visit: only the last section found is remembered.
            m_history[m_visit] = {firstMatch, Sub::None};
            show(m_history[m_visit]);
        }
    }

    void go(Place place)
    {
        if (place.same(m_place))
            return;
        m_history[m_visit].scroll = m_scroll->scrollPosition();
        m_history.resize(m_visit + 1);
        m_history.push_back(place);
        if (m_history.size() > 50)
            m_history.erase(m_history.begin());
        m_visit = m_history.size() - 1;
        show(place);
    }

    void travel(int direction)
    {
        if ((direction < 0 && m_visit == 0) || (direction > 0 && m_visit + 1 >= m_history.size()))
            return;
        m_history[m_visit].scroll = m_scroll->scrollPosition();
        m_visit += static_cast<size_t>(direction);
        show(m_history[m_visit]);
    }

    void show(const Place& place)
    {
        m_place = place;
        for (size_t i = 0; i < m_navItems.size(); ++i)
            m_navItems[i]->setSelected(static_cast<int>(i) == m_place.section);
        m_navigation->back()->setEnabled(m_visit > 0);
        m_navigation->forward()->setEnabled(m_visit + 1 < m_history.size());
        m_titleLabel->setText(titleOf(m_place));
        rebuildPage();
        m_keepScroll = place.scroll;
        requestLayout();
        if (m_place.section == kFiles)
            refreshIndexStatus();
        if (m_place.section == kUpdates && !m_headless)
            m_updateTimer.start(500ms);
        else
            m_updateTimer.stop();
    }

    void openConfirmDialog(std::string title, std::string body, std::string confirmText,
                           bool destructive, std::function<void()> onYes)
    {
        m_activeConfirm = std::make_unique<ConfirmDialog>(&m_window, std::move(title), std::move(body));
        m_activeConfirm->setConfirmText(std::move(confirmText));
        m_activeConfirm->setCancelText(tr("Cancel"));
        m_activeConfirm->setDestructive(destructive);
        m_activeConfirm->onAccepted = std::move(onYes);
        m_activeConfirm->show();
    }

    void pickFolder(std::function<void(const std::string&)> onPicked)
    {
        m_fileChooser = std::make_unique<FileChooser>(&m_window);
        m_fileChooser->setMode(FileChooser::Mode::OpenFolder);
        m_fileChooser->setTitle(tr("Choose Folder"));
        m_fileChooser->setAcceptLabel(tr("Add"));
        m_fileChooser->setCurrentFolder(search_core::home_directory());
        m_fileChooser->onAccepted = [cb = std::move(onPicked)](const std::vector<std::string>& paths, const std::string&) {
            if (!paths.empty() && cb)
                cb(paths.front());
        };
        m_fileChooser->open();
    }

    void refreshIndexStatus()
    {
        if (m_headless) {
            m_indexStats = Json::object({
                {"total_files", static_cast<int64_t>(42180)},
                {"processed", static_cast<int64_t>(28680)},
                {"estimated_total", static_cast<int64_t>(42180)},
                {"indexing", false},
                {"last_indexed", static_cast<double>(std::time(nullptr)) - 240.0},
                {"db_size_bytes", static_cast<int64_t>(18400000)},
            });
            updateIndexWidgets();
            return;
        }
        const auto reply = search_core::send_ipc_message(search_core::daemon_socket_path(),
                                                       Json::object({{"cmd", "status"}}), 0.6);
        if (reply && reply->contains("stats"))
            m_indexStats = (*reply)["stats"];
        updateIndexWidgets();
        const bool running = m_indexStats.contains("indexing") && m_indexStats["indexing"].toBool();
        if (running && m_place.section == kFiles) {
            m_pollTimer.setSingleShot(true);
            m_pollTimer.start(350ms);
        }
    }

    void pollIndexStatus()
    {
        if (m_place.section == kFiles)
            refreshIndexStatus();
    }

    void updateIndexWidgets()
    {
        int64_t sizeBytes = m_indexStats["db_size_bytes"].toInt();
        if (sizeBytes <= 0 && !m_headless) {
            if (const auto st = search_core::file_status(search_core::index_db_file()))
                sizeBytes = static_cast<int64_t>(st->size);
        }
        if (m_vacuumBtn)
            m_vacuumBtn->setText(sizeBytes > 0 ? format(tr("Optimize ({size})"), {{"size", format_size(sizeBytes)}})
                                              : std::string(tr("Optimize")));
        if (!m_idxRow) return;
        const int64_t total = m_indexStats["total_files"].toInt();
        const int64_t processed = m_indexStats["processed"].toInt();
        const int64_t est = std::max<int64_t>(m_indexStats["estimated_total"].toInt(), total);
        const bool indexing = m_indexStats["indexing"].toBool();
        const double last = m_indexStats["last_indexed"].toDouble();

        m_idxRow->title()->setText(format(tr("Files indexed: {count}"), {{"count", format_integer(total)}}));
        if (indexing) {
            m_idxRow->setAbout(est > 0
                    ? format(tr("Updating now… ({done} of {total})"),
                             {{"done", format_integer(processed)}, {"total", format_integer(est)}})
                    : format(tr("Updating now… ({done})"), {{"done", format_integer(processed)}}));
            m_idxBar->setVisible(true);
            if (est > 0 && processed >= 0) {
                m_idxBar->setIndeterminate(false);
                m_idxBar->setValue(std::clamp(static_cast<double>(processed) / static_cast<double>(est), 0.0, 1.0));
            } else {
                m_idxBar->setIndeterminate(true);
            }
            m_reindexBtn->setEnabled(false);
        } else {
            m_idxRow->setAbout(formatRelativeTime(last) + "  ·  " + format_size(sizeBytes));
            m_idxBar->setVisible(false);
            m_reindexBtn->setEnabled(true);
            m_reindexBtn->setTone(m_pendingReindex ? PillButton::Tone::Primary : PillButton::Tone::Neutral);
        }
    }

    void rebuildPage()
    {
        m_idxRow = nullptr;
        m_idxBar = nullptr;
        m_reindexBtn = nullptr;
        m_vacuumBtn = nullptr;
        m_updateWidgets = {};
        m_updateText.clear();
        m_updateAction.clear();
        m_keepScroll = m_scroll->scrollPosition();

        auto* page = m_scroll->setContent<Page>(kHeaderHeight + 12);
        switch (m_place.sub) {
        case Sub::Ignored: buildIgnored(page); break;
        case Sub::Allowed: buildAllowed(page); break;
        case Sub::QuickKeys: buildQuickKeys(page); break;
        case Sub::None:
            switch (m_place.section) {
            case kAppearance: buildAppearance(page); break;
            case kSearch: buildSearch(page); break;
            case kFiles: buildFiles(page); break;
            case kClipboard: buildClipboard(page); break;
            case kShortcuts: buildShortcuts(page); break;
            case kUpdates: buildUpdates(page); break;
            default: buildPrivacy(page); break;
            }
            auto* line = page->add<ButtonLine>(24);
            if (m_place.section != kShortcuts)
                line->add(tr("Restore Section"))->onClicked = [this] { restoreCurrentSection(); };
            line->add(tr("Restore All…"))->onClicked = [this] { confirmRestoreAll(); };
        }
        requestLayout();
    }

    // ---------- Rows ----------

    template<typename Edit>
    bool change(const char* label, Edit&& edit, bool reindex = false)
    {
        SearchConfig next = m_config;
        edit(next);
        return commitConfigChange(next, label, true, reindex);
    }

    void switchRow(Group* group, const std::string& title, const std::string& about, bool SearchConfig::*field,
                   const char* label, bool reindex = false, std::function<void()> after = {})
    {
        auto* control = group->row(title, about)->add<Switch>(0);
        control->setPadding(Margins::all(0));
        control->setChecked(m_config.*field);
        control->onToggled = [this, field, label, reindex, after = std::move(after)](bool on) {
            if (change(label, [&](SearchConfig& next) { next.*field = on; }, reindex) && after)
                after();
        };
    }

    // The options of a value, side by side. `values` are what the configuration keeps.
    void choiceRow(Group* group, const std::string& title, const std::string& about, std::string SearchConfig::*field,
                   std::vector<std::string> values, std::vector<std::string> names, const char* label,
                   std::function<void()> after = {})
    {
        auto* row = group->row(title, about);
        auto* control = row->add<SegmentedControl>(280, std::move(names));
        control->setContentHeight(28);
        const auto chosen = std::ranges::find(values, m_config.*field);
        control->setCurrentIndex(chosen == values.end() ? 0 : static_cast<int>(chosen - values.begin()), false);
        auto* reset = row->resets(m_config.*field != m_defaults.*field, nullptr);
        const auto choose = [this, field, label, reset, after = std::move(after)](const std::string& value) {
            if (!change(label, [&](SearchConfig& next) { next.*field = value; }))
                return false;
            reset->setVisible(value != m_defaults.*field);
            if (after)
                after();
            return true;
        };
        control->onCurrentChanged = [choose, values](int index) { choose(values[static_cast<size_t>(index)]); };
        reset->onClicked = [this, choose, control, values, field] {
            const std::string value = m_defaults.*field;
            if (choose(value))
                control->setCurrentIndex(static_cast<int>(std::ranges::find(values, value) - values.begin()), true);
        };
    }

    void stepperRow(Group* group, const std::string& title, const std::string& about, int SearchConfig::*field,
                    int least, int most, int step, const char* label, std::function<void()> after = {})
    {
        auto* row = group->row(title, about);
        auto* control = row->add<Stepper>(0);
        auto* reset = row->resets(false, nullptr);
        const auto refresh = [this, control, reset, field, least, most] {
            control->show(format_integer(m_config.*field), m_config.*field > least, m_config.*field < most);
            reset->setVisible(m_config.*field != m_defaults.*field);
        };
        refresh();
        const auto set = [this, field, least, most, label, refresh, after = std::move(after)](int value) {
            if (!change(label, [&](SearchConfig& next) { next.*field = std::clamp(value, least, most); }))
                return;
            if (after)
                after();
            refresh();
        };
        control->onStep = [this, set, field, step](int direction) { set(m_config.*field + direction * step); };
        reset->onClicked = [this, set, field] { set(m_defaults.*field); };
    }

    // The value is shown while it moves and saved, once, when it is released.
    void sliderRow(Group* group, const std::string& title, const std::string& start, const std::string& end,
                   int SearchConfig::*field, int least, int most, int shown, bool enabled, const char* label,
                   AppearancePreview* preview)
    {
        auto* row = group->row(title);
        auto* control = row->add<CaptionedSlider>(280, start, end);
        Slider* slider = control->slider();
        slider->setRange(least, most);
        slider->setStepSize(1);
        slider->setValue(shown);
        slider->setValueToolTip([](double value) {
            return format(tr("{percent}%"), {{"percent", std::to_string(static_cast<int>(std::round(value)))}});
        });
        row->setEnabled(enabled);
        auto* reset = row->resets(enabled && m_config.*field != m_defaults.*field, nullptr);
        const auto valueOf = [slider, least, most] {
            return std::clamp(static_cast<int>(std::round(slider->value())), least, most);
        };
        const auto draw = [this, field, reset, preview](int value) {
            SearchConfig next = m_config;
            next.*field = value;
            preview->refreshState(next);
            applyGlass(next);
            reset->setVisible(value != m_defaults.*field);
        };
        const auto save = [this, field, label](int value) {
            if (value != m_config.*field)
                change(label, [&](SearchConfig& next) { next.*field = value; });
        };
        slider->onMoved = [slider, valueOf, draw, save](double) {
            draw(valueOf());
            if (!slider->isPressed()) // the arrow keys
                save(valueOf());
        };
        slider->onPressedChanged = [slider, valueOf, save] {
            if (!slider->isPressed())
                save(valueOf());
        };
        reset->onClicked = [this, slider, draw, save, field] {
            slider->setValue(m_defaults.*field);
            draw(m_defaults.*field);
            save(m_defaults.*field);
        };
    }

    void actionRow(Group* group, const std::string& title, const std::string& about, const std::string& button,
                   std::function<void()> run)
    {
        group->row(title, about)->add<PillButton>(0, button, PillButton::Tone::Danger)->onClicked = std::move(run);
    }

    // ---------- Appearance ----------
    void buildAppearance(Page* page)
    {
        auto* preview = page->add<AppearancePreview>(0);
        preview->refreshState(m_config);
        const auto refresh = [this, preview] { preview->refreshState(m_config); };

        auto* look = page->group();
        choiceRow(look, tr("Style"), "", &SearchConfig::visual_style, {"golden-gate", "classic"},
                  {tr("Elegant"), tr("Modern")}, trNoop("style"), refresh);
        choiceRow(look, tr("Theme"), "", &SearchConfig::theme, {"auto", "light", "dark"},
                  {tr("System"), tr("Light"), tr("Dark")}, trNoop("theme"), refresh);

        auto* glass = page->group(tr("Glass"));
        sliderRow(glass, tr("Background blur"), tr("Sharp"), tr("Blurred"), &SearchConfig::blur_strength, 0, 100,
                  m_config.blur_strength, true, trNoop("blur"), preview);
        sliderRow(glass, tr("Glass tint"), tr("More transparent"), tr("More tinted"), &SearchConfig::glass_tint,
                  SearchConfig::kMinGlassTint, SearchConfig::kMaxGlassTint,
                  static_cast<int>(std::round(glassTintOf(m_config) * 100.0)), !m_config.follow_dock_tint,
                  trNoop("glass tint"), preview);
        switchRow(glass, tr("Same tint as the dock"),
                  tr("Follows the glass effect set for the dock in the system settings."),
                  &SearchConfig::follow_dock_tint, trNoop("tint of the dock"), false, [this] { rebuildPage(); });

        auto* words = page->group();
        std::vector<std::string> languages = {search_core::kSystemLanguage};
        std::vector<std::string> names = {tr("System")};
        for (const std::string& language : search_core::ui_languages()) {
            languages.push_back(language);
            names.push_back(search_core::language_title(language));
        }
        auto* row = words->row(tr("Language"));
        auto* box = row->add<RowComboBox>(0, names);
        row->setOverhang(box->trailingOverhang());
        const auto chosen = std::ranges::find(languages, m_config.ui_language);
        box->setCurrentIndex(chosen == languages.end() ? 0 : static_cast<int>(chosen - languages.begin()));
        box->onActivated = [this, languages](int index) {
            if (index >= 0 && static_cast<size_t>(index) < languages.size()
                && languages[static_cast<size_t>(index)] != m_config.ui_language)
                change(trNoop("language"), [&](SearchConfig& next) { next.ui_language = languages[static_cast<size_t>(index)]; });
        };
        row->resets(m_config.ui_language != m_defaults.ui_language, [this] {
            change(trNoop("default language"), [&](SearchConfig& next) { next.ui_language = m_defaults.ui_language; });
        });
    }

    // ---------- Search ----------
    void buildSearch(Page* page)
    {
        auto* results = page->group();
        stepperRow(results, tr("Results per category"),
                   tr("How many items each group shows in the general search (3 to 20)."),
                   &SearchConfig::max_results_per_category, SearchConfig::kMinResultsPerCategory,
                   SearchConfig::kMaxResultsPerCategory, 1, trNoop("results per category"));
        switchRow(results, tr("Reef applications"), tr("Shows compatible applications installed by Reef."),
                  &SearchConfig::enable_reef_apps, trNoop("applications of Reef"));
        switchRow(results, tr("Extra system search"), tr("Helps to find files outside the selected folders."),
                  &SearchConfig::enable_plocate_fallback, trNoop("extra system search"));

        auto* images = page->group(tr("AppImages"));
        choiceRow(images, tr("When you press Enter"), tr("The first time, Search always asks before opening."),
                  &SearchConfig::appimage_action, {"open", "ask"}, {tr("Open"), tr("Always Ask")},
                  trNoop("opening of AppImages"));
        m_shownAllowed = m_usageStore ? m_usageStore->allowed_appimages() : decltype(m_shownAllowed){};
        images->row(tr("Allowed AppImages"))
            ->opens(m_shownAllowed.empty() ? std::string(tr("None"))
                                           : format_integer(static_cast<int64_t>(m_shownAllowed.size())),
                    [this] { go({kSearch, Sub::Allowed}); });

        auto* net = page->group(tr("Internet"));
        switchRow(net, tr("Web search"), tr("Offers to open the text in the default browser when you choose."),
                  &SearchConfig::enable_web_search, trNoop("web search"));
        auto* url = net->row(tr("Search engine address"), tr("Put {query} where the searched text goes."));
        auto* field = url->addWide<TextField>(30, m_config.web_search_url);
        field->setFontSize(12);
        auto* reset = url->resets(m_config.web_search_url != m_defaults.web_search_url, nullptr);
        const auto save = [this, field, url, reset] {
            const std::string text = search_core::strip(field->text());
            if (!search_core::is_valid_url_template(text)) {
                url->setProblem(tr("Start with https:// or http:// and include {query}. The previous address was kept."));
                setStatus(tr("Invalid search address — nothing was saved"), StatusKind::Error);
                return;
            }
            url->setProblem("");
            if (text != m_config.web_search_url
                && change(trNoop("search engine address"), [&](SearchConfig& next) { next.web_search_url = text; }))
                reset->setVisible(text != m_defaults.web_search_url);
        };
        field->onAccepted = save;
        field->onEditingFinished = save;
        reset->onClicked = [field, save, this] {
            field->setText(m_defaults.web_search_url);
            save();
        };
        switchRow(net, tr("Online dictionary"), tr("Looks up meanings on the internet when you type “define”."),
                  &SearchConfig::enable_dictionary_online, trNoop("online dictionary"));
        page->note(tr("Nothing is sent to the internet automatically while you type."));
    }

    // The AppImages that open without a question, each with its own button to
    // take that back.
    void buildAllowed(Page* page)
    {
        m_shownAllowed = m_usageStore ? m_usageStore->allowed_appimages() : decltype(m_shownAllowed){};
        auto* list = page->group();
        if (m_shownAllowed.empty()) {
            list->row(tr("No AppImage is allowed yet"), tr("Search asks the first time you open one."));
            return;
        }
        struct Known { std::string path; std::string identity; search_core::AppEntry app; };
        std::vector<Known> known;
        for (const auto& [path, identity] : m_shownAllowed)
            known.push_back({path, identity, search_core::known_appimage(path)});
        std::ranges::stable_sort(known, {}, [](const Known& one) { return search_core::lower(one.app.name); });
        for (const Known& one : known) {
            const std::string now = search_core::appimage_identity(one.path).value_or("");
            std::string place = shortPath(one.path);
            if (now.empty())
                place = format(tr("No longer in {folder}"), {{"folder", shortPath(search_core::path_parent(one.path))}});
            else if (now != one.identity)
                place = tr("The file changed. Search asks again before opening it.");
            auto* row = list->row(one.app.name, place);
            if (now != one.identity)
                row->setAboutColor(uiWarningInk);
            auto* icon = row->lead<ThemeIcon>(32, "", 32);
            icon->setIconName(search_core::app_icon_for(one.app.icon, 32 * std::max(1.0, m_window.scale())));
            if (icon->path(1).empty())
                icon->setIconName("application-x-executable");
            row->add<PillButton>(0, tr("Remove"))->onClicked = [this, path = one.path, identity = one.identity,
                                                               name = one.app.name] {
                m_usageStore->forget_appimage(path);
                m_toast.show(format(tr("Search asks again before opening {name}"), {{"name", name}}), Toast::Normal, tr("Undo"),
                             [this, path, identity] {
                                 m_usageStore->allow_appimage(path, identity);
                                 rebuildPage();
                             });
                rebuildPage(); // last: this button goes with it
            };
        }
        page->note(tr("They open without asking. When you remove one, the file stays where it is and Search asks again before opening it."));
        page->add<ButtonLine>(16)->add(tr("Remove All…"))->onClicked = [this] {
            openConfirmDialog(tr("Remove all permissions?"),
                              tr("Search asks again before opening each AppImage. No file is deleted."),
                              tr("Remove All"), true, [this] {
                                  m_usageStore->forget_appimages();
                                  rebuildPage();
                                  m_toast.show(tr("Permissions removed"), Toast::Normal);
                              });
        };
    }

    // ---------- Files and index ----------
    void buildFiles(Page* page)
    {
        auto* status = page->group();
        m_idxRow = status->row(format(tr("Files indexed: {count}"), {{"count", "…"}}), " ");
        m_reindexBtn = m_idxRow->add<PillButton>(0, tr("Reindex Now"));
        m_reindexBtn->onClicked = [this] {
            m_pendingReindex = false;
            clearStatus();
            if (!m_headless)
                search_core::send_ipc_message(search_core::daemon_socket_path(), Json::object({{"cmd", "reindex"}}), 1.0);
            m_toast.show(tr("Index update started"), Toast::Short);
            refreshIndexStatus();
        };
        m_idxBar = m_idxRow->addWide<ProgressBar>(6);
        m_idxBar->setVisible(false);

        auto* folders = page->group(tr("Included Folders"));
        for (size_t i = 0; i < m_config.indexed_dirs.size(); ++i) {
            const std::string& folder = m_config.indexed_dirs[i];
            auto* row = folders->row(localizedFolderName(folder), shortPath(folder));
            row->lead<ThemeIcon>(32, folderIcon(folder), 32);
            row->add<PillButton>(0, tr("Remove"))->onClicked = [this, i] {
                if (change(trNoop("folder removed"), [&](SearchConfig& next) {
                        if (i < next.indexed_dirs.size())
                            next.indexed_dirs.erase(next.indexed_dirs.begin() + static_cast<ptrdiff_t>(i));
                        if (next.indexed_dirs.empty())
                            next.indexed_dirs = search_core::default_indexed_dirs();
                    }, true))
                    rebuildPage();
            };
        }
        page->add<ButtonLine>(12)->add(tr("Add Folder…"))->onClicked = [this] {
            pickFolder([this](const std::string& path) {
                const std::string folder = search_core::pure_path(path);
                if (std::ranges::find(m_config.indexed_dirs, folder) != m_config.indexed_dirs.end()) {
                    m_toast.show(tr("This folder is already in the list."), Toast::Short);
                    return;
                }
                if (change(trNoop("folder added"), [&](SearchConfig& next) { next.indexed_dirs.push_back(folder); }, true))
                    rebuildPage();
            });
        };

        auto* options = page->group(tr("What Is Indexed"));
        switchRow(options, tr("Include hidden files"), tr("Includes files and folders that start with a dot."),
                  &SearchConfig::index_hidden_files, trNoop("hidden files"), true);
        switchRow(options, tr("Search inside text files"), tr("Finds words inside plain text documents."),
                  &SearchConfig::index_file_contents, trNoop("contents of text files"), true);
        options->row(tr("Ignored folders and types"))->opens("", [this] { go({kFiles, Sub::Ignored}); });

        auto* limits = page->group(tr("Safety Limits"));
        const auto limitRow = [&](const std::string& title, int SearchConfig::*field) {
            auto* row = limits->row(title);
            auto* text = row->addSized<TextField>({96, 28}, std::to_string(m_config.*field));
            text->setFontSize(12);
            text->setRightAligned(true);
            const auto save = [this, row, text, field] {
                const auto number = parseStrictInt(text->text());
                if (!number || *number < 0 || *number > INT32_MAX) {
                    row->setProblem(tr("Use only numbers in the limits"));
                    return;
                }
                row->setProblem("");
                if (*number != m_config.*field
                    && !change(trNoop("file limits"), [&](SearchConfig& next) { next.*field = static_cast<int>(*number); }, true))
                    text->setText(std::to_string(m_config.*field));
            };
            text->onEditingFinished = save;
            text->onAccepted = save;
        };
        limitRow(tr("Largest text file read, in KB"), &SearchConfig::max_content_file_kb);
        limitRow(tr("Most files in the index"), &SearchConfig::max_indexed_files);

        updateIndexWidgets();
    }

    // What the user added to a list comes in rows; what was there from the
    // start, in one text.
    void ignoredGroup(Page* page, const std::string& heading, const std::string& builtIn,
                      std::vector<std::string> SearchConfig::*field, const std::string& hint, const char* label,
                      std::string (*tidy)(const std::string&))
    {
        const std::vector<std::string>& own = m_defaults.*field;
        std::vector<std::string> kept;
        auto* group = page->group(heading);
        for (const std::string& one : m_config.*field) {
            if (std::ranges::find(own, one) != own.end())
                kept.push_back(one);
        }
        if (!kept.empty())
            group->row(builtIn, search_core::join(kept, ", "));
        for (const std::string& one : m_config.*field) {
            if (std::ranges::find(own, one) != own.end())
                continue;
            group->row(one)->add<PillButton>(0, tr("Remove"))->onClicked = [this, one, field, label] {
                if (change(label, [&](SearchConfig& next) { std::erase(next.*field, one); }, true))
                    rebuildPage();
            };
        }
        auto* row = group->row(tr("Add another"));
        auto* text = row->addSized<TextField>({150, 28});
        text->setPlaceholder(hint);
        text->setFontSize(12);
        const auto add = [this, text, field, label, tidy] {
            const std::string value = tidy(text->text());
            if (value.empty())
                return;
            if (std::ranges::find(m_config.*field, value) != (m_config.*field).end()) {
                text->setText("");
                return;
            }
            if (change(label, [&](SearchConfig& next) { (next.*field).push_back(value); }, true))
                rebuildPage(); // last: the field goes with it
        };
        row->add<PillButton>(0, tr("Add"))->onClicked = add;
        text->onAccepted = [this, add] { later(add); };
    }

    void buildIgnored(Page* page)
    {
        ignoredGroup(page, tr("Folder Names"), tr("Always ignored"), &SearchConfig::excluded_dirs, tr("E.g. build, dist"),
                     trNoop("ignored folder"), [](const std::string& raw) { return search_core::strip(raw); });

        auto* places = page->group(tr("Places"));
        if (m_config.excluded_paths.empty())
            places->row(tr("No place is ignored"));
        for (const std::string& place : m_config.excluded_paths) {
            auto* row = places->row(place);
            row->lead<ThemeIcon>(32, "folder", 32);
            row->add<PillButton>(0, tr("Remove"))->onClicked = [this, place] {
                if (change(trNoop("ignored place"), [&](SearchConfig& next) { std::erase(next.excluded_paths, place); }, true))
                    rebuildPage();
            };
        }
        page->add<ButtonLine>(12)->add(tr("Ignore Folder…"))->onClicked = [this] {
            pickFolder([this](const std::string& picked) {
                const std::string place = prettyPath(search_core::pure_path(picked));
                if (std::ranges::find(m_config.excluded_paths, place) != m_config.excluded_paths.end())
                    return;
                if (change(trNoop("ignored place"), [&](SearchConfig& next) { next.excluded_paths.push_back(place); }, true))
                    rebuildPage();
            });
        };

        ignoredGroup(page, tr("File Types"), tr("Always ignored"), &SearchConfig::excluded_extensions, tr("E.g. .bak"),
                     trNoop("ignored extension"), [](const std::string& raw) {
                         const std::string type = search_core::lower(search_core::strip(raw));
                         return type.empty() || type.front() == '.' ? type : "." + type;
                     });
    }

    // ---------- Clipboard ----------
    void confirmClearClipboard()
    {
        openConfirmDialog(tr("Clear the clipboard history?"),
                          tr("All copied items saved on this computer will be erased. This cannot be undone."),
                          tr("Clear Now"), true, [this] {
                              if (!m_headless) {
                                  search_core::ClipboardStore store(m_config);
                                  store.clear();
                                  search_core::send_ipc_message(search_core::ui_socket_path(),
                                                                Json::object({{"op", "clear_clipboard"}}), 1.0);
                              }
                              rebuildPage();
                              m_toast.show(tr("History cleared"), Toast::Short);
                          });
    }

    void buildClipboard(Page* page)
    {
        auto* history = page->group();
        switchRow(history, tr("Show the history in the search"),
                  tr("Shows the items copied recently when you open the Clipboard mode."),
                  &SearchConfig::enable_clipboard_history, trNoop("clipboard history"));
        stepperRow(history, tr("Maximum of items kept"),
                   tr("Older items beyond this limit are removed from the history (20 to 1,000)."),
                   &SearchConfig::max_clipboard_items, SearchConfig::kMinClipboardItems, SearchConfig::kMaxClipboardItems,
                   20, trNoop("history limit"), [this] {
                       if (m_headless)
                           return;
                       search_core::ClipboardStore store(m_config);
                       store.prune();
                   });

        const size_t count = m_headless ? size_t{42} : search_core::native_history_count();
        auto* saved = page->group();
        actionRow(saved, format(tr("Items saved now: {count}"), {{"count", format_integer(static_cast<int64_t>(count))}}),
                  tr("Lowering the limit or clearing here also updates the history saved in the system."),
                  tr("Clear History…"), [this] { confirmClearClipboard(); });
    }

    // ---------- Shortcuts ----------
    void buildShortcuts(Page* page)
    {
        auto* group = page->group();
        auto* row = group->row(tr("Open the search"));
        const std::vector<int> presets = {8, 4, 2}; // the modifiers, always with Space
        std::vector<std::string> names;
        for (const int modifiers : presets)
            names.push_back(search_core::format_shortcut_label(32, modifiers));
        names.push_back(tr("None"));
        auto* box = row->add<RowComboBox>(0, names);
        row->setOverhang(box->trailingOverhang());
        const auto refresh = [this, box, row, presets] {
            int index = static_cast<int>(presets.size());
            if (m_currentShortcut) {
                const bool space = m_currentShortcut->keysym == 32
                    || (m_currentShortcut->keysym == 0 && m_currentShortcut->keycode == 57);
                const auto at = std::ranges::find(presets, m_currentShortcut->modifiers);
                index = space && at != presets.end() ? static_cast<int>(at - presets.begin()) : -1;
            }
            box->setCurrentIndex(index);
            box->setDisplayText(m_currentShortcut ? std::optional(m_currentShortcut->label) : std::nullopt);
            row->requestLayout();
        };
        refresh();

        const auto apply = [this, row, refresh](int keycode, uint32_t keysym, int modifiers) {
            const std::string label = search_core::format_shortcut_label(keysym, modifiers);
            std::string problem;
            try {
                const Json reply = m_headless ? Json::object({{"result", "success"}})
                                              : search_core::set_shortcut(keycode, keysym, modifiers, label);
                const std::string result = search_core::json_string(reply, "result");
                if (result == "conflict")
                    problem = tr("Another system shortcut already uses this combination. Choose another one.");
                else if (result != "success")
                    problem = search_core::json_string(reply, "error", tr("Invalid combination."));
            } catch (const std::exception&) {
                problem = tr("The shortcut could not be changed now.");
            }
            row->setProblem(problem);
            if (problem.empty()) {
                m_currentShortcut = ShortcutBinding{keycode, keysym, modifiers, label};
                setStatus(format(tr("Shortcut changed to {keys}"), {{"keys", label}}), StatusKind::Ok);
            }
            refresh();
        };
        box->onActivated = [this, apply, refresh, presets](int index) {
            if (index >= 0 && static_cast<size_t>(index) < presets.size())
                return apply(57, 32, presets[static_cast<size_t>(index)]);
            refresh(); // until it is confirmed
            if (m_currentShortcut)
                confirmRemoveShortcut();
        };

        auto* other = group->row(tr("Another combination"), tr("Record the keys that you prefer."));
        auto* record = other->add<PillButton>(0, tr("Record…"));
        auto* capture = other->addWide<ShortcutCaptureView>(30);
        capture->setVisible(false);
        record->onClicked = [page, record, capture] {
            record->setEnabled(false);
            capture->setVisible(true);
            capture->setWaiting(true);
            page->requestLayout();
        };
        const auto finish = [page, record, capture] {
            record->setEnabled(true);
            capture->setVisible(false);
            page->requestLayout();
        };
        capture->onCancelled = finish;
        capture->onCaptured = [finish, apply](int keycode, uint32_t keysym, int modifiers) {
            finish();
            apply(keycode, keysym, modifiers);
        };

        auto* actions = page->group();
        actions->row(tr("Quick keys"), tr("Short words that bring an action first in the search."))
            ->opens(format_integer(static_cast<int64_t>(m_quickKeys.size())),
                    [this] { go({kShortcuts, Sub::QuickKeys}); });

        auto* fixed = page->group(tr("Always Available"));
        const auto keys = [fixed](const std::string& title, const std::string& combination) {
            auto* text = fixed->row(title)->add<Label>(0, combination);
            text->setFontSize(12.5);
            text->setColor(followingMode(uiMuted));
        };
        keys(tr("Change the mode"), tr("Ctrl+1 to Ctrl+4"));
        keys(tr("Open the preview"), "Ctrl+Y");
        page->note(tr("Space always types."));
    }

    void confirmRemoveShortcut()
    {
        openConfirmDialog(tr("Remove the global shortcut?"),
                          format(tr("Without a keyboard shortcut, you can still open the search from the list of applications or by running “{command}” in the terminal. To turn it on again, come back to Shortcuts and choose a new combination."),
                                 {{"command", std::string(search_core::kPackage) + " --toggle"}}),
                          tr("Remove"), true, [this] {
                              if (!m_headless) {
                                  try { search_core::shortcut(true); } catch (...) {}
                              }
                              m_currentShortcut.reset();
                              rebuildPage();
                              m_toast.show(tr("Shortcut removed"), Toast::Short);
                          });
    }

    void buildQuickKeys(Page* page)
    {
        auto* list = page->group();
        std::vector<ActionItem> actions = search_core::get_actions();
        for (ActionItem& action : m_actionCatalog.actions())
            actions.push_back(std::move(action));
        for (const ActionItem& action : actions) {
            const auto known = m_quickKeys.find(action.action_id);
            const std::string current = known == m_quickKeys.end() ? "" : known->second;
            auto* row = list->row(action.name);
            auto* text = row->addSized<TextField>({110, 28}, current);
            text->setPlaceholder(tr("set…"));
            text->setFontSize(12);
            text->setMaximumLength(8);
            auto* clear = row->resets(!current.empty(), nullptr);
            const auto save = [this, id = action.action_id, row, text, clear] {
                const auto now = m_quickKeys.find(id);
                if (search_core::strip(text->text()) == (now == m_quickKeys.end() ? "" : now->second))
                    return row->setProblem("");
                try {
                    if (m_usageStore) {
                        m_usageStore->assign_key(id, text->text());
                        m_quickKeys = m_usageStore->quick_keys();
                    }
                    if (!m_headless)
                        search_core::send_ipc_message(search_core::ui_socket_path(), Json::object({{"op", "reload_quick_keys"}}), 0.5);
                    row->setProblem("");
                    clear->setVisible(!search_core::strip(text->text()).empty());
                    setStatus(tr("Quick key saved"), StatusKind::Ok);
                } catch (const std::exception& err) {
                    row->setProblem(err.what());
                }
            };
            text->onAccepted = save;
            text->onEditingFinished = save;
            clear->onClicked = [text, save] {
                text->setText("");
                save();
            };
        }
        page->note(tr("A quick key has 1 to 8 letters."));
    }

    // ---------- Updates ----------
    void buildUpdates(Page* page)
    {
        auto* group = page->group();
        auto* row = group->row(std::string(search_core::kProductName) + " " + search_core::kVersion, " ");
        row->title()->setFontSize(14);
        row->title()->setWeight(600);
        row->lead<ThemeIcon>(48, search_core::kPackage, 48);
        auto* act = row->add<PillButton>(0, "", PillButton::Tone::Primary);
        auto* bar = row->addWide<ProgressBar>(4);
        bar->setIndeterminate(true);
        bar->setVisible(false);
        m_updateWidgets = {row, act, bar};

        auto* modes = page->group(tr("New Versions"));
        m_updateModes = std::make_unique<ButtonGroup>();
        const auto mode = [&](const char* key, const std::string& title, const std::string& about) {
            auto* choice = modes->row(title, about);
            auto* button = choice->lead<RadioButton>(20);
            button->setPadding(Margins::all(0));
            button->setGroup(m_updateModes.get());
            button->setChecked(m_config.updates == key);
            const auto choose = [this, key] {
                if (m_config.updates != key)
                    change(trNoop("updates"), [&](SearchConfig& next) { next.updates = key; });
            };
            button->onToggled = [choose](bool on) {
                if (on)
                    choose();
            };
            choice->presses([button, choose] {
                button->setChecked(true);
                choose();
            });
        };
        mode("auto", tr("Install automatically"),
             tr("Downloads and installs by itself, when you are not using Search, and then shows what is new."));
        mode("download", tr("Download and ask"),
             tr("Downloads by itself, shows what is new and installs when you choose."));
        mode("off", tr("Do not look for updates"), tr("Nothing is checked. You can still check here when you want."));

        page->note(
            tr("Search checks once a day on GitHub, without sending anything about you. A new version is only installed "
               "with the signature of the project, and the previous one comes back if it does not open."));
        showUpdateState();
    }

    // What the update program wrote last, in words, and what can be done now.
    void showUpdateState()
    {
        const auto& [row, act, bar] = m_updateWidgets;
        if (!row)
            return;
        const auto state = search_core::UpdateState::load();
        const bool working = state.phase == "checking" || state.phase == "downloading" || state.phase == "installing";
        const bool ready = state.phase == "ready" && search_core::is_newer(state.version, search_core::kVersion);
        std::string text;
        if (state.phase == "checking")
            text = tr("Looking for a new version…");
        else if (state.phase == "downloading")
            text = format(tr("Downloading version {version}…"), {{"version", state.version}});
        else if (state.phase == "installing")
            text = format(tr("Installing version {version}…"), {{"version", state.version}});
        else if (ready)
            text = format(tr("Version {version} is ready to be installed."), {{"version", state.version}});
        else if (state.phase == "failed")
            text = search_core::update_error(state.error);
        else if (state.checked > 0)
            text = format(tr("This is the latest version. Checked: {when}."),
                          {{"when", search_core::format_moment(static_cast<std::time_t>(state.checked))}});
        else
            text = tr("No check was made yet.");
        if (ready && !state.error.empty())
            text += " " + search_core::update_error(state.error);
        const std::string action = ready ? tr("See What’s New") : tr("Check Now");
        if (m_updateText == text && act->isVisible() != working && m_updateAction == action)
            return;
        m_updateText = text;
        m_updateAction = action;
        act->setText(action);
        act->setVisible(!working);
        bar->setVisible(working);
        act->onClicked = [this, ready] {
            const std::string folder = search_core::kProgramFolder;
            if (!m_headless)
                search_core::spawn_detached(ready ? search_core::Argv{folder + "/update-window"}
                                                  : search_core::Argv{folder + "/update", "--check"});
        };
        row->setAbout(text);
    }

    // ---------- Privacy ----------
    void buildPrivacy(Page* page)
    {
        auto* summary = page->group();
        summary->row(tr("Your folders, applications, quick keys and daily usage stay only on this computer."),
                     tr("Web search and the online dictionary only use the internet when you choose them."));

        auto* history = page->group(tr("Search History"));
        switchRow(history, tr("Save the search history"), tr("Lets you bring back previous searches with the up arrow."),
                  &SearchConfig::save_search_history, trNoop("search history"));
        actionRow(history, tr("Saved searches"), tr("Erases all searches saved on this computer."), tr("Clear Searches…"), [this] {
            openConfirmDialog(tr("Clear the search history?"),
                              tr("The saved searches will be erased now. This cannot be undone."),
                              tr("Clear Now"), true, [this] {
                                  if (m_usageStore) m_usageStore->clear_search_history();
                                  if (!m_headless)
                                      search_core::send_ipc_message(search_core::ui_socket_path(),
                                                                    Json::object({{"op", "clear_search_history"}}), 0.6);
                                  m_toast.show(tr("Search history cleared"), Toast::Short);
                              });
        });

        auto* other = page->group(tr("Other Data"));
        actionRow(other, tr("Suggestions by usage"), tr("Resets the learned order of the items you open most."), tr("Reset Suggestions…"), [this] {
            openConfirmDialog(tr("Reset suggestions by usage?"),
                              tr("This resets the learned order of the items you open most. Your files and quick keys are kept."),
                              tr("Reset Now"), true, [this] {
                                  if (m_usageStore) m_usageStore->clear_frecency();
                                  if (!m_headless)
                                      search_core::send_ipc_message(search_core::ui_socket_path(),
                                                                    Json::object({{"op", "clear_frecency"}}), 0.6);
                                  m_toast.show(tr("Suggestions reset"), Toast::Short);
                              });
        });
        actionRow(other, tr("Clipboard history"), tr("Removes all copied items kept on this computer."), tr("Clear Items…"),
                  [this] { confirmClearClipboard(); });

        auto* storage = other->row(tr("Search storage"), tr("Recovers free space after folders are removed or changed."));
        m_vacuumBtn = storage->add<PillButton>(0, tr("Optimize"));
        m_vacuumBtn->onClicked = [this] {
            if (m_headless) return;
            const auto reply = search_core::send_ipc_message(search_core::daemon_socket_path(),
                                                             Json::object({{"cmd", "vacuum"}}), 10.0);
            if (reply && search_core::json_truthy((*reply)["ok"])) {
                if (reply->contains("stats")) m_indexStats = (*reply)["stats"];
                updateIndexWidgets();
                m_toast.show(tr("Storage optimized"), Toast::Short);
            } else {
                setStatus(reply ? vacuumError(search_core::json_string(*reply, "error"))
                                : std::string(tr("The search service did not respond.")),
                          StatusKind::Warning);
            }
        };
        updateIndexWidgets();
    }

    // After the current event, which may come from the widget that goes.
    void later(std::function<void()> run)
    {
        m_laterTimer.setSingleShot(true);
        m_laterTimer.onTimeout = std::move(run);
        m_laterTimer.start(0ms);
    }

    Window& m_window;
    Theme m_systemTheme;
    bool m_applyingTheme = false;
    base::Subscription m_themeWatch;
    bool m_headless = false;
    bool m_corruptOnOpen = false;
    bool m_pendingReindex = false;
    Place m_place;
    std::vector<Place> m_history; // what Back and Forward go through
    size_t m_visit = 0;           // the one shown
    std::optional<PointF> m_keepScroll;

    SearchConfig m_config;
    SearchConfig m_defaults;
    std::vector<UndoEntry> m_undoStack;
    std::unique_ptr<UsageStateStore> m_usageStore;
    std::map<std::string, std::string, std::less<>> m_shownAllowed; // AppImages in the list
    std::map<std::string, std::string, std::less<>> m_quickKeys;
    std::optional<ShortcutBinding> m_currentShortcut;
    Json m_indexStats = Json::object();

    WindowHeader* m_header = nullptr;
    Label* m_titleLabel = nullptr;
    SearchField* m_searchField = nullptr;
    std::array<NavItemView*, kSections.size()> m_navItems{};
    Label* m_nothingLabel = nullptr;
    ScrollView* m_scroll = nullptr;
    HeaderBackdrop* m_backdrop = nullptr;
    NavigationButtons* m_navigation = nullptr;
    Label* m_statusLabel = nullptr;
    PillButton* m_undoBtn = nullptr;

    // Live-updated index widgets
    SettingRow* m_idxRow = nullptr;
    ProgressBar* m_idxBar = nullptr;
    PillButton* m_reindexBtn = nullptr;
    PillButton* m_vacuumBtn = nullptr;

    search_core::ActionCatalog m_actionCatalog;
    base::Timer m_pollTimer;
    base::Timer m_actionTimer;
    base::Timer m_updateTimer; // follows the update program while its section is open
    struct UpdateWidgets {
        SettingRow* row = nullptr;
        PillButton* act = nullptr;
        ProgressBar* bar = nullptr;
    };
    UpdateWidgets m_updateWidgets;
    std::unique_ptr<ButtonGroup> m_updateModes;
    std::string m_updateText;
    std::string m_updateAction;
    base::Timer m_statusTimer;
    base::Timer m_laterTimer;
    base::Timer m_languageTimer;
    std::string m_shownLanguage;
    Toast m_toast;
    std::unique_ptr<ConfirmDialog> m_activeConfirm;
    std::unique_ptr<FileChooser> m_fileChooser;
};

} // namespace

int main(int argc, char** argv)
{
    bool headless = false;
    std::string section = "aparencia";
    std::string renderDir;
    double width = kDefaultWidth, height = kDefaultHeight;
    std::string language; // instead of the one in the preferences
    std::vector<Theme> renderThemes {Theme::dark()}; // the last one is drawn
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--headless") {
            headless = true;
        } else if (arg == "--section" && i + 1 < argc) {
            section = argv[++i];
        } else if (arg == "--language" && i + 1 < argc) {
            language = argv[++i];
        } else if (arg == "--render-size" && i + 2 < argc) {
            width = std::clamp(std::atof(argv[++i]), kMinWidth, 4000.0);
            height = std::clamp(std::atof(argv[++i]), kMinHeight, 4000.0);
        } else if (arg == "--render-theme" && i + 1 < argc) {
            // "light", or "dark,light" to change with the window open.
            renderThemes.clear();
            for (const std::string& name : search_core::split(argv[++i], ","))
                renderThemes.push_back(name == "light" ? Theme::light() : Theme::dark());
        } else if (arg == "--render-dir" && i + 1 < argc) {
            renderDir = argv[++i];
            headless = true;
        }
    }

    // Single-instance guard on Wayland so repeated calls bring the window forward.
    const std::filesystem::path sockPath = search_core::xdg_runtime_dir() / (std::string(search_core::kPackage) + "-settings.sock");
    int lockFd = -1;
    if (!headless) {
        if (search_core::send_ipc_message(sockPath, Json::object({{"op", "raise"}}), 0.5))
            return 0;
        const std::filesystem::path lockPath = search_core::xdg_runtime_dir() / (std::string(search_core::kPackage) + "-settings.lock");
        lockFd = ::open(lockPath.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (lockFd >= 0 && ::flock(lockFd, LOCK_EX | LOCK_NB) != 0) {
            ::close(lockFd);
            return 0;
        }
    }

    Application app(argc, argv, headless ? Application::Platform::Headless : Application::Platform::Wayland);
    if (!headless && !app.hasConnection()) {
        if (lockFd >= 0) ::close(lockFd);
        return 1;
    }
    app.setApplicationId(std::string(search_core::kPackage) + "-settings");
    if (headless)
        Theme::setCurrent(renderThemes.front());
    search_core::use_language(language.empty() ? SearchConfig::load().ui_language : language);

    Window window;
    auto rootOwned = std::make_unique<SettingsAppView>(window, section, headless);
    auto* root = rootOwned.get();
    window.setContentView(std::move(rootOwned));
    window.resize({width, height});
    window.onCloseRequested = [&] { app.quit(0); };
    window.onActiveChanged = [&] {
        if (window.isActive())
            root->refreshAllowed();
    };
    const auto languageWatch = app.languageChanged.connect([root] {
        search_core::capture_session_variables();
        root->retranslate();
    });

    if (!renderDir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(renderDir, ec);
        std::vector<std::string> pages;
        for (size_t i = 0; i < kSections.size(); ++i) {
            if (sectionExists(i))
                pages.push_back(kSections[i].key);
        }
        for (const SubInfo& info : kSubs)
            pages.push_back(info.key);
        for (std::string page : pages) {
            root->open(page);
            window.show();
            auto frame = window.grab(100000000);
            for (const Theme& theme : renderThemes) {
                Theme::setCurrent(theme);
                frame = window.grab(100000000);
            }
            std::ranges::replace(page, '/', '-');
            frame.savePng(renderDir + "/" + page + ".png");
        }
        if (lockFd >= 0) ::close(lockFd);
        return 0;
    }

    std::unique_ptr<search_core::UnixIpcServer> singleServer;
    if (!headless) {
        singleServer = std::make_unique<search_core::UnixIpcServer>(
            sockPath, [&](const Json& msg) -> Json {
                if (search_core::json_string(msg, "op") == "raise") {
                    base::EventLoop::current()->post([&] {
                        window.show();
                        window.activate({});
                    });
                }
                return Json::object({{"ok", true}});
            });
        singleServer->start();
    }

    window.show();
    const int rc = app.run();
    if (singleServer) singleServer->stop();
    if (lockFd >= 0) ::close(lockFd);
    return rc;
}
