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
#include "system_theme.h"

#include <base/event_loop.h>
#include <base/json.h>
#include <base/timer.h>
#include <ui/application.h>
#include <ui/button.h>
#include <ui/canvas_2d.h>
#include <ui/check_box.h>
#include <ui/combo_box.h>
#include <ui/dialog_window.h>
#include <ui/event.h>
#include <ui/fast_blur.h>
#include <ui/file_chooser.h>
#include <ui/icon.h>
#include <ui/icon_image.h>
#include <ui/keys.h>
#include <ui/label.h>
#include <ui/painter.h>
#include <ui/path.h>
#include <ui/progress_bar.h>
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
constexpr double kSidebarWidth = 228.0;
constexpr double kHeaderHeight = 46.0;
constexpr double kFooterHeight = 52.0;

// The tint that the search uses: its own, or the one of the dock.
double glassTintOf(const SearchConfig& config)
{
    return config.follow_dock_tint ? elegant::readDockGlassTint() : config.glass_tint / 100.0;
}

void strokeEllipsePath(Painter& p, const RectF& rect, Color color, double width = 1.0)
{
    Path circle;
    circle.addEllipse(rect);
    p.strokePath(circle, color, width);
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

std::string localizedFolderName(const std::string& raw)
{
    const std::string norm = search_core::pure_path(raw);
    const std::string home = search_core::pure_path(search_core::home_directory());
    if (norm == home)
        return tr("Home folder");

    static const std::map<std::string, const char*> xdgLabels = [] {
        std::map<std::string, const char*> labels;
        static const std::array<std::pair<const char*, const char*>, 8> kMap{{
            {"XDG_DESKTOP_DIR", trNoop("Desktop")},
            {"XDG_DOCUMENTS_DIR", trNoop("Documents")},
            {"XDG_DOWNLOAD_DIR", trNoop("Downloads")},
            {"XDG_PICTURES_DIR", trNoop("Pictures")},
            {"XDG_MUSIC_DIR", trNoop("Music")},
            {"XDG_VIDEOS_DIR", trNoop("Videos")},
            {"XDG_TEMPLATES_DIR", trNoop("Templates")},
            {"XDG_PUBLICSHARE_DIR", trNoop("Public")},
        }};
        const std::string userHome = search_core::home_directory();
        if (const auto content = search_core::read_file(search_core::xdg_config_home() / "user-dirs.dirs")) {
            for (const std::string& rawLine : search_core::splitlines(*content)) {
                const std::string line = search_core::strip(rawLine);
                if (line.empty() || line.front() == '#')
                    continue;
                const size_t eq = line.find('=');
                if (eq == std::string::npos)
                    continue;
                const std::string key = search_core::strip(line.substr(0, eq));
                std::string val = search_core::strip(line.substr(eq + 1));
                if (val.size() >= 2 && val.front() == '"' && val.back() == '"')
                    val = val.substr(1, val.size() - 2);
                if (search_core::starts_with(val, "$HOME"))
                    val = userHome + val.substr(5);
                const std::string cleanVal = search_core::pure_path(val);
                if (cleanVal.empty() || cleanVal == search_core::pure_path(userHome))
                    continue;
                for (const auto& [xdgKey, label] : kMap) {
                    if (key == xdgKey) {
                        labels[cleanVal] = label;
                        break;
                    }
                }
            }
        }
        return labels;
    }();

    if (const auto it = xdgLabels.find(norm); it != xdgLabels.end())
        return tr(it->second);

    const std::string base = search_core::path_name(norm);
    return base.empty() ? norm : base;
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

// Original minimal stroke icons.
// The service sends codes, so its language never shows here.
std::string vacuumError(const std::string& code)
{
    if (code == "indexing")
        return tr("The index is being updated.");
    if (code == "vacuum_failed")
        return tr("The index could not be optimized now.");
    return tr("Try again in a moment.");
}

constexpr int kUpdates = 6; // the section of the updates
constexpr int kActionsIcon = 7; // not a section: used by the style previews
void drawNavIcon(Painter& p, int index, PointF center, Color color, double size = 16.0)
{
    const double s = size / 24.0;
    Path g;
    switch (index) {
    case 0: // Aparência (contrast circle)
        g.addEllipse({4 * s, 4 * s, 16 * s, 16 * s});
        g.moveTo(12 * s, 4 * s);
        g.lineTo(12 * s, 20 * s);
        break;
    case 1: // Busca (lens)
        g.addEllipse({4.5 * s, 4.5 * s, 12 * s, 12 * s});
        g.moveTo(15.2 * s, 15.2 * s);
        g.lineTo(20 * s, 20 * s);
        break;
    case 2: // Arquivos e índice (clean folder)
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
    case 3: // Área de transferência (two overlapping sheets)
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
    case 4: // Atalhos (keyboard outline)
        g.addRoundedRect({3 * s, 6 * s, 18 * s, 12 * s}, 3 * s, 3 * s);
        g.moveTo(7 * s, 10 * s); g.lineTo(9 * s, 10 * s);
        g.moveTo(11 * s, 10 * s); g.lineTo(13 * s, 10 * s);
        g.moveTo(15 * s, 10 * s); g.lineTo(17 * s, 10 * s);
        g.moveTo(7.5 * s, 14 * s); g.lineTo(16.5 * s, 14 * s);
        break;
    case kUpdates: // Atualizações (arrow into a tray)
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
    default: // Privacidade (shield)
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
    Canvas2D c(p);
    c.save();
    c.setStrokeColor({color.r / 255.0, color.g / 255.0, color.b / 255.0, color.a / 255.0});
    c.setLineWidth(std::max(1.3, 1.8 * s));
    c.setLineCap(LineCap::Round);
    c.setLineJoin(LineJoin::Round);
    c.strokePath(g);
    c.restore();
}

void drawResetGlyph(Painter& p, PointF center, Color color, double size = 12.0)
{
    const double s = size / 24.0;
    Path g;
    g.arcTo({4.5 * s, 4.5 * s, 15 * s, 15 * s}, 220, 300);
    g.moveTo(4.5 * s, 4.5 * s);
    g.lineTo(4.5 * s, 9.5 * s);
    g.lineTo(9.5 * s, 9.5 * s);
    g.translate(center.x - 12 * s, center.y - 12 * s);
    Canvas2D c(p);
    c.save();
    c.setStrokeColor({color.r / 255.0, color.g / 255.0, color.b / 255.0, color.a / 255.0});
    c.setLineWidth(1.9 * std::max(0.75, s));
    c.setLineCap(LineCap::Round);
    c.setLineJoin(LineJoin::Round);
    c.strokePath(g);
    c.restore();
}

struct SectionInfo {
    const char* key; // for --section, not shown
    const char* title;
    const char* subtitle;
    const char* change;   // what "Saved automatically" says after a restore
    const char* keywords; // the filter takes English and Portuguese in any language
};

constexpr std::array<SectionInfo, 7> kSections = {{
    {"aparencia", trNoop("Appearance"), trNoop("Choose the style, the theme and the strength of the blur."),
     trNoop("Appearance section"),
     "aparência aparencia estilo tema escuro claro desfoque tingimento dock transparência transparencia vidro elegante moderno idioma "
     "appearance style theme dark light blur tint dock transparency glass elegant modern language"},
    {"busca", trNoop("Search"), trNoop("Control the results shown and the internet features."),
     trNoop("Search section"),
     "busca resultados categoria reef appimage permitir permissão permissao confiar web buscador endereço endereco dicionário dicionario internet "
     "search results category allow permission trust address dictionary online"},
    {"arquivos", trNoop("Files & Index"), trNoop("Choose which folders are searched and follow the updates."),
     trNoop("Files & Index section"),
     "arquivos índice indice pastas incluir ignorar ocultos texto limite reindexar atualizar "
     "files index folders include ignore hidden text limit reindex update"},
    {"clipboard", trNoop("Clipboard"), trNoop("Adjust the copied items shown in the search."),
     trNoop("Clipboard section"),
     "área de transferência area de transferencia histórico historico copiados limite limpar "
     "clipboard history copied limit clear"},
    {"atalhos", trNoop("Shortcuts"), trNoop("Choose how to open the search and set quick keys for actions."),
     trNoop("Shortcuts section"),
     "atalhos global super espaço espaco alt ctrl personalizado conflito teclas rápidas rapidas "
     "shortcuts space custom conflict quick keys"},
    {"privacidade", trNoop("Privacy"), trNoop("See what stays on this computer and clear data when you want."),
     trNoop("Privacy section"),
     "privacidade histórico historico buscas limpar aprendizado sugestões sugestoes zerar otimizar "
     "privacy history searches clear learning suggestions reset optimize"},
    {"atualizacoes", trNoop("Updates"), trNoop("Choose how new versions arrive and see what changed."),
     trNoop("Updates section"),
     "atualizações atualizacoes atualizar versão versao nova novidades baixar automático automatico "
     "updates update version new news download automatic"},
}};

// An edition without the key of its releases has nothing to show in Updates.
bool sectionExists(size_t index)
{
    return static_cast<int>(index) != kUpdates || search_core::updates_available();
}

bool isDarkUi() { return Theme::current().darkMode; }
Color uiInk() { return isDarkUi() ? Color::rgb(0xffffff) : Color::rgb(0x16181d); }
Color uiCardFill() { return isDarkUi() ? Color::rgb(0xffffff).withAlpha(0.085) : Color::rgb(0xffffff).withAlpha(0.68); }
Color uiCardBorder() { return isDarkUi() ? Color::rgb(0xffffff).withAlpha(0.11) : Color::rgb(0x000000).withAlpha(0.10); }
Color uiDivider() { return isDarkUi() ? Color::rgb(0xffffff).withAlpha(0.09) : Color::rgb(0x000000).withAlpha(0.09); }
Color uiMuted() { return uiInk().withAlpha(isDarkUi() ? 0.58 : 0.62); }

// For the texts that stay when the mode changes: a Color would keep the one of
// the mode in which it was set.
ColorRecipe followingMode(Color (*color)(), double alpha)
{
    return ColorRecipe([color, alpha](const ColorProvider&) { return color().withAlpha(alpha); });
}
ColorRecipe followingInk(double alpha) { return followingMode(uiInk, alpha); }
Color uiDangerInk() { return isDarkUi() ? Color::rgb(0xffb4b4) : Color::rgb(0xb42323); }

// A description under its title: one line, or two when the text of the language
// does not fit. Returns the room that a card needs below its last one.
double placeDescription(Label* label, const RectF& line)
{
    const bool fits = label->sizeHint().width <= line.width;
    label->setWrap(!fits);
    label->setMaximumLineCount(fits ? 1 : 2);
    label->setGeometry({line.x, line.y, line.width, fits ? line.height : 32.0});
    return fits ? 0.0 : 12.0;
}

// How much taller than `height` the wrapped text needs.
double extraHeight(const Label* label, double width, double height)
{
    return std::max(0.0, std::ceil(label->heightForWidth(width)) - height);
}

class PillButton : public View {
public:
    enum class Tone { Neutral, Primary, Danger, Subtle };
    PillButton(std::string text = {}, Tone tone = Tone::Neutral)
        : m_text(std::move(text)), m_tone(tone)
    {
        m_label = addChild<Label>(m_text);
        m_label->setFontSize(12);
        m_label->setWeight(550);
        m_label->setTextAlignment(Label::TextAlignment::Center);
        m_label->setVerticallyCentered(true);
        updateColors();
    }
    void setText(std::string text)
    {
        m_text = std::move(text);
        m_label->setText(m_text);
        updateColors();
        requestPaint();
    }
    void setTone(Tone tone)
    {
        m_tone = tone;
        updateColors();
        requestPaint();
    }
    void setCompact(bool compact) { m_compact = compact; }
    std::function<void()> onClicked;

    SizeF sizeHint() const override
    {
        const double w = m_label->sizeHint().width + (m_compact ? 22 : 30);
        return {std::max(m_compact ? 30.0 : 60.0, w), m_compact ? 24.0 : 30.0};
    }
    bool acceptsPointer() const override { return true; }
    bool acceptsFocus() const override { return true; }
    CursorShape cursorShape() const override { return CursorShape::Pointer; }

protected:
    void layout() override { m_label->setGeometry({0, 0, geometry().width, geometry().height}); }
    void enabledChanged() override { updateColors(); requestPaint(); }
    void pointerEnter() override { m_hovered = true; requestPaint(); }
    void pointerLeave() override { m_hovered = false; m_pressed = false; requestPaint(); }
    void pointerPress(const PointerEvent& e) override
    {
        if (e.button == MouseButton::Left && isEnabled()) {
            m_pressed = true;
            requestPaint();
        }
    }
    void pointerRelease(const PointerEvent& e) override
    {
        const bool fire = m_pressed && isEnabled() && e.button == MouseButton::Left
            && RectF{0, 0, geometry().width, geometry().height}.contains(e.position);
        m_pressed = false;
        requestPaint();
        if (fire && onClicked)
            onClicked();
    }
    bool keyPress(const KeyEvent& e) override
    {
        if ((e.key == key::Return || e.key == key::KeypadEnter || e.key == key::Space) && isEnabled()) {
            if (onClicked) onClicked();
            return true;
        }
        return false;
    }
    void paint(Painter& p) override
    {
        const RectF r{0.5, 0.5, std::max(0.0, geometry().width - 1.0), std::max(0.0, geometry().height - 1.0)};
        const double rad = r.height * 0.5;
        Color fill;
        Color border;
        const bool dark = isDarkUi();
        if (m_tone == Tone::Primary) {
            fill = m_pressed ? Color::rgb(0x1b66db) : m_hovered ? Color::rgb(0x3a90ff) : Color::rgb(0x287dff);
            border = Color::rgb(0xffffff).withAlpha(0.24);
        } else if (m_tone == Tone::Danger) {
            fill = Color::rgb(0xe04f4f).withAlpha(m_pressed ? 0.36 : m_hovered ? 0.28 : 0.18);
            border = Color::rgb(0xe04f4f).withAlpha(dark ? 0.48 : 0.40);
        } else if (m_tone == Tone::Subtle) {
            fill = uiInk().withAlpha(m_pressed ? 0.14 : m_hovered ? 0.10 : 0.05);
            border = uiInk().withAlpha(0.09);
        } else {
            fill = uiInk().withAlpha(m_pressed ? 0.20 : m_hovered ? 0.15 : (dark ? 0.11 : 0.08));
            border = uiInk().withAlpha(dark ? 0.16 : 0.12);
        }
        const double a = isEnabled() ? 1.0 : 0.42;
        p.fillRoundedRect(r, rad, fill.withAlpha(fill.a / 255.0 * a));
        p.strokeRoundedRect(r, rad, border.withAlpha(border.a / 255.0 * a), 1.0);
    }

private:
    void updateColors()
    {
        if (m_tone == Tone::Primary)
            m_label->setColor(Color::rgb(0xffffff).withAlpha(isEnabled() ? 0.98 : 0.55));
        else if (m_tone == Tone::Danger)
            m_label->setColor(followingMode(uiDangerInk, isEnabled() ? 1.0 : 0.45));
        else
            m_label->setColor(followingInk(isEnabled() ? 0.92 : 0.40));
    }
    std::string m_text;
    Tone m_tone;
    Label* m_label = nullptr;
    bool m_compact = false;
    bool m_hovered = false;
    bool m_pressed = false;
};

class ResetDotButton : public View {
public:
    ResetDotButton() { setVisible(false); }
    std::function<void()> onClicked;
    SizeF sizeHint() const override { return {24, 24}; }
    bool acceptsPointer() const override { return true; }
    CursorShape cursorShape() const override { return CursorShape::Pointer; }

protected:
    void pointerEnter() override { m_hovered = true; requestPaint(); }
    void pointerLeave() override { m_hovered = false; requestPaint(); }
    void pointerRelease(const PointerEvent& e) override
    {
        if (e.button == MouseButton::Left && onClicked)
            onClicked();
    }
    void paint(Painter& p) override
    {
        p.fillEllipse({1, 1, 22, 22}, uiInk().withAlpha(m_hovered ? 0.16 : 0.08));
        drawResetGlyph(p, {12, 12}, uiInk().withAlpha(m_hovered ? 0.92 : 0.66), 13.0);
    }

private:
    bool m_hovered = false;
};

class NavItemView : public View {
public:
    NavItemView(int iconIndex, std::string title)
        : m_icon(iconIndex)
    {
        m_label = addChild<Label>(std::move(title));
        m_label->setFontSize(12.8);
        m_label->setWeight(500);
        m_label->setVerticallyCentered(true);
        updateColors();
    }
    void setText(std::string title) { m_label->setText(std::move(title)); }
    void setSelected(bool selected)
    {
        if (m_selected == selected) return;
        m_selected = selected;
        m_label->setWeight(selected ? 600 : 500);
        updateColors();
        requestPaint();
    }
    std::function<void()> onClicked;
    SizeF sizeHint() const override { return {204, 36}; }
    bool acceptsPointer() const override { return true; }
    CursorShape cursorShape() const override { return CursorShape::Pointer; }

protected:
    void layout() override { m_label->setGeometry({38, 0, std::max(0.0, geometry().width - 48), geometry().height}); }
    void pointerEnter() override { m_hovered = true; requestPaint(); }
    void pointerLeave() override { m_hovered = false; requestPaint(); }
    void pointerRelease(const PointerEvent& e) override
    {
        if (e.button == MouseButton::Left && onClicked)
            onClicked();
    }
    void paint(Painter& p) override
    {
        const RectF r{0, 0, geometry().width, geometry().height};
        if (m_selected) {
            p.fillRoundedRect(r, r.height * 0.5,
                              isDarkUi() ? Color::rgb(0xffffff).withAlpha(0.16) : Color::rgb(0xffffff).withAlpha(0.76));
            p.strokeRoundedRect({0.5, 0.5, r.width - 1, r.height - 1}, (r.height - 1) * 0.5,
                                isDarkUi() ? Color::rgb(0xffffff).withAlpha(0.20) : Color::rgb(0x000000).withAlpha(0.10), 1.0);
        } else if (m_hovered) {
            p.fillRoundedRect(r, r.height * 0.5, uiInk().withAlpha(0.07));
        }
        drawNavIcon(p, m_icon, {21, r.height * 0.5},
                    uiInk().withAlpha(m_selected ? 0.96 : 0.72), 16.0);
    }

private:
    void updateColors() { m_label->setColor(followingInk(m_selected ? 0.98 : 0.74)); }
    int m_icon;
    Label* m_label = nullptr;
    bool m_selected = false;
    bool m_hovered = false;
};

class CardBox : public View {
public:
    CardBox() = default;
    double padX = 16.0;
    double padY = 12.0;

protected:
    void paint(Painter& p) override
    {
        const RectF r{0.5, 0.5, std::max(0.0, geometry().width - 1.0), std::max(0.0, geometry().height - 1.0)};
        p.fillRoundedRect(r, 14.0, uiCardFill());
        p.strokeRoundedRect(r, 14.0, uiCardBorder(), 1.0);
    }
};

class StyleChoiceCard : public View {
public:
    StyleChoiceCard(std::string title, std::string desc)
    {
        m_title = addChild<Label>(std::move(title));
        m_title->setFontSize(13.0);
        m_title->setWeight(600);
        m_desc = addChild<Label>(std::move(desc));
        m_desc->setFontSize(11.4);
        m_desc->setWrap(true);
        m_desc->setMaximumLineCount(2);
        updateColors();
    }
    void setSelected(bool sel)
    {
        m_selected = sel;
        updateColors();
        requestPaint();
    }
    std::function<void()> onClicked;
    bool acceptsPointer() const override { return true; }
    CursorShape cursorShape() const override { return CursorShape::Pointer; }

protected:
    void layout() override
    {
        const double w = geometry().width;
        m_title->setGeometry({14, 10, std::max(0.0, w - 46), 20});
        m_desc->setGeometry({14, 32, std::max(0.0, w - 28), 34});
    }
    void pointerEnter() override { m_hovered = true; requestPaint(); }
    void pointerLeave() override { m_hovered = false; requestPaint(); }
    void pointerRelease(const PointerEvent& e) override
    {
        if (e.button == MouseButton::Left && onClicked)
            onClicked();
    }
    void paint(Painter& p) override
    {
        const RectF r{0.5, 0.5, std::max(0.0, geometry().width - 1.0), std::max(0.0, geometry().height - 1.0)};
        if (m_selected) {
            p.fillRoundedRect(r, 12.0, Color::rgb(0x287dff).withAlpha(isDarkUi() ? 0.20 : 0.14));
            p.strokeRoundedRect(r, 12.0, Color::rgb(0x3a90ff).withAlpha(0.75), 2);
        } else {
            p.fillRoundedRect(r, 12.0, uiInk().withAlpha(m_hovered ? 0.08 : 0.04));
            p.strokeRoundedRect(r, 12.0, uiInk().withAlpha(0.10), 1.0);
        }
        const RectF dot{geometry().width - 26, 13, 14, 14};
        if (m_selected) {
            p.fillEllipse(dot, Color::rgb(0x287dff));
            p.fillEllipse({dot.x + 4.5, dot.y + 4.5, 5, 5}, Color::rgb(0xffffff));
        } else {
            strokeEllipsePath(p, dot, uiInk().withAlpha(0.42), 1.4);
        }
    }

private:
    void updateColors()
    {
        m_title->setColor(uiInk().withAlpha(0.95));
        m_desc->setColor(uiMuted());
    }
    Label* m_title = nullptr;
    Label* m_desc = nullptr;
    bool m_selected = false;
    bool m_hovered = false;
};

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
        setChildClipRadius(13.0);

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
        drawNavIcon(p, 1, {g.pill.x + 20, g.pill.y + g.pill.height * 0.5}, fg.withAlpha(0.78), 15.0);

        if (g.classic) {
            constexpr std::array<int, 4> kIcons{{0, 2, kActionsIcon, 3}};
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

            constexpr std::array<int, 3> kRowIcons{{0, 2, kActionsIcon}};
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
                            13.0, uiCardBorder(), 1);
    }

    PreviewDesktopScene* m_scene = nullptr;
    std::array<GlassSlot, 5> m_slots{};
    PreviewForeground* m_fg = nullptr;
    Label* m_placeholder = nullptr;
    std::array<Label*, 3> m_rowTitles{};
    std::array<Label*, 3> m_rowHints{};
};

class SettingsContentView : public View {
public:
    std::function<void()> onLayout;
    void setDesiredHeight(double h)
    {
        if (std::abs(m_desiredHeight - h) > 0.5) {
            m_desiredHeight = h;
            requestLayout();
        }
    }
    SizeF sizeHint() const override { return {0, m_desiredHeight}; }
    double heightForWidth(double) const override { return m_desiredHeight; }

protected:
    void layout() override
    {
        if (onLayout) onLayout();
    }

private:
    double m_desiredHeight = 480.0;
};

class ShortcutCaptureView : public View {
public:
    std::function<void(int keycode, uint32_t keysym, int modifiers)> onCaptured;
    std::function<void()> onCancelled;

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
        p.fillRoundedRect(r, r.height * 0.5, Color::rgb(0x287dff).withAlpha(0.22));
        p.strokeRoundedRect(r, r.height * 0.5, Color::rgb(0x3a90ff).withAlpha(0.85), 2);
    }

private:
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
        if (m_section == 1 && m_usageStore && m_usageStore->allowed_appimages() != m_shownAllowed)
            rebuildSection();
    }

    SettingsAppView(Window& window, std::string initialSection, bool headless)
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

        // Native Cutefish window header (compositor-matched controls, drag, maximize).
        m_header = addChild<WindowHeader>(kHeaderHeight);
        m_header->setButtonsCentered(true);
        m_header->setButtonMargin(12.0);
        m_header->setContentUnderButtons(true);

        m_titleLabel = addChild<Label>(tr("Search Preferences"));
        m_titleLabel->setFontSize(13.5);
        m_titleLabel->setWeight(600);
        m_titleLabel->setVerticallyCentered(true);

        // Sidebar controls.
        m_searchField = addChild<SearchField>(tr("Filter options…"));
        m_searchField->onTextEdited = [this] { filterNav(); };

        for (size_t i = 0; i < kSections.size(); ++i) {
            auto* item = addChild<NavItemView>(static_cast<int>(i), tr(kSections[i].title));
            item->onClicked = [this, i] { selectSection(static_cast<int>(i)); };
            m_navItems[i] = item;
        }

        // Main section header.
        m_secTitle = addChild<Label>("");
        m_secTitle->setFontSize(20);
        m_secTitle->setWeight(650);
        m_secSub = addChild<Label>("");
        m_secSub->setFontSize(12);
        m_restoreSectionBtn = addChild<PillButton>(tr("Restore Section"), PillButton::Tone::Subtle);
        m_restoreSectionBtn->onClicked = [this] { restoreCurrentSection(); };

        // Scrollable body.
        m_scroll = addChild<ScrollView>();
        m_scroll->setVerticalBarPolicy(ScrollView::BarPolicy::AsNeeded);

        // Bottom status bar.
        m_statusLabel = addChild<Label>(tr("All saved"));
        m_statusLabel->setFontSize(11.6);
        m_statusLabel->setVerticallyCentered(true);
        m_undoBtn = addChild<PillButton>(tr("Undo"), PillButton::Tone::Neutral);
        m_undoBtn->setEnabled(false);
        m_undoBtn->onClicked = [this] { undoLast(); };
        m_restoreAllBtn = addChild<PillButton>(tr("Restore Defaults"), PillButton::Tone::Subtle);
        m_restoreAllBtn->onClicked = [this] { confirmRestoreAll(); };

        m_pollTimer.onTimeout = [this] { pollIndexStatus(); };

        // The quick keys also list the actions of galantis-libre-actions.
        m_actionCatalog.refresh(std::chrono::seconds(0));
        filterNav();
        m_updateTimer.onTimeout = [this] { showUpdateState(); };
        m_actionTimer.onTimeout = [this] {
            if (!m_actionCatalog.refresh(std::chrono::seconds(30)))
                return;
            if (m_section == 4)
                rebuildSection();
        };
        if (!m_headless)
            m_actionTimer.start(2s);

        int startIdx = 0;
        for (size_t i = 0; i < kSections.size(); ++i) {
            if (initialSection == kSections[i].key && sectionExists(i))
                startIdx = static_cast<int>(i);
        }

        updateChromeColors();
        selectSection(startIdx);
        refreshIndexStatus();

        if (m_corruptOnOpen && SearchConfig::has_valid_backup()) {
            setStatus(tr("The previous file was damaged. A backup copy is available."), StatusKind::Error);
            m_toast.show(tr("The previous preferences were damaged"), Toast::Long, tr("Restore Copy"), [this] {
                if (SearchConfig::restore_backup()) {
                    m_config = SearchConfig::load();
                    followLanguage();
                    notifyReloadConfig();
                    rebuildSection();
                    setStatus(tr("Backup copy restored"), StatusKind::Ok);
                }
            });
        }
    }

    void selectSectionByKey(const std::string& key)
    {
        for (size_t i = 0; i < kSections.size(); ++i) {
            if (key == kSections[i].key) {
                selectSection(static_cast<int>(i));
                return;
            }
        }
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
        m_titleLabel->setText(tr("Search Preferences"));
        m_searchField->setPlaceholder(tr("Filter options…"));
        for (size_t i = 0; i < kSections.size(); ++i)
            m_navItems[i]->setText(tr(kSections[i].title));
        m_restoreSectionBtn->setText(tr("Restore Section"));
        m_undoBtn->setText(tr("Undo"));
        m_restoreAllBtn->setText(tr("Restore Defaults"));
        if (!m_headless) {
            m_actionCatalog.refresh(std::chrono::seconds(0));
            try {
                m_currentShortcut = search_core::current_shortcut();
            } catch (const std::exception&) {
            }
        }
        m_secTitle->setText(tr(kSections[m_section].title));
        m_secSub->setText(tr(kSections[m_section].subtitle));
        if (m_pendingReindex)
            setStatus(tr("Saved — click Reindex Now to update the folders"), StatusKind::Warning);
        else if (!m_undoStack.empty())
            setStatus(format(tr("Saved automatically: {change}"), {{"change", tr(m_undoStack.back().label)}}),
                      StatusKind::Ok);
        else
            setStatus(tr("All saved"), StatusKind::Ok);
        rebuildSection();
        updateIndexWidgets();
        layout();
    }

protected:
    bool keyPress(const KeyEvent& e) override
    {
        if ((e.modifiers & ControlModifier) && (e.key == 'z' || e.key == 'Z')) {
            undoLast();
            return true;
        }
        return false;
    }

    void layout() override
    {
        const double w = geometry().width;
        const double h = geometry().height;
        m_header->setGeometry({0, 0, w, kHeaderHeight});
        m_titleLabel->setGeometry({kSidebarWidth + 24, 0, std::max(0.0, w - kSidebarWidth - 40), kHeaderHeight});

        // Sidebar
        m_searchField->setGeometry({14, kHeaderHeight + 8, kSidebarWidth - 28, 32});
        double ny = kHeaderHeight + 52;
        for (auto* item : m_navItems) {
            if (!item->isVisible()) continue;
            item->setGeometry({12, ny, kSidebarWidth - 24, 36});
            ny += 40;
        }

        // Main area header
        const double mx = kSidebarWidth + 24;
        const double mw = std::max(100.0, w - kSidebarWidth - 48);
        const double btnW = m_restoreSectionBtn->sizeHint().width;
        m_secTitle->setGeometry({mx, kHeaderHeight + 10, std::max(0.0, mw - btnW - 14), 28});
        m_secSub->setGeometry({mx, kHeaderHeight + 38, std::max(0.0, mw - btnW - 14), 20});
        m_restoreSectionBtn->setGeometry({mx + mw - btnW, kHeaderHeight + 18, btnW, 30});

        // Scrollable section content
        const double scrollY = kHeaderHeight + 68;
        const double scrollH = std::max(80.0, h - scrollY - kFooterHeight - 6);
        m_scroll->setGeometry({mx - 4, scrollY, mw + 8, scrollH});

        // Keep compositor blur rect synced to the resizable window body.
        const double winRadius = Theme::current().windowRadius;
        m_window.setBackgroundBlur({0, 0, w, h}, winRadius);

        // Footer bar
        const double fy = h - kFooterHeight;
        const double allW = m_restoreAllBtn->sizeHint().width;
        const double undoW = m_undoBtn->sizeHint().width;
        m_restoreAllBtn->setGeometry({w - 20 - allW, fy + 11, allW, 30});
        m_undoBtn->setGeometry({w - 20 - allW - 10 - undoW, fy + 11, undoW, 30});
        m_statusLabel->setGeometry({mx + 16, fy, std::max(0.0, w - mx - 60 - allW - undoW), kFooterHeight});
    }

    void paint(Painter& p) override
    {
        const double w = geometry().width;
        const double h = geometry().height;
        const Theme& theme = Theme::current();
        const double winR = theme.windowRadius;
        p.save();
        p.clipRoundedRect({0, 0, w, h}, winR, theme.continuousCorners ? Corners::Continuous : Corners::Circular);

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
        p.drawHorizontalLine(kSidebarWidth, h - kFooterHeight, w - kSidebarWidth, uiDivider());

        // Bottom status indicator dot
        const Color dot = m_statusKind == StatusKind::Ok
            ? Color::rgb(0x38d16e)
            : (m_statusKind == StatusKind::Warning ? Color::rgb(0xf2a83b) : Color::rgb(0xee5d5d));
        p.fillEllipse({kSidebarWidth + 24, h - kFooterHeight + (kFooterHeight - 8) * 0.5, 8, 8}, dot);
        p.restore();
    }

private:
    enum class StatusKind { Ok, Warning, Error };

    void setStatus(std::string text, StatusKind kind)
    {
        m_statusKind = kind;
        m_statusLabel->setText(std::move(text));
        requestPaint();
    }

    void updateChromeColors()
    {
        m_titleLabel->setColor(uiInk().withAlpha(0.92));
        m_secTitle->setColor(uiInk().withAlpha(0.96));
        m_secSub->setColor(uiMuted());
        m_statusLabel->setColor(uiInk().withAlpha(0.70));
        m_window.setHeaderDarkMode(isDarkUi());
        requestPaint();
    }

    // The text changes at once; the widgets of the section only after the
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
        updateChromeColors();
        rebuildSection();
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
            m_undoBtn->setEnabled(!m_undoStack.empty());
        }
        followLanguage();
        if (previous.theme != m_config.theme) {
            applyThemeFromConfig();
            updateChromeColors();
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
        m_undoBtn->setEnabled(!m_undoStack.empty());
        try {
            entry.before.save();
            m_config = entry.before;
            followLanguage();
            applyThemeFromConfig();
            applyGlass(m_config);
            updateChromeColors();
            notifyReloadConfig();
            rebuildSection();
            setStatus(format(tr("Change undone: {change}"), {{"change", tr(entry.label)}}), StatusKind::Ok);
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
                                  rebuildSection();
                                  m_toast.show(tr("Defaults restored"), Toast::Normal, tr("Undo"), [this] { undoLast(); });
                              }
                          });
    }

    void restoreCurrentSection()
    {
        SearchConfig next = m_config;
        switch (m_section) {
        case 0:
            next.visual_style = m_defaults.visual_style;
            next.theme = m_defaults.theme;
            next.ui_language = m_defaults.ui_language;
            next.blur_strength = m_defaults.blur_strength;
            next.glass_tint = m_defaults.glass_tint;
            next.follow_dock_tint = m_defaults.follow_dock_tint;
            break;
        case 1:
            next.max_results_per_category = m_defaults.max_results_per_category;
            next.enable_reef_apps = m_defaults.enable_reef_apps;
            next.appimage_action = m_defaults.appimage_action;
            next.enable_plocate_fallback = m_defaults.enable_plocate_fallback;
            next.enable_web_search = m_defaults.enable_web_search;
            next.web_search_url = m_defaults.web_search_url;
            next.enable_dictionary_online = m_defaults.enable_dictionary_online;
            break;
        case 2:
            next.indexed_dirs = m_defaults.indexed_dirs;
            next.excluded_dirs = m_defaults.excluded_dirs;
            next.excluded_paths = m_defaults.excluded_paths;
            next.excluded_extensions = m_defaults.excluded_extensions;
            next.index_hidden_files = m_defaults.index_hidden_files;
            next.index_file_contents = m_defaults.index_file_contents;
            next.max_content_file_kb = m_defaults.max_content_file_kb;
            next.max_indexed_files = m_defaults.max_indexed_files;
            break;
        case 3:
            next.enable_clipboard_history = m_defaults.enable_clipboard_history;
            next.max_clipboard_items = m_defaults.max_clipboard_items;
            break;
        case 4:
            m_toast.show(tr("Use the clear and remove buttons in this section."), Toast::Short);
            return;
        case 5:
            next.save_search_history = m_defaults.save_search_history;
            break;
        case kUpdates:
            next.updates = m_defaults.updates;
            break;
        }
        if (commitConfigChange(next, kSections[m_section].change, true, m_section == 2)) {
            rebuildSection();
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
        layout();
        if (!m_navItems[m_section]->isVisible() && firstMatch >= 0)
            selectSection(firstMatch);
    }

    void selectSection(int idx)
    {
        m_section = std::clamp(idx, 0, static_cast<int>(kSections.size()) - 1);
        for (size_t i = 0; i < m_navItems.size(); ++i)
            m_navItems[i]->setSelected(static_cast<int>(i) == m_section);
        m_secTitle->setText(tr(kSections[m_section].title));
        m_secSub->setText(tr(kSections[m_section].subtitle));
        m_restoreSectionBtn->setVisible(m_section != 4);
        rebuildSection();
        m_scroll->setScrollPosition({0, 0});
        layout();
        if (m_section == 2)
            refreshIndexStatus();
        if (m_section == kUpdates && !m_headless)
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
        if (running && m_section == 2) {
            m_pollTimer.setSingleShot(true);
            m_pollTimer.start(350ms);
        }
    }

    void pollIndexStatus()
    {
        if (m_section == 2)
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
        if (!m_idxTitleLbl) return;
        const int64_t total = m_indexStats["total_files"].toInt();
        const int64_t processed = m_indexStats["processed"].toInt();
        const int64_t est = std::max<int64_t>(m_indexStats["estimated_total"].toInt(), total);
        const bool indexing = m_indexStats["indexing"].toBool();
        const double last = m_indexStats["last_indexed"].toDouble();

        m_idxTitleLbl->setText(format(tr("Files indexed: {count}"), {{"count", format_integer(total)}}));
        if (indexing) {
            m_idxMetaLbl->setText(est > 0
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
            m_idxMetaLbl->setText(formatRelativeTime(last) + "  ·  " + format_size(sizeBytes));
            m_idxBar->setVisible(false);
            m_reindexBtn->setEnabled(true);
            if (m_pendingReindex)
                m_reindexBtn->setText(tr("Reindex Now"));
        }
    }

    void rebuildSection()
    {
        m_idxTitleLbl = nullptr;
        m_idxMetaLbl = nullptr;
        m_idxBar = nullptr;
        m_reindexBtn = nullptr;
        m_vacuumBtn = nullptr;
        m_updateWidgets = {};

        auto* content = m_scroll->setContent<SettingsContentView>();
        switch (m_section) {
        case 0: buildAppearance(content); break;
        case 1: buildSearch(content); break;
        case 2: buildFiles(content); break;
        case 3: buildClipboard(content); break;
        case 4: buildShortcuts(content); break;
        case kUpdates: buildUpdates(content); break;
        default: buildPrivacy(content); break;
        }
        content->requestLayout();
    }

    // ---------- Helper builders for crisp uniform rows ----------
    struct RowSpec {
        std::string title;
        std::string desc;
        bool modified = false;
        std::function<void()> onReset;
        View* control = nullptr;
        double controlWidth = 180;
        double height = 54;
    };

    static Label* makeCardHeading(CardBox* card, const std::string& text)
    {
        auto* lbl = card->addChild<Label>(text);
        lbl->setFontSize(11);
        lbl->setWeight(650);
        lbl->setColor(uiMuted());
        return lbl;
    }

    // ---------- Section 0: Aparência ----------
    void buildAppearance(SettingsContentView* root)
    {
        auto* preview = root->addChild<AppearancePreview>();
        preview->refreshState(m_config);

        auto* styleCard = root->addChild<CardBox>();
        auto* styleHeading = makeCardHeading(styleCard, tr("VISUAL STYLE"));
        auto* ggCard = styleCard->addChild<StyleChoiceCard>(tr("Elegant (default)"), tr("Floating capsule with a separate card."));
        auto* clCard = styleCard->addChild<StyleChoiceCard>(tr("Modern"), tr("Capsule with mode buttons beside it and a single panel."));
        ggCard->setSelected(m_config.visual_style != "classic");
        clCard->setSelected(m_config.visual_style == "classic");
        ggCard->onClicked = [this, preview, ggCard, clCard] {
            SearchConfig next = m_config;
            next.visual_style = "golden-gate";
            if (commitConfigChange(next, trNoop("Elegant style"))) {
                ggCard->setSelected(true);
                clCard->setSelected(false);
                preview->refreshState(m_config);
            }
        };
        clCard->onClicked = [this, preview, ggCard, clCard] {
            SearchConfig next = m_config;
            next.visual_style = "classic";
            if (commitConfigChange(next, trNoop("Modern style"))) {
                ggCard->setSelected(false);
                clCard->setSelected(true);
                preview->refreshState(m_config);
            }
        };

        auto* optCard = root->addChild<CardBox>();
        auto* themeTitle = optCard->addChild<Label>(tr("Theme"));
        themeTitle->setFontSize(13); themeTitle->setWeight(550); themeTitle->setColor(uiInk().withAlpha(0.95));
        auto* themeDesc = optCard->addChild<Label>(tr("Follow the system, or always light or dark."));
        themeDesc->setFontSize(11.2); themeDesc->setColor(uiMuted());
        auto* themeSeg = optCard->addChild<SegmentedControl>(std::vector<std::string>{tr("System"), tr("Dark"), tr("Light")});
        themeSeg->setContentHeight(26);
        themeSeg->setCurrentIndex(m_config.theme == "dark" ? 1 : m_config.theme == "light" ? 2 : 0, false);
        auto* themeReset = optCard->addChild<ResetDotButton>();
        themeReset->setVisible(m_config.theme != m_defaults.theme);
        themeReset->onClicked = [this] {
            SearchConfig next = m_config;
            next.theme = m_defaults.theme;
            if (commitConfigChange(next, trNoop("default theme"))) rebuildSection();
        };
        themeSeg->onCurrentChanged = [this, preview, themeReset](int idx) {
            SearchConfig next = m_config;
            next.theme = idx == 1 ? "dark" : idx == 2 ? "light" : "auto";
            if (commitConfigChange(next, trNoop("theme"))) {
                themeReset->setVisible(next.theme != m_defaults.theme);
                preview->refreshState(m_config);
            }
        };

        auto* blurTitle = optCard->addChild<Label>(tr("Background blur"));
        blurTitle->setFontSize(13); blurTitle->setWeight(550); blurTitle->setColor(uiInk().withAlpha(0.95));
        auto* blurDesc = optCard->addChild<Label>(tr("How much the background is softened behind the window."));
        blurDesc->setFontSize(11.2); blurDesc->setColor(uiMuted());
        auto* blurSlider = optCard->addChild<Slider>();
        blurSlider->setRange(0, 100);
        blurSlider->setStepSize(1);
        blurSlider->setValue(m_config.blur_strength);
        auto* blurVal = optCard->addChild<Label>(format(tr("{percent}%"), {{"percent", std::to_string(m_config.blur_strength)}}));
        blurVal->setFontSize(12); blurVal->setWeight(600); blurVal->setColor(uiInk().withAlpha(0.92));
        blurVal->setTextAlignment(Label::TextAlignment::Center);
        blurVal->setVerticallyCentered(true);
        auto* blurReset = optCard->addChild<ResetDotButton>();
        blurReset->setVisible(m_config.blur_strength != m_defaults.blur_strength);
        blurReset->onClicked = [this] {
            SearchConfig next = m_config;
            next.blur_strength = m_defaults.blur_strength;
            if (commitConfigChange(next, trNoop("default blur"))) rebuildSection();
        };
        blurSlider->onMoved = [this, preview, blurVal, blurReset](double v) {
            // Only shown until the release, which saves it and can be undone.
            SearchConfig shown = m_config;
            shown.blur_strength = std::clamp(static_cast<int>(std::round(v)), 0, 100);
            blurVal->setText(format(tr("{percent}%"), {{"percent", std::to_string(shown.blur_strength)}}));
            preview->refreshState(shown);
            applyGlass(shown);
            blurReset->setVisible(shown.blur_strength != m_defaults.blur_strength);
        };
        blurSlider->onPressedChanged = [this, blurSlider] {
            if (!blurSlider->isPressed()) {
                SearchConfig next = m_config;
                next.blur_strength = std::clamp(static_cast<int>(std::round(blurSlider->value())), 0, 100);
                commitConfigChange(next, trNoop("blur"), true);
            }
        };

        auto* tintTitle = optCard->addChild<Label>(tr("Glass tint"));
        tintTitle->setFontSize(13); tintTitle->setWeight(550); tintTitle->setColor(uiInk().withAlpha(0.95));
        auto* tintDesc = optCard->addChild<Label>(tr("From more transparent to more tinted. More tint makes the text easier to read."));
        tintDesc->setFontSize(11.2); tintDesc->setColor(uiMuted());
        const auto percentText = [](int value) {
            return format(tr("{percent}%"), {{"percent", std::to_string(value)}});
        };
        const int tintShown = static_cast<int>(std::round(glassTintOf(m_config) * 100.0));
        auto* tintSlider = optCard->addChild<Slider>();
        tintSlider->setRange(SearchConfig::kMinGlassTint, SearchConfig::kMaxGlassTint);
        tintSlider->setStepSize(1);
        tintSlider->setValue(tintShown);
        tintSlider->setEnabled(!m_config.follow_dock_tint);
        auto* tintVal = optCard->addChild<Label>(percentText(tintShown));
        tintVal->setFontSize(12); tintVal->setWeight(600);
        tintVal->setColor(uiInk().withAlpha(m_config.follow_dock_tint ? 0.55 : 0.92));
        tintVal->setTextAlignment(Label::TextAlignment::Center);
        tintVal->setVerticallyCentered(true);
        auto* tintReset = optCard->addChild<ResetDotButton>();
        tintReset->setVisible(!m_config.follow_dock_tint && m_config.glass_tint != m_defaults.glass_tint);
        tintReset->onClicked = [this] {
            SearchConfig next = m_config;
            next.glass_tint = m_defaults.glass_tint;
            if (commitConfigChange(next, trNoop("default tint"))) rebuildSection();
        };
        tintSlider->onMoved = [this, preview, tintVal, tintReset, percentText](double v) {
            // Only shown until the release, which saves it and can be undone.
            SearchConfig shown = m_config;
            shown.glass_tint = std::clamp(static_cast<int>(std::round(v)),
                                          SearchConfig::kMinGlassTint, SearchConfig::kMaxGlassTint);
            tintVal->setText(percentText(shown.glass_tint));
            preview->refreshState(shown);
            applyGlass(shown);
            tintReset->setVisible(shown.glass_tint != m_defaults.glass_tint);
        };
        tintSlider->onPressedChanged = [this, tintSlider] {
            if (!tintSlider->isPressed()) {
                SearchConfig next = m_config;
                next.glass_tint = std::clamp(static_cast<int>(std::round(tintSlider->value())),
                                             SearchConfig::kMinGlassTint, SearchConfig::kMaxGlassTint);
                commitConfigChange(next, trNoop("glass tint"), true);
            }
        };
        auto* dockTitle = optCard->addChild<Label>(tr("Same tint as the dock"));
        dockTitle->setFontSize(13); dockTitle->setWeight(550); dockTitle->setColor(uiInk().withAlpha(0.95));
        auto* dockDesc = optCard->addChild<Label>(tr("Follows the glass effect set for the dock in the system settings."));
        dockDesc->setFontSize(11.2); dockDesc->setColor(uiMuted());
        auto* dockSw = optCard->addChild<Switch>();
        dockSw->setChecked(m_config.follow_dock_tint);
        dockSw->onToggled = [this](bool on) {
            SearchConfig next = m_config;
            next.follow_dock_tint = on;
            if (commitConfigChange(next, trNoop("tint of the dock"))) rebuildSection();
        };

        auto* langCard = root->addChild<CardBox>();
        auto* langTitle = langCard->addChild<Label>(tr("Language"));
        langTitle->setFontSize(13); langTitle->setWeight(550); langTitle->setColor(uiInk().withAlpha(0.95));
        auto* langDesc = langCard->addChild<Label>(tr("Follow the system, or always use the same language."));
        langDesc->setFontSize(11.2); langDesc->setColor(uiMuted());
        std::vector<std::string> languages = {search_core::kSystemLanguage};
        std::vector<std::string> languageNames = {tr("System")};
        for (const std::string& language : search_core::ui_languages()) {
            languages.push_back(language);
            languageNames.push_back(search_core::language_title(language));
        }
        auto* langBox = langCard->addChild<ComboBox>(languageNames);
        const auto chosen = std::ranges::find(languages, m_config.ui_language);
        langBox->setCurrentIndex(chosen == languages.end() ? 0 : static_cast<int>(chosen - languages.begin()));
        langBox->onActivated = [this, languages](int index) {
            if (index < 0 || static_cast<size_t>(index) >= languages.size()
                || languages[static_cast<size_t>(index)] == m_config.ui_language)
                return;
            SearchConfig next = m_config;
            next.ui_language = languages[static_cast<size_t>(index)];
            commitConfigChange(next, trNoop("language"));
        };
        auto* langReset = langCard->addChild<ResetDotButton>();
        langReset->setVisible(m_config.ui_language != m_defaults.ui_language);
        langReset->onClicked = [this] {
            SearchConfig next = m_config;
            next.ui_language = m_defaults.ui_language;
            commitConfigChange(next, trNoop("default language"));
        };

        auto* note = root->addChild<Label>(tr("The glass is the native one of the system and is always on."));
        note->setFontSize(11.4);
        note->setColor(uiMuted());
        note->setWrap(true);

        root->onLayout = [=, this] {
            const double w = std::max(260.0, root->geometry().width - 12);
            double y = 2;
            preview->setGeometry({4, y, w, 166});
            y += 178;
            styleCard->setGeometry({4, y, w, 114});
            styleHeading->setGeometry({16, 10, w - 32, 16});
            const double cw = (w - 42) * 0.5;
            ggCard->setGeometry({14, 30, cw, 72});
            clCard->setGeometry({26 + cw, 30, cw, 72});
            y += 126;

            themeTitle->setGeometry({16, 14, w - 270, 20});
            placeDescription(themeDesc, {16, 34, w - 270, 18});
            themeReset->setGeometry({w - 40, 20, 24, 24});
            themeSeg->setGeometry({w - 252, 17, 206, 30});

            blurTitle->setGeometry({16, 74, w - 280, 20});
            const double blurRoom = placeDescription(blurDesc, {16, 94, w - 280, 18});
            blurReset->setGeometry({w - 40, 80, 24, 24});
            blurVal->setGeometry({w - 86, 80, 42, 24});
            blurSlider->setGeometry({w - 246, 79, 154, 26});

            const double tintTop = 134 + blurRoom;
            tintTitle->setGeometry({16, tintTop, w - 280, 20});
            const double tintRoom = placeDescription(tintDesc, {16, tintTop + 20, w - 280, 18});
            tintReset->setGeometry({w - 40, tintTop + 6, 24, 24});
            tintVal->setGeometry({w - 86, tintTop + 6, 42, 24});
            tintSlider->setGeometry({w - 246, tintTop + 5, 154, 26});

            const double dockTop = tintTop + 60 + tintRoom;
            dockTitle->setGeometry({16, dockTop, w - 120, 20});
            const double dockRoom = placeDescription(dockDesc, {16, dockTop + 20, w - 120, 18});
            dockSw->setGeometry({w - 58, dockTop + 6, 42, 26});
            optCard->setGeometry({4, y, w, dockTop + 54 + dockRoom});
            y += dockTop + 66 + dockRoom;

            langTitle->setGeometry({16, 12, w - 270, 20});
            const double langRoom = placeDescription(langDesc, {16, 32, w - 270, 18});
            langCard->setGeometry({4, y, w, 64 + langRoom});
            langBox->setGeometry({w - 252, 17, 206, 30});
            langReset->setGeometry({w - 40, 20, 24, 24});
            y += 76 + langRoom;

            note->setGeometry({8, y, w - 8, 32});
            root->setDesiredHeight(y + 42);
        };
    }

    // The AppImages that open without a question, each with its own button to
    // take that back.
    struct AllowedCard {
        CardBox* card = nullptr;
        Label* heading = nullptr;
        Label* note = nullptr;
        PillButton* removeAll = nullptr;
        struct Row { ThemeIcon* icon; Label* name; Label* place; PillButton* remove; };
        std::vector<Row> rows;
    };

    AllowedCard buildAllowed(SettingsContentView* root)
    {
        AllowedCard made;
        made.card = root->addChild<CardBox>();
        made.heading = makeCardHeading(made.card, tr("ALLOWED APPIMAGES"));
        m_shownAllowed = m_usageStore ? m_usageStore->allowed_appimages() : decltype(m_shownAllowed){};
        made.note = made.card->addChild<Label>(
            m_shownAllowed.empty()
                ? tr("No AppImage is allowed yet. Search asks the first time you open one.")
                : tr("They open without asking. When you remove one, the file stays where it is and Search asks again before opening it."));
        made.note->setFontSize(11.2); made.note->setColor(uiMuted()); made.note->setWrap(true);
        if (m_shownAllowed.empty())
            return made;

        made.removeAll = made.card->addChild<PillButton>(tr("Remove All"), PillButton::Tone::Subtle);
        made.removeAll->setCompact(true);
        made.removeAll->onClicked = [this] {
            openConfirmDialog(tr("Remove all permissions?"),
                              tr("Search asks again before opening each AppImage. No file is deleted."),
                              tr("Remove All"), true, [this] {
                                  m_usageStore->forget_appimages();
                                  rebuildSection();
                                  m_toast.show(tr("Permissions removed"), Toast::Normal);
                              });
        };

        struct Known { std::string path; std::string identity; search_core::AppEntry app; };
        std::vector<Known> known;
        for (const auto& [path, identity] : m_shownAllowed)
            known.push_back({path, identity, search_core::known_appimage(path)});
        std::ranges::stable_sort(known, {}, [](const Known& one) { return search_core::lower(one.app.name); });
        for (const Known& one : known) {
            AllowedCard::Row row{};
            row.icon = made.card->addChild<ThemeIcon>("", 32);
            row.icon->setIconName(search_core::app_icon_for(one.app.icon, 32 * std::max(1.0, m_window.scale())));
            if (row.icon->path(1).empty())
                row.icon->setIconName("application-x-executable");
            row.name = made.card->addChild<Label>(one.app.name);
            row.name->setFontSize(12.8); row.name->setWeight(550); row.name->setColor(uiInk().withAlpha(0.94));
            const std::string now = search_core::appimage_identity(one.path).value_or("");
            std::string place = shortPath(one.path);
            if (now.empty())
                place = format(tr("No longer in {folder}"), {{"folder", shortPath(search_core::path_parent(one.path))}});
            else if (now != one.identity)
                place = tr("The file changed. Search asks again before opening it.");
            row.place = made.card->addChild<Label>(place);
            row.place->setFontSize(10.8);
            row.place->setColor(now == one.identity ? uiMuted()
                                : isDarkUi()        ? Color::rgb(0xffc46b)
                                                    : Color::rgb(0x8f5200));
            row.remove = made.card->addChild<PillButton>(tr("Remove"), PillButton::Tone::Subtle);
            row.remove->setCompact(true);
            row.remove->onClicked = [this, path = one.path, identity = one.identity, name = one.app.name] {
                m_usageStore->forget_appimage(path);
                m_toast.show(format(tr("Search asks again before opening {name}"), {{"name", name}}), Toast::Normal, tr("Undo"),
                             [this, path, identity] {
                                 m_usageStore->allow_appimage(path, identity);
                                 rebuildSection();
                             });
                rebuildSection(); // last: this button goes with it
            };
            made.rows.push_back(row);
        }
        return made;
    }

    // Returns the height of the card.
    static double layoutAllowed(const AllowedCard& made, double y, double w)
    {
        const double all = made.removeAll ? made.removeAll->sizeHint().width : 0.0;
        made.heading->setGeometry({16, 12, w - 48 - all, 16});
        if (made.removeAll)
            made.removeAll->setGeometry({w - 16 - all, 8, all, 24});
        const double note = std::ceil(made.note->heightForWidth(w - 32));
        made.note->setGeometry({16, 36, w - 32, note});
        double at = 36 + note + 10;
        for (const AllowedCard::Row& row : made.rows) {
            const double button = row.remove->sizeHint().width;
            row.icon->setGeometry({16, at + 5, 32, 32});
            row.name->setGeometry({60, at + 4, w - 92 - button, 18});
            row.place->setGeometry({60, at + 22, w - 92 - button, 16});
            row.remove->setGeometry({w - 16 - button, at + 9, button, 24});
            at += 46;
        }
        const double height = at + (made.rows.empty() ? 2 : 6);
        made.card->setGeometry({4, y, w, height});
        return height;
    }

    // ---------- Section 1: Busca ----------
    void buildSearch(SettingsContentView* root)
    {
        auto* localCard = root->addChild<CardBox>();
        auto* localH = makeCardHeading(localCard, tr("SOURCES AND LIMITS"));

        auto* maxLbl = localCard->addChild<Label>(tr("Results per category"));
        maxLbl->setFontSize(13); maxLbl->setWeight(550); maxLbl->setColor(uiInk().withAlpha(0.95));
        auto* maxDesc = localCard->addChild<Label>(tr("How many items each group shows in the general search (3 to 20)."));
        maxDesc->setFontSize(11.2); maxDesc->setColor(uiMuted());
        auto* maxDec = localCard->addChild<PillButton>("−", PillButton::Tone::Subtle); maxDec->setCompact(true);
        auto* maxVal = localCard->addChild<Label>(std::to_string(m_config.max_results_per_category));
        maxVal->setFontSize(13); maxVal->setWeight(600); maxVal->setTextAlignment(Label::TextAlignment::Center); maxVal->setVerticallyCentered(true); maxVal->setColor(uiInk().withAlpha(0.95));
        auto* maxInc = localCard->addChild<PillButton>("+", PillButton::Tone::Subtle); maxInc->setCompact(true);
        auto* maxReset = localCard->addChild<ResetDotButton>();
        maxReset->setVisible(m_config.max_results_per_category != m_defaults.max_results_per_category);
        auto setMax = [this, maxVal, maxReset](int v) {
            SearchConfig next = m_config;
            next.max_results_per_category = std::clamp(v, SearchConfig::kMinResultsPerCategory, SearchConfig::kMaxResultsPerCategory);
            if (commitConfigChange(next, trNoop("results per category"))) {
                maxVal->setText(std::to_string(m_config.max_results_per_category));
                maxReset->setVisible(m_config.max_results_per_category != m_defaults.max_results_per_category);
            }
        };
        maxDec->onClicked = [this, setMax] { setMax(m_config.max_results_per_category - 1); };
        maxInc->onClicked = [this, setMax] { setMax(m_config.max_results_per_category + 1); };
        maxReset->onClicked = [this, setMax] { setMax(m_defaults.max_results_per_category); };

        auto* reefLbl = localCard->addChild<Label>(tr("Reef applications"));
        reefLbl->setFontSize(13); reefLbl->setWeight(550); reefLbl->setColor(uiInk().withAlpha(0.95));
        auto* reefDesc = localCard->addChild<Label>(tr("Shows compatible applications installed by Reef."));
        reefDesc->setFontSize(11.2); reefDesc->setColor(uiMuted());
        auto* reefSw = localCard->addChild<Switch>();
        reefSw->setChecked(m_config.enable_reef_apps);
        reefSw->onToggled = [this](bool on) {
            SearchConfig next = m_config;
            next.enable_reef_apps = on;
            commitConfigChange(next, trNoop("applications of Reef"));
        };

        auto* imgLbl = localCard->addChild<Label>(tr("AppImages"));
        imgLbl->setFontSize(13); imgLbl->setWeight(550); imgLbl->setColor(uiInk().withAlpha(0.95));
        auto* imgDesc = localCard->addChild<Label>(tr("What Enter does. The first time, Search always asks before opening."));
        imgDesc->setFontSize(11.2); imgDesc->setColor(uiMuted());
        auto* imgSeg = localCard->addChild<SegmentedControl>(std::vector<std::string>{tr("Open"), tr("Always Ask")});
        imgSeg->setContentHeight(26);
        imgSeg->setCurrentIndex(m_config.appimage_action == "ask" ? 1 : 0, false);
        imgSeg->onCurrentChanged = [this](int idx) {
            SearchConfig next = m_config;
            next.appimage_action = idx == 1 ? "ask" : "open";
            commitConfigChange(next, trNoop("opening of AppImages"));
        };
        auto* auxLbl = localCard->addChild<Label>(tr("Extra system search"));
        auxLbl->setFontSize(13); auxLbl->setWeight(550); auxLbl->setColor(uiInk().withAlpha(0.95));
        auto* auxDesc = localCard->addChild<Label>(tr("Helps to find files outside the selected folders."));
        auxDesc->setFontSize(11.2); auxDesc->setColor(uiMuted());
        auto* auxSw = localCard->addChild<Switch>();
        auxSw->setChecked(m_config.enable_plocate_fallback);
        auxSw->onToggled = [this](bool on) {
            SearchConfig next = m_config;
            next.enable_plocate_fallback = on;
            commitConfigChange(next, trNoop("extra system search"));
        };

        const AllowedCard allowed = buildAllowed(root);

        auto* netCard = root->addChild<CardBox>();
        auto* netH = makeCardHeading(netCard, tr("INTERNET FEATURES"));

        auto* webLbl = netCard->addChild<Label>(tr("Web search"));
        webLbl->setFontSize(13); webLbl->setWeight(550); webLbl->setColor(uiInk().withAlpha(0.95));
        auto* webDesc = netCard->addChild<Label>(tr("Offers to open the text in the default browser when you choose."));
        webDesc->setFontSize(11.2); webDesc->setColor(uiMuted());
        auto* webSw = netCard->addChild<Switch>();
        webSw->setChecked(m_config.enable_web_search);
        webSw->onToggled = [this](bool on) {
            SearchConfig next = m_config;
            next.enable_web_search = on;
            commitConfigChange(next, trNoop("web search"));
        };

        auto* urlLbl = netCard->addChild<Label>(tr("Search engine address"));
        urlLbl->setFontSize(13); urlLbl->setWeight(550); urlLbl->setColor(uiInk().withAlpha(0.95));
        auto* urlDesc = netCard->addChild<Label>(tr("Put {query} where the searched text goes."));
        urlDesc->setFontSize(11.2); urlDesc->setColor(uiMuted());
        auto* urlField = netCard->addChild<TextField>(m_config.web_search_url);
        urlField->setFontSize(11.8);
        auto* urlErr = netCard->addChild<Label>("");
        urlErr->setFontSize(11.0);
        urlErr->setColor(isDarkUi() ? Color::rgb(0xff9b9b) : Color::rgb(0xb42323));
        urlErr->setVisible(false);
        auto* urlReset = netCard->addChild<ResetDotButton>();
        urlReset->setVisible(m_config.web_search_url != m_defaults.web_search_url);
        auto saveUrl = [this, urlField, urlErr, urlReset] {
            const std::string text = search_core::strip(urlField->text());
            if (!search_core::is_valid_url_template(text)) {
                urlErr->setText(tr("Start with https:// or http:// and include {query}. The previous address was kept."));
                urlErr->setVisible(true);
                setStatus(tr("Invalid search address — nothing was saved"), StatusKind::Error);
                return;
            }
            urlErr->setVisible(false);
            SearchConfig next = m_config;
            next.web_search_url = text;
            if (next.web_search_url != m_config.web_search_url && commitConfigChange(next, trNoop("search engine address")))
                urlReset->setVisible(next.web_search_url != m_defaults.web_search_url);
        };
        urlField->onAccepted = saveUrl;
        urlField->onEditingFinished = saveUrl;
        urlReset->onClicked = [this] {
            SearchConfig next = m_config;
            next.web_search_url = m_defaults.web_search_url;
            if (commitConfigChange(next, trNoop("default search engine"))) rebuildSection();
        };

        auto* dictLbl = netCard->addChild<Label>(tr("Online dictionary"));
        dictLbl->setFontSize(13); dictLbl->setWeight(550); dictLbl->setColor(uiInk().withAlpha(0.95));
        auto* dictDesc = netCard->addChild<Label>(tr("Looks up meanings on the internet when you type “define”."));
        dictDesc->setFontSize(11.2); dictDesc->setColor(uiMuted());
        auto* dictSw = netCard->addChild<Switch>();
        dictSw->setChecked(m_config.enable_dictionary_online);
        dictSw->onToggled = [this](bool on) {
            SearchConfig next = m_config;
            next.enable_dictionary_online = on;
            commitConfigChange(next, trNoop("online dictionary"));
        };

        auto* note = root->addChild<Label>(tr("Nothing is sent to the internet automatically while you type."));
        note->setFontSize(11.4); note->setColor(uiMuted()); note->setWrap(true);

        root->onLayout = [=, this] {
            const double w = std::max(260.0, root->geometry().width - 12);
            double y = 4;
            localH->setGeometry({16, 10, w - 32, 16});
            maxLbl->setGeometry({16, 32, w - 180, 20}); placeDescription(maxDesc, {16, 52, w - 180, 18});
            maxReset->setGeometry({w - 150, 40, 24, 24});
            maxDec->setGeometry({w - 120, 40, 30, 24});
            maxVal->setGeometry({w - 86, 40, 32, 24});
            maxInc->setGeometry({w - 50, 40, 30, 24});

            reefLbl->setGeometry({16, 84, w - 90, 20}); placeDescription(reefDesc, {16, 104, w - 90, 18});
            reefSw->setGeometry({w - 58, 90, 42, 26});
            const double segW = 190;
            imgLbl->setGeometry({16, 134, w - segW - 48, 20});
            const double imgRoom = placeDescription(imgDesc, {16, 154, w - segW - 48, 18});
            imgSeg->setGeometry({w - segW - 16, 140, segW, 28});
            const double auxY = 184 + imgRoom;
            auxLbl->setGeometry({16, auxY, w - 90, 20}); const double auxRoom = placeDescription(auxDesc, {16, auxY + 20, w - 90, 18});
            auxSw->setGeometry({w - 58, auxY + 6, 42, 26});
            localCard->setGeometry({4, y, w, auxY + 50 + auxRoom});
            y += auxY + 62 + auxRoom;

            y += layoutAllowed(allowed, y, w) + 12;

            netH->setGeometry({16, 10, w - 32, 16});
            webLbl->setGeometry({16, 32, w - 90, 20}); placeDescription(webDesc, {16, 52, w - 90, 18});
            webSw->setGeometry({w - 58, 38, 42, 26});
            urlLbl->setGeometry({16, 82, w - 80, 20}); placeDescription(urlDesc, {16, 100, w - 80, 18});
            urlReset->setGeometry({w - 40, 120, 24, 24});
            urlField->setGeometry({16, 120, w - 64, 30});
            urlErr->setGeometry({16, 152, w - 32, 16});
            dictLbl->setGeometry({16, 170, w - 90, 20}); const double dictRoom = placeDescription(dictDesc, {16, 190, w - 90, 18});
            dictSw->setGeometry({w - 58, 176, 42, 26});
            netCard->setGeometry({4, y, w, 218 + dictRoom});
            y += 228 + dictRoom;

            note->setGeometry({8, y, w - 8, 22});
            root->setDesiredHeight(y + 30);
        };
    }

    // ---------- Section 2: Arquivos e índice ----------
    void buildFiles(SettingsContentView* root)
    {
        auto* statusCard = root->addChild<CardBox>();
        m_idxTitleLbl = statusCard->addChild<Label>(format(tr("Files indexed: {count}"), {{"count", "…"}}));
        m_idxTitleLbl->setFontSize(13.5); m_idxTitleLbl->setWeight(600); m_idxTitleLbl->setColor(uiInk().withAlpha(0.95));
        m_idxMetaLbl = statusCard->addChild<Label>("");
        m_idxMetaLbl->setFontSize(11.4); m_idxMetaLbl->setColor(uiMuted());
        m_reindexBtn = statusCard->addChild<PillButton>(tr("Reindex Now"), PillButton::Tone::Primary);
        m_reindexBtn->onClicked = [this] {
            m_pendingReindex = false;
            if (!m_headless)
                search_core::send_ipc_message(search_core::daemon_socket_path(), Json::object({{"cmd", "reindex"}}), 1.0);
            m_toast.show(tr("Index update started"), Toast::Short);
            refreshIndexStatus();
        };
        m_idxBar = statusCard->addChild<ProgressBar>();
        m_idxBar->setVisible(false);

        // Included folders
        auto* dirsCard = root->addChild<CardBox>();
        auto* dirsH = makeCardHeading(dirsCard, tr("INCLUDED FOLDERS"));
        auto* addDirBtn = dirsCard->addChild<PillButton>(tr("Add Folder…"), PillButton::Tone::Neutral);
        addDirBtn->setCompact(true);
        addDirBtn->onClicked = [this] {
            pickFolder([this](const std::string& path) {
                SearchConfig next = m_config;
                const std::string norm = search_core::pure_path(path);
                if (std::ranges::find(next.indexed_dirs, norm) != next.indexed_dirs.end()) {
                    m_toast.show(tr("This folder is already in the list."), Toast::Short);
                    return;
                }
                next.indexed_dirs.push_back(norm);
                if (commitConfigChange(next, trNoop("folder added"), true, true))
                    rebuildSection();
            });
        };
        struct DirRow { Label* name; Label* path; PillButton* remove; };
        std::vector<DirRow> dirRows;
        for (size_t i = 0; i < m_config.indexed_dirs.size(); ++i) {
            auto* nameLbl = dirsCard->addChild<Label>(localizedFolderName(m_config.indexed_dirs[i]));
            nameLbl->setFontSize(12.6); nameLbl->setWeight(550); nameLbl->setColor(uiInk().withAlpha(0.94));
            auto* pathLbl = dirsCard->addChild<Label>(shortPath(m_config.indexed_dirs[i]));
            pathLbl->setFontSize(10.6); pathLbl->setColor(uiMuted());
            auto* rm = dirsCard->addChild<PillButton>(tr("Remove"), PillButton::Tone::Subtle);
            rm->setCompact(true);
            rm->onClicked = [this, i] {
                SearchConfig next = m_config;
                if (i < next.indexed_dirs.size())
                    next.indexed_dirs.erase(next.indexed_dirs.begin() + static_cast<ptrdiff_t>(i));
                if (next.indexed_dirs.empty())
                    next.indexed_dirs = search_core::default_indexed_dirs();
                if (commitConfigChange(next, trNoop("folder removed"), true, true))
                    rebuildSection();
            };
            dirRows.push_back({nameLbl, pathLbl, rm});
        }

        // Exclusions
        auto* exCard = root->addChild<CardBox>();
        auto* exH = makeCardHeading(exCard, tr("IGNORED FOLDERS AND TYPES"));
        auto* exDirsLbl = exCard->addChild<Label>(format(tr("Ignored folder names: {names}"),
                                                         {{"names", search_core::join(m_config.excluded_dirs, ", ")}}));
        exDirsLbl->setFontSize(11.4); exDirsLbl->setColor(uiInk().withAlpha(0.84)); exDirsLbl->setWrap(true);
        auto* exDirField = exCard->addChild<TextField>();
        exDirField->setPlaceholder(tr("E.g. build, dist"));
        exDirField->setFontSize(11.6);
        auto* exDirAdd = exCard->addChild<PillButton>(tr("Add Name"), PillButton::Tone::Subtle); exDirAdd->setCompact(true);
        exDirAdd->onClicked = [this, exDirField] {
            const std::string name = search_core::strip(exDirField->text());
            if (name.empty()) return;
            SearchConfig next = m_config;
            if (std::ranges::find(next.excluded_dirs, name) == next.excluded_dirs.end())
                next.excluded_dirs.push_back(name);
            if (commitConfigChange(next, trNoop("ignored folder"), true, true))
                rebuildSection();
        };
        auto* exDirReset = exCard->addChild<PillButton>(tr("Clear Extras"), PillButton::Tone::Subtle); exDirReset->setCompact(true);
        exDirReset->onClicked = [this] {
            SearchConfig next = m_config;
            next.excluded_dirs = m_defaults.excluded_dirs;
            if (commitConfigChange(next, trNoop("default ignored folders"), true, true))
                rebuildSection();
        };

        auto* exPathsLbl = exCard->addChild<Label>(
            m_config.excluded_paths.empty()
                ? std::string(tr("Specific places ignored: none"))
                : format(tr("Specific places ignored: {places}"), {{"places", search_core::join(m_config.excluded_paths, ", ")}}));
        exPathsLbl->setFontSize(11.4); exPathsLbl->setColor(uiInk().withAlpha(0.84)); exPathsLbl->setWrap(true);
        auto* exPathBtn = exCard->addChild<PillButton>(tr("Ignore Folder…"), PillButton::Tone::Subtle); exPathBtn->setCompact(true);
        exPathBtn->onClicked = [this] {
            pickFolder([this](const std::string& p) {
                SearchConfig next = m_config;
                const std::string pp = prettyPath(search_core::pure_path(p));
                if (std::ranges::find(next.excluded_paths, pp) == next.excluded_paths.end())
                    next.excluded_paths.push_back(pp);
                if (commitConfigChange(next, trNoop("ignored place"), true, true))
                    rebuildSection();
            });
        };
        auto* exPathClear = exCard->addChild<PillButton>(tr("Clear"), PillButton::Tone::Subtle); exPathClear->setCompact(true);
        exPathClear->setEnabled(!m_config.excluded_paths.empty());
        exPathClear->onClicked = [this] {
            SearchConfig next = m_config;
            next.excluded_paths.clear();
            if (commitConfigChange(next, trNoop("ignored places cleared"), true, true))
                rebuildSection();
        };

        auto* exExtLbl = exCard->addChild<Label>(format(tr("Ignored extensions: {extensions}"),
                                                        {{"extensions", search_core::join(m_config.excluded_extensions, ", ")}}));
        exExtLbl->setFontSize(11.4); exExtLbl->setColor(uiInk().withAlpha(0.84)); exExtLbl->setWrap(true);
        auto* exExtField = exCard->addChild<TextField>();
        exExtField->setPlaceholder(tr("E.g. .bak"));
        exExtField->setFontSize(11.6);
        auto* exExtAdd = exCard->addChild<PillButton>(tr("Add Type"), PillButton::Tone::Subtle); exExtAdd->setCompact(true);
        exExtAdd->onClicked = [this, exExtField] {
            std::string ext = search_core::lower(search_core::strip(exExtField->text()));
            if (ext.empty()) return;
            if (ext.front() != '.') ext = "." + ext;
            SearchConfig next = m_config;
            if (std::ranges::find(next.excluded_extensions, ext) == next.excluded_extensions.end())
                next.excluded_extensions.push_back(ext);
            if (commitConfigChange(next, trNoop("ignored extension"), true, true))
                rebuildSection();
        };

        // Indexing options & limits
        auto* optCard = root->addChild<CardBox>();
        auto* hidLbl = optCard->addChild<Label>(tr("Include hidden files"));
        hidLbl->setFontSize(13); hidLbl->setWeight(550); hidLbl->setColor(uiInk().withAlpha(0.95));
        auto* hidDesc = optCard->addChild<Label>(tr("Includes files and folders that start with a dot."));
        hidDesc->setFontSize(11.2); hidDesc->setColor(uiMuted());
        auto* hidSw = optCard->addChild<Switch>(); hidSw->setChecked(m_config.index_hidden_files);
        hidSw->onToggled = [this](bool on) {
            SearchConfig next = m_config; next.index_hidden_files = on;
            commitConfigChange(next, trNoop("hidden files"), true, true);
        };

        auto* cntLbl = optCard->addChild<Label>(tr("Search inside text files"));
        cntLbl->setFontSize(13); cntLbl->setWeight(550); cntLbl->setColor(uiInk().withAlpha(0.95));
        auto* cntDesc = optCard->addChild<Label>(tr("Finds words inside plain text documents."));
        cntDesc->setFontSize(11.2); cntDesc->setColor(uiMuted());
        auto* cntSw = optCard->addChild<Switch>(); cntSw->setChecked(m_config.index_file_contents);
        cntSw->onToggled = [this](bool on) {
            SearchConfig next = m_config; next.index_file_contents = on;
            commitConfigChange(next, trNoop("contents of text files"), true, true);
        };

        auto* limLbl = optCard->addChild<Label>(tr("Safety limits"));
        limLbl->setFontSize(13); limLbl->setWeight(550); limLbl->setColor(uiInk().withAlpha(0.95));
        auto* limDesc = optCard->addChild<Label>(tr("Maximum size of each text (KB) and total of files."));
        limDesc->setFontSize(11.2); limDesc->setColor(uiMuted());
        auto* kbField = optCard->addChild<TextField>(std::to_string(m_config.max_content_file_kb));
        kbField->setFontSize(11.8);
        auto* maxField = optCard->addChild<TextField>(std::to_string(m_config.max_indexed_files));
        maxField->setFontSize(11.8);
        auto saveLimits = [this, kbField, maxField] {
            const auto kb = parseStrictInt(kbField->text());
            const auto mx = parseStrictInt(maxField->text());
            if (!kb || !mx) {
                setStatus(tr("Use only numbers in the limits"), StatusKind::Error);
                return;
            }
            SearchConfig next = m_config;
            next.max_content_file_kb = static_cast<int>(*kb);
            next.max_indexed_files = static_cast<int>(*mx);
            commitConfigChange(next, trNoop("file limits"), true, true);
        };
        kbField->onEditingFinished = saveLimits; kbField->onAccepted = saveLimits;
        maxField->onEditingFinished = saveLimits; maxField->onAccepted = saveLimits;

        updateIndexWidgets();

        root->onLayout = [=, this] {
            const double w = std::max(260.0, root->geometry().width - 12);
            double y = 4;
            statusCard->setGeometry({4, y, w, 78});
            m_idxTitleLbl->setGeometry({16, 12, w - 180, 22});
            m_idxMetaLbl->setGeometry({16, 36, w - 180, 18});
            const double rbW = m_reindexBtn->sizeHint().width;
            m_reindexBtn->setGeometry({w - 16 - rbW, 18, rbW, 30});
            m_idxBar->setGeometry({16, 62, w - 32, 6});
            y += 90;

            const double dirsCardH = 44 + std::max<size_t>(1, dirRows.size()) * 42 + 8;
            dirsCard->setGeometry({4, y, w, dirsCardH});
            dirsH->setGeometry({16, 12, w - 180, 16});
            const double abW = addDirBtn->sizeHint().width;
            addDirBtn->setGeometry({w - 16 - abW, 8, abW, 24});
            double dy = 40;
            for (const DirRow& row : dirRows) {
                const double rw = row.remove->sizeHint().width;
                row.name->setGeometry({16, dy + 2, w - 42 - rw, 18});
                row.path->setGeometry({16, dy + 20, w - 42 - rw, 16});
                row.remove->setGeometry({w - 16 - rw, dy + 8, rw, 24});
                dy += 42;
            }
            y += dirsCardH + 12;

            const double dirsExtra = extraHeight(exDirsLbl, w - 32, 34);
            const double pathsExtra = extraHeight(exPathsLbl, w - 32, 20);
            const double extExtra = extraHeight(exExtLbl, w - 32, 32);
            // Two buttons in a row, the second below when it does not fit.
            const auto placeButtons = [w](double x, double by, PillButton* first, PillButton* second) {
                const double fw = first->sizeHint().width;
                const double sw = second->sizeHint().width;
                const bool fits = x + fw + 8 + sw <= w - 16;
                first->setGeometry({x, by, fw, 24});
                second->setGeometry({fits ? x + fw + 8 : x, fits ? by : by + 30, sw, 24});
                return fits ? 0.0 : 30.0;
            };
            exH->setGeometry({16, 10, w - 32, 16});
            exDirsLbl->setGeometry({16, 32, w - 32, 34 + dirsExtra});
            double ey = dirsExtra;
            exDirField->setGeometry({16, ey + 68, 170, 28});
            ey += placeButtons(194, ey + 70, exDirAdd, exDirReset);

            exPathsLbl->setGeometry({16, ey + 106, w - 32, 20 + pathsExtra});
            ey += pathsExtra;
            ey += placeButtons(16, ey + 128, exPathBtn, exPathClear);

            exExtLbl->setGeometry({16, ey + 160, w - 32, 32 + extExtra});
            ey += extExtra;
            exExtField->setGeometry({16, ey + 194, 140, 28});
            exExtAdd->setGeometry({164, ey + 196, exExtAdd->sizeHint().width, 24});
            exCard->setGeometry({4, y, w, ey + 232});
            y += ey;
            y += 244;

            hidLbl->setGeometry({16, 14, w - 90, 20}); placeDescription(hidDesc, {16, 34, w - 90, 18});
            hidSw->setGeometry({w - 58, 20, 42, 26});
            cntLbl->setGeometry({16, 68, w - 90, 20}); placeDescription(cntDesc, {16, 88, w - 90, 18});
            cntSw->setGeometry({w - 58, 74, 42, 26});
            limLbl->setGeometry({16, 122, w - 240, 20}); const double limRoom = placeDescription(limDesc, {16, 142, w - 240, 18});
            kbField->setGeometry({w - 206, 126, 84, 28});
            maxField->setGeometry({w - 114, 126, 98, 28});
            optCard->setGeometry({4, y, w, 168 + limRoom});
            root->setDesiredHeight(y + 184 + limRoom);
        };
    }

    // ---------- Section 3: Área de transferência ----------
    void buildClipboard(SettingsContentView* root)
    {
        auto* card = root->addChild<CardBox>();
        auto* onLbl = card->addChild<Label>(tr("Show the history in the search"));
        onLbl->setFontSize(13); onLbl->setWeight(550); onLbl->setColor(uiInk().withAlpha(0.95));
        auto* onDesc = card->addChild<Label>(tr("Shows the items copied recently when you open the Clipboard mode."));
        onDesc->setFontSize(11.2); onDesc->setColor(uiMuted()); onDesc->setWrap(true);
        auto* onSw = card->addChild<Switch>(); onSw->setChecked(m_config.enable_clipboard_history);
        onSw->onToggled = [this](bool on) {
            SearchConfig next = m_config; next.enable_clipboard_history = on;
            commitConfigChange(next, trNoop("clipboard history"));
        };

        auto* capLbl = card->addChild<Label>(tr("Maximum of items kept"));
        capLbl->setFontSize(13); capLbl->setWeight(550); capLbl->setColor(uiInk().withAlpha(0.95));
        auto* capDesc = card->addChild<Label>(tr("Older items beyond this limit are removed from the history (20 to 1,000)."));
        capDesc->setFontSize(11.2); capDesc->setColor(uiMuted()); capDesc->setWrap(true);
        auto* capDec = card->addChild<PillButton>("−", PillButton::Tone::Subtle); capDec->setCompact(true);
        auto* capVal = card->addChild<Label>(std::to_string(m_config.max_clipboard_items));
        capVal->setFontSize(13); capVal->setWeight(600); capVal->setTextAlignment(Label::TextAlignment::Center); capVal->setVerticallyCentered(true); capVal->setColor(uiInk().withAlpha(0.95));
        auto* capInc = card->addChild<PillButton>("+", PillButton::Tone::Subtle); capInc->setCompact(true);
        auto* capReset = card->addChild<ResetDotButton>();
        capReset->setVisible(m_config.max_clipboard_items != m_defaults.max_clipboard_items);
        auto setCap = [this, capVal, capReset](int v) {
            SearchConfig next = m_config;
            next.max_clipboard_items = std::clamp(v, SearchConfig::kMinClipboardItems, SearchConfig::kMaxClipboardItems);
            if (commitConfigChange(next, trNoop("history limit"))) {
                if (!m_headless) {
                    search_core::ClipboardStore store(next);
                    store.prune();
                }
                capVal->setText(std::to_string(m_config.max_clipboard_items));
                capReset->setVisible(m_config.max_clipboard_items != m_defaults.max_clipboard_items);
            }
        };
        capDec->onClicked = [this, setCap] { setCap(m_config.max_clipboard_items - 20); };
        capInc->onClicked = [this, setCap] { setCap(m_config.max_clipboard_items + 20); };
        capReset->onClicked = [this, setCap] { setCap(m_defaults.max_clipboard_items); };

        auto* infoCard = root->addChild<CardBox>();
        const size_t currentCount = m_headless ? size_t{42} : search_core::native_history_count();
        auto* stLbl = infoCard->addChild<Label>(format(tr("Items saved now: {count}"), {{"count", format_integer(static_cast<int64_t>(currentCount))}}));
        stLbl->setFontSize(13); stLbl->setWeight(550); stLbl->setColor(uiInk().withAlpha(0.95));
        auto* stDesc = infoCard->addChild<Label>(tr("Lowering the limit or clearing here also updates the history saved in the system."));
        stDesc->setFontSize(11.2); stDesc->setColor(uiMuted()); stDesc->setWrap(true);
        auto* clrBtn = infoCard->addChild<PillButton>(tr("Clear History…"), PillButton::Tone::Danger);
        clrBtn->onClicked = [this] {
            openConfirmDialog(tr("Clear the clipboard history?"),
                              tr("All copied items saved on this computer will be erased. This cannot be undone."),
                              tr("Clear Now"), true, [this] {
                                  if (!m_headless) {
                                      search_core::ClipboardStore store(m_config);
                                      store.clear();
                                      search_core::send_ipc_message(search_core::ui_socket_path(),
                                                                  Json::object({{"op", "clear_clipboard"}}), 1.0);
                                  }
                                  rebuildSection();
                                  m_toast.show(tr("History cleared"), Toast::Short);
                              });
        };

        root->onLayout = [=, this] {
            const double w = std::max(260.0, root->geometry().width - 12);
            double y = 4;
            const double capExtra = extraHeight(capDesc, w - 210, 30);
            card->setGeometry({4, y, w, 134 + capExtra});
            onLbl->setGeometry({16, 14, w - 90, 20}); onDesc->setGeometry({16, 36, w - 90, 30});
            onSw->setGeometry({w - 58, 22, 42, 26});
            capLbl->setGeometry({16, 74, w - 210, 20}); capDesc->setGeometry({16, 94, w - 210, 30 + capExtra});
            capReset->setGeometry({w - 178, 86, 24, 24});
            capDec->setGeometry({w - 148, 86, 28, 24});
            capVal->setGeometry({w - 116, 86, 56, 24});
            capInc->setGeometry({w - 56, 86, 28, 24});
            y += 146 + capExtra;

            const double cbW = clrBtn->sizeHint().width;
            const double stExtra = extraHeight(stDesc, w - 48 - cbW, 34);
            infoCard->setGeometry({4, y, w, 88 + stExtra});
            stLbl->setGeometry({16, 16, w - 48 - cbW, 20});
            stDesc->setGeometry({16, 38, w - 48 - cbW, 34 + stExtra});
            clrBtn->setGeometry({w - 16 - cbW, 29, cbW, 30});
            root->setDesiredHeight(y + 104 + stExtra);
        };
    }

    // ---------- Section 4: Atalhos ----------
    void buildShortcuts(SettingsContentView* root)
    {
        auto* gCard = root->addChild<CardBox>();
        auto* gHead = makeCardHeading(gCard, tr("SHORTCUT TO OPEN THE SEARCH"));
        const std::string curLabel = m_currentShortcut ? m_currentShortcut->label : std::string(tr("None set"));
        auto* curLbl = gCard->addChild<Label>(format(tr("Current shortcut: {keys}"), {{"keys", curLabel}}));
        curLbl->setFontSize(13.5); curLbl->setWeight(600); curLbl->setColor(uiInk().withAlpha(0.95));
        auto* conflictLbl = gCard->addChild<Label>("");
        conflictLbl->setFontSize(11.4); conflictLbl->setColor(isDarkUi() ? Color::rgb(0xff9b9b) : Color::rgb(0xb42323));
        conflictLbl->setWrap(true); conflictLbl->setVisible(false);

        auto* pSuper = gCard->addChild<PillButton>(search_core::format_shortcut_label(32, 8), PillButton::Tone::Neutral);
        auto* pAlt = gCard->addChild<PillButton>(search_core::format_shortcut_label(32, 4), PillButton::Tone::Neutral);
        auto* pCtrl = gCard->addChild<PillButton>(search_core::format_shortcut_label(32, 2), PillButton::Tone::Neutral);
        auto* pCustom = gCard->addChild<PillButton>(tr("Custom…"), PillButton::Tone::Neutral);
        auto* pRemove = gCard->addChild<PillButton>(tr("Remove"), PillButton::Tone::Danger);
        auto* capture = gCard->addChild<ShortcutCaptureView>();
        auto* capHint = gCard->addChild<Label>(tr("Press the new combination (Esc cancels)"));
        capHint->setFontSize(11.4); capHint->setColor(Color::rgb(0x6fb3ff)); capHint->setVisible(false);

        auto syncPresetHighlight = [this, pSuper, pAlt, pCtrl, pCustom] {
            const bool has = m_currentShortcut.has_value();
            const bool isSpace = has && (m_currentShortcut->keysym == 32
                                         || (m_currentShortcut->keysym == 0 && m_currentShortcut->keycode == 57));
            const bool isSuper = isSpace && m_currentShortcut->modifiers == 8;
            const bool isAlt = isSpace && m_currentShortcut->modifiers == 4;
            const bool isCtrl = isSpace && m_currentShortcut->modifiers == 2;
            const bool isCustom = has && !isSuper && !isAlt && !isCtrl;
            pSuper->setTone(isSuper ? PillButton::Tone::Primary : PillButton::Tone::Neutral);
            pAlt->setTone(isAlt ? PillButton::Tone::Primary : PillButton::Tone::Neutral);
            pCtrl->setTone(isCtrl ? PillButton::Tone::Primary : PillButton::Tone::Neutral);
            pCustom->setTone(isCustom ? PillButton::Tone::Primary : PillButton::Tone::Neutral);
        };
        syncPresetHighlight();

        auto applyPreset = [this, curLbl, conflictLbl, syncPresetHighlight](int kc, uint32_t ks, int mod, const std::string& label) {
            if (m_headless) {
                m_currentShortcut = ShortcutBinding{kc, ks, mod, label};
                curLbl->setText(format(tr("Current shortcut: {keys}"), {{"keys", label}}));
                conflictLbl->setVisible(false);
                syncPresetHighlight();
                return;
            }
            try {
                const Json reply = search_core::set_shortcut(kc, ks, mod, label);
                const std::string res = search_core::json_string(reply, "result");
                if (res == "success") {
                    m_currentShortcut = ShortcutBinding{kc, ks, mod, label};
                    curLbl->setText(format(tr("Current shortcut: {keys}"), {{"keys", label}}));
                    conflictLbl->setVisible(false);
                    syncPresetHighlight();
                    setStatus(format(tr("Shortcut changed to {keys}"), {{"keys", label}}), StatusKind::Ok);
                    m_toast.show(format(tr("Shortcut set: {keys}"), {{"keys", label}}), Toast::Short);
                } else if (res == "conflict") {
                    conflictLbl->setText(tr("Another system shortcut already uses this combination. Choose another one."));
                    conflictLbl->setVisible(true);
                    setStatus(tr("Combination already in use"), StatusKind::Error);
                } else {
                    conflictLbl->setText(search_core::json_string(reply, "error", tr("Invalid combination.")));
                    conflictLbl->setVisible(true);
                }
            } catch (const std::exception&) {
                conflictLbl->setText(tr("The shortcut could not be changed now."));
                conflictLbl->setVisible(true);
            }
        };

        pSuper->onClicked = [=] { applyPreset(57, 32, 8, search_core::format_shortcut_label(32, 8)); };
        pAlt->onClicked = [=] { applyPreset(57, 32, 4, search_core::format_shortcut_label(32, 4)); };
        pCtrl->onClicked = [=] { applyPreset(57, 32, 2, search_core::format_shortcut_label(32, 2)); };
        pCustom->onClicked = [=] {
            capHint->setVisible(true);
            capture->setWaiting(true);
        };
        capture->onCancelled = [=] { capHint->setVisible(false); };
        capture->onCaptured = [=](int kc, uint32_t ks, int mods) {
            capHint->setVisible(false);
            applyPreset(kc, ks, mods, search_core::format_shortcut_label(ks, mods));
        };
        pRemove->onClicked = [this] {
            openConfirmDialog(tr("Remove the global shortcut?"),
                              search_core::format(tr("Without a keyboard shortcut, you can still open the search from the list of applications or by running “{command}” in the terminal. To turn it on again, come back to Shortcuts and choose a new combination."),
                                                  {{"command", std::string(search_core::kPackage) + " --toggle"}}),
                              tr("Remove"), true, [this] {
                                  if (!m_headless) {
                                      try { search_core::shortcut(true); } catch (...) {}
                                  }
                                  m_currentShortcut.reset();
                                  rebuildSection();
                                  m_toast.show(tr("Shortcut removed"), Toast::Short);
                              });
        };

        auto* tipsLbl = gCard->addChild<Label>(tr("Fixed shortcuts: Ctrl+1..4 change the mode · Ctrl+Y opens the preview · Space always types."));
        tipsLbl->setFontSize(11.2); tipsLbl->setColor(uiMuted()); tipsLbl->setWrap(true);

        // Quick keys table
        auto* qCard = root->addChild<CardBox>();
        auto* qHead = makeCardHeading(qCard, tr("QUICK KEYS OF THE ACTIONS (1 TO 8 LETTERS)"));
        auto* qErr = qCard->addChild<Label>("");
        qErr->setFontSize(11.2); qErr->setColor(isDarkUi() ? Color::rgb(0xff9b9b) : Color::rgb(0xb42323)); qErr->setVisible(false);

        std::vector<ActionItem> actions = search_core::get_actions();
        for (ActionItem& action : m_actionCatalog.actions())
            actions.push_back(std::move(action));
        struct QRow { Label* name; TextField* field; PillButton* clear; };
        std::vector<QRow> qRows;
        for (const ActionItem& act : actions) {
            auto* nLbl = qCard->addChild<Label>(act.name);
            nLbl->setFontSize(12.4); nLbl->setColor(uiInk().withAlpha(0.92)); nLbl->setVerticallyCentered(true);
            const std::string curAlias = m_quickKeys.contains(act.action_id) ? m_quickKeys.at(act.action_id) : "";
            auto* f = qCard->addChild<TextField>(curAlias);
            f->setPlaceholder(tr("set…"));
            f->setFontSize(11.8);
            f->setMaximumLength(8);
            auto* clr = qCard->addChild<PillButton>(tr("Clear"), PillButton::Tone::Subtle); clr->setCompact(true);
            clr->setEnabled(!curAlias.empty());

            auto saveKey = [this, id = act.action_id, f, clr, qErr](const std::string& val) {
                try {
                    if (m_usageStore) {
                        m_usageStore->assign_key(id, val);
                        m_quickKeys = m_usageStore->quick_keys();
                    }
                    if (!m_headless)
                        search_core::send_ipc_message(search_core::ui_socket_path(), Json::object({{"op", "reload_quick_keys"}}), 0.5);
                    qErr->setVisible(false);
                    clr->setEnabled(!search_core::strip(val).empty());
                    setStatus(tr("Quick key saved"), StatusKind::Ok);
                } catch (const std::exception& err) {
                    qErr->setText(err.what());
                    qErr->setVisible(true);
                    setStatus(err.what(), StatusKind::Error);
                }
            };
            f->onAccepted = [f, saveKey] { saveKey(f->text()); };
            f->onEditingFinished = [f, saveKey] { saveKey(f->text()); };
            clr->onClicked = [f, saveKey] { f->setText(""); saveKey(""); };
            qRows.push_back({nLbl, f, clr});
        }

        root->onLayout = [=, this] {
            const double w = std::max(260.0, root->geometry().width - 12);
            double y = 4;
            gHead->setGeometry({16, 10, w - 32, 16});
            curLbl->setGeometry({16, 32, w - 32, 22});
            double bx = 16;
            double extra = 0;
            for (PillButton* b : {pSuper, pAlt, pCtrl, pCustom, pRemove}) {
                const double bw = b->sizeHint().width;
                if (bx > 16 && bx + bw > w - 16) {
                    bx = 16;
                    extra += 36;
                }
                b->setGeometry({bx, 62 + extra, bw, 30});
                bx += bw + 8;
            }
            capture->setGeometry({16, 62, w - 32, 30 + extra});
            capHint->setGeometry({16, 96 + extra, w - 32, 18});
            conflictLbl->setGeometry({16, 96 + extra, w - 32, 28});
            const double tipsExtra = extraHeight(tipsLbl, w - 32, 28);
            tipsLbl->setGeometry({16, 128 + extra, w - 32, 28 + tipsExtra});
            gCard->setGeometry({4, y, w, 166 + extra + tipsExtra});
            y += extra + tipsExtra;
            y += 178;

            const double qh = 56 + qRows.size() * 38;
            qCard->setGeometry({4, y, w, qh});
            qHead->setGeometry({16, 12, w - 32, 16});
            qErr->setGeometry({16, 30, w - 32, 18});
            double qy = 50;
            for (const QRow& row : qRows) {
                const double cw = row.clear->sizeHint().width;
                row.name->setGeometry({16, qy, std::max(80.0, w - 180 - cw), 30});
                row.field->setGeometry({w - 150 - cw, qy + 1, 124, 28});
                row.clear->setGeometry({w - 16 - cw, qy + 3, cw, 24});
                qy += 38;
            }
            root->setDesiredHeight(y + qh + 16);
        };
    }

    // ---------- Section 6: Atualizações ----------
    void buildUpdates(SettingsContentView* root)
    {
        auto* card = root->addChild<CardBox>();
        auto* icon = card->addChild<ThemeIcon>(search_core::kPackage, 48);
        auto* name = card->addChild<Label>(std::string(search_core::kProductName) + " " + search_core::kVersion);
        name->setFontSize(14.5); name->setWeight(650); name->setColor(uiInk().withAlpha(0.95));
        auto* state = card->addChild<Label>("");
        state->setFontSize(11.8); state->setColor(uiMuted()); state->setWrap(true);
        auto* act = card->addChild<PillButton>("", PillButton::Tone::Primary);
        auto* bar = card->addChild<ProgressBar>();
        bar->setIndeterminate(true);
        bar->setVisible(false);
        m_updateWidgets = {state, act, bar};

        auto* modes = root->addChild<CardBox>();
        auto* modesH = makeCardHeading(modes, tr("NEW VERSIONS"));
        struct Mode { const char* key; RadioButton* button; Label* about; };
        std::vector<Mode> rows;
        m_updateModes = std::make_unique<ButtonGroup>();
        const auto mode = [&](const char* key, const std::string& title, const std::string& about) {
            auto* button = modes->addChild<RadioButton>(title);
            button->setGroup(m_updateModes.get());
            button->setChecked(m_config.updates == key);
            auto* text = modes->addChild<Label>(about);
            text->setFontSize(11.2); text->setColor(uiMuted()); text->setWrap(true);
            rows.push_back({key, button, text});
        };
        mode("auto", tr("Install automatically"),
             tr("Downloads and installs by itself, when you are not using Search, and then shows what is new."));
        mode("download", tr("Download and ask"),
             tr("Downloads by itself, shows what is new and installs when you choose."));
        mode("off", tr("Do not look for updates"), tr("Nothing is checked. You can still check here when you want."));
        for (const Mode& row : rows) {
            row.button->onToggled = [this, key = row.key](bool on) {
                if (!on || m_config.updates == key)
                    return;
                SearchConfig next = m_config;
                next.updates = key;
                commitConfigChange(next, trNoop("updates"));
            };
        }

        auto* note = root->addChild<Label>(
            tr("Search checks once a day on GitHub, without sending anything about you. A new version is only installed "
               "with the signature of the project, and the previous one comes back if it does not open."));
        note->setFontSize(11.4); note->setColor(uiMuted()); note->setWrap(true);

        root->onLayout = [=, this] {
            const double w = std::max(260.0, root->geometry().width - 12);
            double y = 4;
            const double button = act->sizeHint().width;
            const double text = w - 80 - 16 - (act->isVisible() ? button + 16 : 0);
            icon->setGeometry({16, 16, 48, 48});
            name->setGeometry({80, 17, text, 22});
            const double lines = std::ceil(state->heightForWidth(text));
            state->setGeometry({80, 41, text, lines});
            const double height = std::max(80.0, 41 + lines + 14) + (bar->isVisible() ? 12 : 0);
            act->setGeometry({w - 16 - button, 25, button, 30});
            bar->setGeometry({80, height - 18, w - 96, 4});
            card->setGeometry({4, y, w, height});
            y += height + 12;

            modesH->setGeometry({16, 12, w - 32, 16});
            double at = 36;
            for (const Mode& row : rows) {
                row.button->setGeometry({12, at, w - 28, 24});
                const double about = std::ceil(row.about->heightForWidth(w - 61));
                row.about->setGeometry({45, at + 24, w - 61, about});
                at += 24 + about + 12;
            }
            modes->setGeometry({4, y, w, at + 2});
            y += at + 14;
            const double noteH = std::ceil(note->heightForWidth(w - 16));
            note->setGeometry({8, y, w - 8, noteH});
            root->setDesiredHeight(y + noteH + 12);
        };
        showUpdateState();
    }

    // What the update program wrote last, in words, and what can be done now.
    void showUpdateState()
    {
        const auto& [label, act, bar] = m_updateWidgets;
        if (!label)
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
        if (label->text() == text && act->isVisible() != working && m_updateAction == action)
            return;
        m_updateAction = action;
        label->setText(text);
        act->setText(action);
        act->setVisible(!working);
        bar->setVisible(working);
        act->onClicked = [this, ready] {
            const std::string folder = search_core::kProgramFolder;
            if (!m_headless)
                search_core::spawn_detached(ready ? search_core::Argv{folder + "/update-window"}
                                                  : search_core::Argv{folder + "/update", "--check"});
        };
        if (auto* content = m_scroll->contentView())
            content->requestLayout();
    }

    // ---------- Section 5: Privacidade ----------
    void buildPrivacy(SettingsContentView* root)
    {
        auto* sumCard = root->addChild<CardBox>();
        auto* sumH = makeCardHeading(sumCard, tr("HOW YOUR DATA IS HANDLED"));
        auto* sumLbl = sumCard->addChild<Label>(tr("Your folders, applications, quick keys and daily usage stay only on this computer."));
        sumLbl->setFontSize(12.6); sumLbl->setColor(uiInk().withAlpha(0.92)); sumLbl->setWrap(true);
        auto* sumDesc = sumCard->addChild<Label>(tr("Web search and the online dictionary only use the internet when you choose them."));
        sumDesc->setFontSize(11.4); sumDesc->setColor(uiMuted()); sumDesc->setWrap(true);

        auto* dataCard = root->addChild<CardBox>();
        auto* dataH = makeCardHeading(dataCard, tr("HISTORY AND CLEANUP"));

        auto* shLbl = dataCard->addChild<Label>(tr("Save the search history"));
        shLbl->setFontSize(13); shLbl->setWeight(550); shLbl->setColor(uiInk().withAlpha(0.95));
        auto* shDesc = dataCard->addChild<Label>(tr("Lets you bring back previous searches with the up arrow."));
        shDesc->setFontSize(11.2); shDesc->setColor(uiMuted());
        auto* shSw = dataCard->addChild<Switch>(); shSw->setChecked(m_config.save_search_history);
        shSw->onToggled = [this](bool on) {
            SearchConfig next = m_config; next.save_search_history = on;
            commitConfigChange(next, trNoop("search history"));
        };

        auto* clrH = dataCard->addChild<Label>(tr("Search history"));
        clrH->setFontSize(13); clrH->setWeight(550); clrH->setColor(uiInk().withAlpha(0.95));
        auto* clrHDesc = dataCard->addChild<Label>(tr("Erases all searches saved on this computer."));
        clrHDesc->setFontSize(11.2); clrHDesc->setColor(uiMuted());
        auto* clrHBtn = dataCard->addChild<PillButton>(tr("Clear Searches…"), PillButton::Tone::Danger);
        clrHBtn->onClicked = [this] {
            openConfirmDialog(tr("Clear the search history?"),
                              tr("The saved searches will be erased now. This cannot be undone."),
                              tr("Clear Now"), true, [this] {
                                  if (m_usageStore) m_usageStore->clear_search_history();
                                  if (!m_headless)
                                      search_core::send_ipc_message(search_core::ui_socket_path(),
                                                                  Json::object({{"op", "clear_search_history"}}), 0.6);
                                  setStatus(tr("Search history erased"), StatusKind::Ok);
                                  m_toast.show(tr("Search history cleared"), Toast::Short);
                              });
        };

        auto* clrF = dataCard->addChild<Label>(tr("Suggestions by usage"));
        clrF->setFontSize(13); clrF->setWeight(550); clrF->setColor(uiInk().withAlpha(0.95));
        auto* clrFDesc = dataCard->addChild<Label>(tr("Resets the learned order of the items you open most."));
        clrFDesc->setFontSize(11.2); clrFDesc->setColor(uiMuted());
        auto* clrFBtn = dataCard->addChild<PillButton>(tr("Reset Suggestions…"), PillButton::Tone::Danger);
        clrFBtn->onClicked = [this] {
            openConfirmDialog(tr("Reset suggestions by usage?"),
                              tr("This resets the learned order of the items you open most. Your files and quick keys are kept."),
                              tr("Reset Now"), true, [this] {
                                  if (m_usageStore) m_usageStore->clear_frecency();
                                  if (!m_headless)
                                      search_core::send_ipc_message(search_core::ui_socket_path(),
                                                                  Json::object({{"op", "clear_frecency"}}), 0.6);
                                  setStatus(tr("Suggestions by usage reset"), StatusKind::Ok);
                                  m_toast.show(tr("Suggestions reset"), Toast::Short);
                              });
        };

        auto* clrC = dataCard->addChild<Label>(tr("Clipboard history"));
        clrC->setFontSize(13); clrC->setWeight(550); clrC->setColor(uiInk().withAlpha(0.95));
        auto* clrCDesc = dataCard->addChild<Label>(tr("Removes all copied items kept on this computer."));
        clrCDesc->setFontSize(11.2); clrCDesc->setColor(uiMuted());
        auto* clrCBtn = dataCard->addChild<PillButton>(tr("Clear Items…"), PillButton::Tone::Danger);
        clrCBtn->onClicked = [this] {
            openConfirmDialog(tr("Clear the clipboard history?"),
                              tr("All saved copied items will be erased. This cannot be undone."),
                              tr("Clear Now"), true, [this] {
                                  if (!m_headless) {
                                      search_core::ClipboardStore store(m_config);
                                      store.clear();
                                      search_core::send_ipc_message(search_core::ui_socket_path(),
                                                                  Json::object({{"op", "clear_clipboard"}}), 1.0);
                                  }
                                  setStatus(tr("Clipboard history cleared"), StatusKind::Ok);
                                  m_toast.show(tr("Copied items erased"), Toast::Short);
                              });
        };

        auto* vacLbl = dataCard->addChild<Label>(tr("Search storage"));
        vacLbl->setFontSize(13); vacLbl->setWeight(550); vacLbl->setColor(uiInk().withAlpha(0.95));
        auto* vacDesc = dataCard->addChild<Label>(tr("Recovers free space after folders are removed or changed."));
        vacDesc->setFontSize(11.2); vacDesc->setColor(uiMuted());
        m_vacuumBtn = dataCard->addChild<PillButton>(tr("Optimize"), PillButton::Tone::Subtle);
        m_vacuumBtn->onClicked = [this] {
            if (m_headless) return;
            const auto reply = search_core::send_ipc_message(search_core::daemon_socket_path(),
                                                           Json::object({{"cmd", "vacuum"}}), 10.0);
            if (reply && search_core::json_truthy((*reply)["ok"])) {
                if (reply->contains("stats")) m_indexStats = (*reply)["stats"];
                updateIndexWidgets();
                setStatus(tr("Storage optimized"), StatusKind::Ok);
                m_toast.show(tr("Storage optimized"), Toast::Short);
            } else {
                const std::string err = reply ? vacuumError(search_core::json_string(*reply, "error"))
                                              : std::string(tr("The search service did not respond."));
                setStatus(err, StatusKind::Warning);
            }
        };

        updateIndexWidgets();

        root->onLayout = [=, this] {
            const double w = std::max(260.0, root->geometry().width - 12);
            double y = 4;
            sumH->setGeometry({16, 10, w - 32, 16});
            const double sumExtra = extraHeight(sumLbl, w - 32, 22);
            const double sumDescExtra = extraHeight(sumDesc, w - 32, 30);
            sumLbl->setGeometry({16, 32, w - 32, 22 + sumExtra});
            sumDesc->setGeometry({16, 56 + sumExtra, w - 32, 26 + sumDescExtra});
            sumCard->setGeometry({4, y, w, 92 + sumExtra + sumDescExtra});
            y += 104 + sumExtra + sumDescExtra;

            dataH->setGeometry({16, 10, w - 32, 16});
            shLbl->setGeometry({16, 34, w - 90, 20}); placeDescription(shDesc, {16, 54, w - 90, 18});
            shSw->setGeometry({w - 58, 40, 42, 26});

            const auto placeBtnRow = [&](double ry, Label* t, Label* d, PillButton* b) {
                const double bw = b->sizeHint().width;
                t->setGeometry({16, ry, w - 48 - bw, 20});
                const double room = placeDescription(d, {16, ry + 20, w - 48 - bw, 18});
                b->setGeometry({w - 16 - bw, ry + 6, bw, 30});
                return room;
            };
            placeBtnRow(88, clrH, clrHDesc, clrHBtn);
            placeBtnRow(142, clrF, clrFDesc, clrFBtn);
            placeBtnRow(196, clrC, clrCDesc, clrCBtn);
            const double vacRoom = placeBtnRow(250, vacLbl, vacDesc, m_vacuumBtn);
            dataCard->setGeometry({4, y, w, 306 + vacRoom});
            root->setDesiredHeight(y + 322 + vacRoom);
        };
    }

    Window& m_window;
    Theme m_systemTheme;
    bool m_applyingTheme = false;
    base::Subscription m_themeWatch;
    bool m_headless = false;
    bool m_corruptOnOpen = false;
    bool m_pendingReindex = false;
    int m_section = 0;
    StatusKind m_statusKind = StatusKind::Ok;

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
    Label* m_secTitle = nullptr;
    Label* m_secSub = nullptr;
    PillButton* m_restoreSectionBtn = nullptr;
    ScrollView* m_scroll = nullptr;
    Label* m_statusLabel = nullptr;
    PillButton* m_undoBtn = nullptr;
    PillButton* m_restoreAllBtn = nullptr;

    // Live-updated index widgets
    Label* m_idxTitleLbl = nullptr;
    Label* m_idxMetaLbl = nullptr;
    ProgressBar* m_idxBar = nullptr;
    PillButton* m_reindexBtn = nullptr;
    PillButton* m_vacuumBtn = nullptr;

    search_core::ActionCatalog m_actionCatalog;
    base::Timer m_pollTimer;
    base::Timer m_actionTimer;
    base::Timer m_updateTimer; // follows the update program while its section is open
    struct UpdateWidgets {
        Label* state = nullptr;
        PillButton* act = nullptr;
        ProgressBar* bar = nullptr;
    };
    UpdateWidgets m_updateWidgets;
    std::unique_ptr<ButtonGroup> m_updateModes;
    std::string m_updateAction;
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
        for (size_t i = 0; i < kSections.size(); ++i) {
            const SectionInfo& info = kSections[i];
            if (!sectionExists(i))
                continue;
            root->selectSectionByKey(info.key);
            window.show();
            auto frame = window.grab(100000000);
            for (const Theme& theme : renderThemes) {
                Theme::setCurrent(theme);
                frame = window.grab(100000000);
            }
            frame.savePng(renderDir + "/" + info.key + ".png");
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
