// What the window of permission shows and does. It says which file it is and,
// when the user agrees, gives the permission and opens it. Nothing happens to
// the file before that.
#pragma once

#include "core/actions.h"
#include "core/appimage_launch.h"
#include "core/config.h"
#include "core/file_meta.h"
#include "core/i18n.h"
#include "core/text.h"
#include "glass.h"
#include "icon_file.h"
#include "permission_liquid.h"
#include "transition.h"

#include <base/timer.h>
#include <ui/dialog_window.h>
#include <ui/icon.h>
#include <ui/keys.h>
#include <ui/label.h>
#include <ui/painter.h>
#include <ui/theme.h>
#include <ui/view.h>
#include <ui/window.h>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace permission {

using namespace cutefish;
using namespace cutefish::ui;
using namespace std::chrono_literals;
using search_core::AppImageRequest;
using search_core::format;
using search_core::Json;
using search_core::tr;
using search_core::trNoop;

inline constexpr double kWidth = 460.0;
inline constexpr double kMargin = 28.0;
inline constexpr double kIcon = 84.0;
// The corner in the Elegant style. In the Modern one, it is that of the system.
inline constexpr double kElegantCorner = 36.0;
// Enter opened this window: the same key, held or pressed twice, is not an
// answer. Neither is a click that was meant for what was here before.
inline constexpr auto kTimeToRead = 700ms;

inline Color ink(double alpha)
{
    return (Theme::current().darkMode ? Color::rgb(0xffffff) : Color::rgb(0x16181d)).withAlpha(alpha);
}

// The name comes from inside the file. Without control characters and without
// marks that turn the text around, it can only be read in one way.
inline std::string plain(const std::string& text)
{
    std::u32string kept;
    for (const char32_t c : search_core::to_utf32(search_core::utf8_sanitize(text, true))) {
        if (c >= 0x20 && !(c >= 0x7f && c < 0xa0) && c != 0x200e && c != 0x200f && !(c >= 0x202a && c <= 0x202e)
            && !(c >= 0x2066 && c <= 0x2069))
            kept += c;
    }
    return search_core::cp_slice(search_core::to_utf8(kept), 0, 120);
}

// The mark that calls for attention, on the corner of the icon.
class MarkView : public View {
public:
    double grown = 0.0;
    bool error = false;

protected:
    void paint(Painter& p) override
    {
        // Before it grows, it is drawn too faint to be seen, so that the GPU
        // has its programs ready and no frame of the opening waits for them.
        const bool hidden = 30.0 * grown < 1.0;
        const double size = hidden ? 30.0 : 30.0 * grown;
        p.save();
        p.multiplyOpacity(hidden ? 0.003 : 1.0);
        const PointF center{geometry().width / 2, geometry().height / 2};
        p.fillEllipse({center.x - size / 2 - 2.5, center.y - size / 2 - 2.5, size + 5, size + 5},
                      Theme::current().darkMode ? Color::rgb(0x202227) : Color::rgb(0xf6f8fc));
        p.fillEllipse({center.x - size / 2, center.y - size / 2, size, size},
                      error ? Color::rgb(0xe04f4f) : Color::rgb(0xf08c00));
        const double s = size / 30.0;
        p.fillRoundedRect({center.x - 1.7 * s, center.y - 8.5 * s, 3.4 * s, 10.5 * s}, 1.7 * s, Color::rgb(0xffffff));
        p.fillEllipse({center.x - 2.0 * s, center.y + 4.4 * s, 4.0 * s, 4.0 * s}, Color::rgb(0xffffff));
        p.restore();
    }
};

class PermissionView : public View {
public:
    PermissionView(Window& window, AppImageRequest request, search_core::AppImageLauncher& launcher, bool still = false)
        : m_window(window)
        , m_request(std::move(request))
        , m_launcher(launcher)
        , m_frames(&window)
    {
        const std::string name = plain(m_request.name);
        const bool asks = m_request.question != "choose";
        const bool changed = m_request.question == "changed";

        m_icon = addChild<ThemeIcon>("", kIcon);
        showIcon(*m_icon, m_request.icon, "application-x-executable");
        m_mark = addChild<MarkView>();
        m_mark->setVisible(asks);

        m_title = text(format(changed ? tr("{name} changed. Allow it again?")
                                      : asks ? tr("Allow {name} to open?") : tr("Open {name}?"),
                              {{"name", name}}),
                       19, 650, 0.96);
        m_title->setTextAlignment(Label::TextAlignment::Center);
        m_body = text(changed ? tr("This is not the same file that you allowed. That is expected after you update it. "
                                   "If you did not, do not open it.")
                          : asks ? tr("Once open, this program can use your files, like any other application. "
                                      "Allow it only if you trust where it came from.")
                                 : tr("You chose to be asked every time. You can change this in Search Preferences."),
                      13, 400, 0.72);
        m_body->setTextAlignment(Label::TextAlignment::Center);

        const auto row = [&](const char* label, const std::string& value) {
            m_rows.push_back({text(tr(label), 12, 400, 0.56), text(value, 12.5, 500, 0.92)});
            m_rows.back().second->setWrap(false);
        };
        row(trNoop("File"), plain(search_core::path_name(m_request.path)));
        row(trNoop("Folder"), plain(search_core::compact_folder_label(m_request.path)));
        if (asks)
            row(trNoop("Downloaded from"), m_request.site.empty() ? tr("Not recorded") : m_request.site);

        if (asks) {
            m_note = text(tr("Search gives this file permission to run, only for you, and asks again if it changes."),
                          11.8, 400, 0.56);
            m_note->setTextAlignment(Label::TextAlignment::Center);
        }

        m_open = addChild<DialogButton>(asks ? tr("Allow and Open") : tr("Open"), true);
        m_folder = addChild<DialogButton>(tr("Show in Folder"));
        m_cancel = addChild<DialogButton>(asks ? tr("Do Not Open") : tr("Cancel"));
        m_open->onClicked = [this] { open(); };
        m_folder->onClicked = [this] { showFolder(); };
        m_cancel->onClicked = [this] { onDone(); };

        m_pop.x = still ? 1.0 : 0.0;
        m_mark->grown = m_pop.x;
        m_pop.aim(1.0, {16, .55});
        m_frames.advance = [this](double dt) {
            if (m_failed)
                return false;
            if (m_liquid)
                m_liquid->panel = panelColor();
            if (onShown && shown())
                std::exchange(onShown, nullptr)();
            const bool liquid = m_liquid && m_liquid->advance(dt, m_frames.now());
            if (!m_open->isEnabled())
                return liquid;
            const bool moving = m_pop.step(dt, .002) | m_ready.step(dt, .002);
            m_open->setOpacity(m_ready.x);
            if (m_mark->grown != m_pop.x) {
                m_mark->grown = m_pop.x;
                m_mark->requestPaint();
            }
            return liquid || moving;
        };
        if (!still) {
            m_liquid = addChild<LiquidView>(m_window, *m_open);
            m_open->setEnabled(false);
            setTracksHover(true);
            m_frames.start();
            m_reading.setSingleShot(true);
            m_reading.onTimeout = [this] {
                m_open->setEnabled(true);
                m_open->setOpacity(m_ready.x); // from the look of a disabled one
                m_ready.aim(1.0, {32, 1.0});
                m_frames.start();
            };
            m_reading.start(kTimeToRead);
        }
    }

    // The window is on the screen, with its first frame.
    std::function<void()> onShown;
    // The window has nothing else to say. It goes after the event is over.
    std::function<void()> onDone;

    const DialogButton& openButton() const { return *m_open; }
    const DialogButton& folderButton() const { return *m_folder; }
    const DialogButton& cancelButton() const { return *m_cancel; }
    bool failed() const { return m_failed; }

    // Without one, the corner is that of the windows of the system.
    void setCornerRadius(double radius)
    {
        m_radius = radius;
        layout();
        requestPaint();
    }

    void setLight(const Light& light)
    {
        if (!m_liquid || m_failed)
            return;
        m_liquid->setLight(light);
        m_frames.start();
    }

    double heightForWidth(double) const override { return place(false); }
    bool acceptsFocus() const override { return true; }
    bool acceptsPointer() const override { return true; }

    void fail(const std::string& reason)
    {
        m_failed = true;
        m_frames.stop();
        m_reading.stop();
        if (m_liquid)
            m_liquid->cancel();
        m_mark->grown = 1.0;
        m_mark->error = true;
        m_mark->setVisible(true);
        m_title->setText(format(tr("{name} could not be opened"), {{"name", plain(m_request.name)}}));
        m_body->setText(reason);
        if (m_note)
            m_note->setVisible(false);
        m_open->setVisible(false);
        m_cancel->setText(tr("Close"));
        setFocus(); // the button that had it is gone
        resizeToContent();
        requestPaint();
    }

    void resizeToContent()
    {
        m_window.resize({kWidth, std::ceil(place(false))});
        layout();
    }

protected:
    void layout() override
    {
        place(true);
        if (m_liquid && !m_failed) {
            m_liquid->setGeometry(localRect());
            m_liquid->panel = panelColor();
            m_liquid->radius = cornerRadius();
            m_liquid->update();
        }
        const RectF all = localRect();
        m_window.setBackgroundBlur(all, cornerRadius());
        // The compositor rounds a window by itself with the corner of the
        // system. Another one needs its outline, for the edge and the shadow.
        if (m_radius)
            m_window.setBodyShape(elegant::roundedRectPath(all, *m_radius, Theme::current().continuousCorners));
    }

    // Asked here and not to the button, because the liquid is over it.
    void hoverChanged() override { follow(); }
    void hoverMove(const PointerEvent&) override { follow(); }

    bool keyPress(const KeyEvent& e) override
    {
        if (e.key == key::Escape) {
            onDone();
            return true;
        }
        if ((e.key == key::Return || e.key == key::KeypadEnter) && !e.repeat) {
            if (m_failed)
                onDone();
            else if (m_open->isEnabled())
                open();
            return true;
        }
        return e.key == key::Return || e.key == key::KeypadEnter;
    }

    void pointerPress(const PointerEvent& e) override
    {
        if (e.button == MouseButton::Left)
            m_window.startMove();
    }

    void paint(Painter& p) override
    {
        const Theme& theme = Theme::current();
        const RectF all{0, 0, geometry().width, geometry().height};
        const Corners corners = theme.continuousCorners ? Corners::Continuous : Corners::Circular;
        p.save();
        p.clipRoundedRect(all, cornerRadius(), corners);
        p.fillRect(all, panelColor());
        p.restore();
        p.fillRoundedRect(m_card, 14.0, ink(theme.darkMode ? 0.075 : 0.05));
        for (size_t i = 1; i < m_rows.size(); ++i)
            p.drawHorizontalLine(m_card.x + 14, m_card.y + 34.0 * double(i), m_card.width - 28, ink(0.08));
    }

private:
    // Not every compositor tells when a frame was presented. Without that, some
    // time after it was sent is enough.
    bool shown() const
    {
        const auto frames = m_window.frameStatistics();
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        return frames.firstPresentedNs > 0
            || (frames.firstSwapNs > 0 && now > std::chrono::nanoseconds(frames.firstSwapNs) + std::chrono::milliseconds(100));
    }

    double cornerRadius() const { return m_radius.value_or(Theme::current().windowRadius); }

    void follow()
    {
        if (m_liquid && !m_failed && m_liquid->follows())
            m_frames.start();
    }

    // The text has to be read over anything: more solid than the search.
    Color panelColor() const
    {
        const Theme& theme = Theme::current();
        if (!m_window.backgroundGlassAvailable())
            return theme.background;
        return theme.darkMode ? Color::rgb(0x17181c).withAlpha(0.66) : Color::rgb(0xf8faff).withAlpha(0.74);
    }

    Label* text(const std::string& value, double size, int weight, double alpha)
    {
        auto* label = addChild<Label>(value);
        label->setFontSize(size);
        label->setWeight(weight);
        label->setWrap(true);
        label->setColor(ColorRecipe([alpha](const ColorProvider&) { return ink(alpha); }));
        return label;
    }

    // The places from top to bottom. Returns the height of everything.
    double place(bool apply) const
    {
        const double inner = kWidth - 2 * kMargin;
        double y = 30.0;
        const auto put = [&](View* view, const RectF& rect) {
            if (apply && view)
                view->setGeometry(rect);
        };
        put(m_icon, {(kWidth - kIcon) / 2, y, kIcon, kIcon});
        put(m_mark, {(kWidth + kIcon) / 2 - 26, y + kIcon - 28, 42, 42});
        y += kIcon + 18.0;
        const double title = std::ceil(m_title->heightForWidth(inner));
        put(m_title, {kMargin, y, inner, title});
        y += title + 8.0;
        const double body = std::ceil(m_body->heightForWidth(inner));
        put(m_body, {kMargin, y, inner, body});
        y += body + 18.0;

        double labels = 0.0;
        for (const auto& [label, value] : m_rows)
            labels = std::max(labels, label->sizeHint().width);
        const RectF card{kMargin, y, inner, 34.0 * double(m_rows.size())};
        if (apply)
            m_card = card;
        for (size_t i = 0; i < m_rows.size(); ++i) {
            const double line = card.y + 34.0 * double(i) + 8.0;
            put(m_rows[i].first, {card.x + 14, line, labels + 2, 18});
            put(m_rows[i].second, {card.x + 14 + labels + 16, line, inner - labels - 44, 18});
        }
        y += card.height + 14.0;
        if (m_note && !m_failed) {
            const double note = std::ceil(m_note->heightForWidth(inner));
            put(m_note, {kMargin, y, inner, note});
            y += note + 18.0;
        } else {
            y += 6.0;
        }

        const double height = std::max(32.0, m_open->sizeHint().height);
        const double wide = (inner - 10.0) / 2.0;
        if (!m_failed) {
            put(m_open, {kMargin, y, inner, height});
            y += height + 10.0;
        }
        put(m_folder, {kMargin, y, wide, height});
        put(m_cancel, {kMargin + wide + 10.0, y, wide, height});
        return y + height + 24.0;
    }

    void open()
    {
        if (m_answered)
            return;
        m_answered = true;
        try {
            search_core::UsageStateStore store;
            const auto [ok, detail] = search_core::open_appimage(m_request, store, m_launcher);
            if (ok)
                onDone();
            else
                fail(detail);
        } catch (const std::exception&) {
            fail(tr("The permission could not be saved. Check the free disk space and try again."));
        }
    }

    void showFolder()
    {
        search_core::spawn_detached({"xdg-open", search_core::path_parent(m_request.path)});
        onDone();
    }

    Window& m_window;
    AppImageRequest m_request;
    search_core::AppImageLauncher& m_launcher;
    motion::FrameLoop m_frames;
    motion::Spring m_pop;
    motion::Spring m_ready{0.5}; // opacity of the main button once it answers
    base::Timer m_reading;
    std::optional<double> m_radius;
    bool m_answered = false;
    bool m_failed = false;
    ThemeIcon* m_icon = nullptr;
    MarkView* m_mark = nullptr;
    Label* m_title = nullptr;
    Label* m_body = nullptr;
    Label* m_note = nullptr;
    std::vector<std::pair<Label*, Label*>> m_rows;
    DialogButton* m_open = nullptr;
    LiquidView* m_liquid = nullptr;
    DialogButton* m_folder = nullptr;
    DialogButton* m_cancel = nullptr;
    mutable RectF m_card;
};

} // namespace permission
