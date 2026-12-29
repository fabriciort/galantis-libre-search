// What the window of the news shows: the changes of a version, one page at a
// time, with their pictures, and the button that installs it.
#pragma once

#include "core/actions.h"
#include "core/i18n.h"
#include "core/release.h"
#include "core/update.h"
#include "identity.h"
#include "transition.h"

#include <base/timer.h>
#include <ui/animated_image.h>
#include <ui/dialog_window.h>
#include <ui/icon.h>
#include <ui/keys.h>
#include <ui/label.h>
#include <ui/painter.h>
#include <ui/progress_bar.h>
#include <ui/theme.h>
#include <ui/view.h>
#include <ui/window.h>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace news {

using namespace cutefish;
using namespace cutefish::ui;
using namespace std::chrono_literals;
using search_core::format;
using search_core::Release;
using search_core::tr;
using search_core::UpdateNote;
using search_core::UpdateState;

inline constexpr double kWidth = 640.0;
inline constexpr double kMargin = 24.0;
inline constexpr double kInner = kWidth - 2 * kMargin;
inline constexpr double kPicture = kInner * 9.0 / 16.0;
inline constexpr size_t kNotesInList = 5;

inline Color ink(double alpha)
{
    return (Theme::current().darkMode ? Color::rgb(0xffffff) : Color::rgb(0x16181d)).withAlpha(alpha);
}

inline Label* addText(View& parent, const std::string& value, double size, int weight, double alpha)
{
    auto* label = parent.addChild<Label>(value);
    label->setFontSize(size);
    label->setWeight(weight);
    label->setWrap(true);
    label->setColor(ColorRecipe([alpha](const ColorProvider&) { return ink(alpha); }));
    return label;
}

// "New", "Improved" or "Fixed", each with its color.
class KindView : public View {
public:
    explicit KindView(const std::string& kind)
        : m_color(kind == "new" ? Color::rgb(0x2f7cf6) : kind == "better" ? Color::rgb(0x1f9d61) : Color::rgb(0xd9730d))
    {
        m_text = addChild<Label>(kind == "new" ? tr("New") : kind == "better" ? tr("Improved") : tr("Fixed"));
        m_text->setFontSize(11);
        m_text->setWeight(650);
        m_text->setColor(Color::rgb(0xffffff));
        m_text->setTextAlignment(Label::TextAlignment::Center);
        m_text->setVerticallyCentered(true);
    }
    SizeF sizeHint() const override { return {std::ceil(m_text->sizeHint().width) + 18, 20}; }

protected:
    void layout() override { m_text->setGeometry({0, 0, geometry().width, geometry().height}); }
    void paint(Painter& p) override
    {
        p.fillRoundedRect({0, 0, geometry().width, geometry().height}, geometry().height / 2, m_color);
    }

private:
    Color m_color;
    Label* m_text = nullptr;
};

class Page : public View {
public:
    virtual void setCurrent(bool) {}
    virtual bool isLoaded() const { return true; }
};

// One change with its picture, still or moving.
class PicturePage : public Page {
public:
    PicturePage(Window& window, const UpdateNote& note, const std::string& path)
        : m_image(&window)
    {
        m_kind = addChild<KindView>(note.kind);
        m_title = addText(*this, note.title, 16, 650, 0.96);
        m_text = addText(*this, note.text, 13, 400, 0.74);
        m_image.onLoaded = [this](bool) {
            m_done = true;
            m_image.setPlaying(m_current);
            requestPaint();
        };
        m_image.onFrameChanged = [this] { requestPaint(); };
        m_image.setPlaying(false);
        m_image.load(path);
    }
    void setCurrent(bool current) override
    {
        if (current == m_current)
            return;
        m_current = current;
        if (current && m_image.isLoaded())
            m_image.jumpToFrame(0); // it is told from the start
        m_image.setPlaying(current);
    }
    bool isLoaded() const override { return m_done; }
    double heightForWidth(double width) const override
    {
        return kPicture + 18 + std::max(20.0, std::ceil(m_title->heightForWidth(titleWidth(width)))) + 6
            + std::ceil(m_text->heightForWidth(width));
    }

protected:
    void layout() override
    {
        const double width = geometry().width;
        const SizeF kind = m_kind->sizeHint();
        const double title = std::max(20.0, std::ceil(m_title->heightForWidth(titleWidth(width))));
        double y = kPicture + 18;
        m_kind->setGeometry({0, y + 1, kind.width, kind.height});
        m_title->setGeometry({kind.width + 10, y, titleWidth(width), title});
        y += title + 6;
        m_text->setGeometry({0, y, width, std::ceil(m_text->heightForWidth(width))});
    }
    void paint(Painter& p) override
    {
        const RectF frame{0, 0, geometry().width, kPicture};
        const Corners corners = Theme::current().continuousCorners ? Corners::Continuous : Corners::Circular;
        p.save();
        p.clipRoundedRect(frame, 14, corners);
        p.fillRect(frame, ink(0.06));
        const auto size = m_image.size();
        if (m_image.isLoaded() && size.width() > 0 && size.height() > 0) {
            // All of the picture, on the same color as the frame.
            const double scale = std::min(frame.width / size.width(), frame.height / size.height());
            const double w = size.width() * scale;
            const double h = size.height() * scale;
            m_image.draw(p, {(frame.width - w) / 2, (frame.height - h) / 2, w, h});
        }
        p.restore();
        p.strokeRoundedRect({0.5, 0.5, frame.width - 1, frame.height - 1}, 13.5, ink(0.10));
    }

private:
    double titleWidth(double width) const { return width - m_kind->sizeHint().width - 10; }

    AnimatedImage m_image;
    KindView* m_kind = nullptr;
    Label* m_title = nullptr;
    Label* m_text = nullptr;
    bool m_current = false;
    bool m_done = false;
};

// The changes that need no picture.
class ListPage : public Page {
public:
    ListPage(const std::vector<UpdateNote>& notes, bool only)
    {
        m_heading = addText(*this, only ? tr("In this version") : tr("Also in this version"), 16, 650, 0.96);
        for (const UpdateNote& note : notes)
            m_rows.push_back({addChild<KindView>(note.kind), addText(*this, note.title, 13.5, 600, 0.94),
                              addText(*this, note.text, 12.5, 400, 0.70)});
    }
    double heightForWidth(double width) const override { return place(width, false); }

protected:
    void layout() override { place(geometry().width, true); }
    void paint(Painter& p) override
    {
        for (const RectF& card : m_cards)
            p.fillRoundedRect(card, 12, ink(Theme::current().darkMode ? 0.075 : 0.05));
    }

private:
    struct Row {
        KindView* kind;
        Label* title;
        Label* text;
    };
    double place(double width, bool apply) const
    {
        double kinds = 0;
        for (const Row& row : m_rows)
            kinds = std::max(kinds, row.kind->sizeHint().width);
        const double left = 14 + kinds + 14;
        const double wide = width - left - 14;
        if (apply) {
            m_cards.clear();
            m_heading->setGeometry({2, 0, width - 4, 22});
        }
        double y = 34;
        for (const Row& row : m_rows) {
            const double title = std::ceil(row.title->heightForWidth(wide));
            const double text = std::ceil(row.text->heightForWidth(wide));
            if (apply) {
                const SizeF kind = row.kind->sizeHint();
                m_cards.push_back({0, y, width, title + text + 26});
                row.kind->setGeometry({14, y + 11, kind.width, kind.height});
                row.title->setGeometry({left, y + 11, wide, title});
                row.text->setGeometry({left, y + 14 + title, wide, text});
            }
            y += title + text + 34;
        }
        return y - 8;
    }

    Label* m_heading = nullptr;
    std::vector<Row> m_rows;
    mutable std::vector<RectF> m_cards;
};

// One dot per page. The one in front is longer, and grows with the movement.
class DotsView : public View {
public:
    std::function<void(int)> onPicked;
    int count = 0;
    double at = 0;

    SizeF sizeHint() const override { return {count * 14.0 + 16, 24}; }
    bool acceptsPointer() const override { return count > 1; }

protected:
    void pointerPress(const PointerEvent& e) override
    {
        if (e.button == MouseButton::Left && onPicked)
            onPicked(std::clamp(static_cast<int>((e.position.x - 4) / 14.0), 0, count - 1));
    }
    void paint(Painter& p) override
    {
        if (count < 2)
            return;
        double x = 4;
        for (int i = 0; i < count; ++i) {
            const double near = std::clamp(1.0 - std::abs(at - i), 0.0, 1.0);
            const double width = 6 + 12 * near;
            p.fillRoundedRect({x, geometry().height / 2 - 3, width, 6}, 3, ink(0.24 + 0.62 * near));
            x += width + 8;
        }
    }
};

class LinkView : public View {
public:
    explicit LinkView(const std::string& text)
    {
        m_text = addChild<Label>(text);
        m_text->setFontSize(12);
        m_text->setWeight(550);
        m_text->setColor(ColorRecipe([](const ColorProvider&) { return Theme::current().darkMode ? Color::rgb(0x7db4ff) : accent::blue; }));
    }
    std::function<void()> onClicked;
    SizeF sizeHint() const override { return {std::ceil(m_text->sizeHint().width) + 2, 18}; }
    bool acceptsPointer() const override { return true; }

protected:
    void layout() override { m_text->setGeometry({0, 0, geometry().width, geometry().height}); }
    void pointerPress(const PointerEvent& e) override
    {
        if (e.button == MouseButton::Left && onClicked)
            onClicked();
    }

private:
    Label* m_text = nullptr;
};

class UpdateView : public View {
public:
    // `still`: for a picture of the window, without movement.
    UpdateView(Window& window, const Release& release, const UpdateState& state, bool still)
        : m_window(window)
        , m_version(release.version)
        , m_still(still)
        , m_frames(&window)
    {
        const auto& notes = release.news_in(search_core::ui_language());
        const std::string folder = search_core::update_folder(release.version).string() + "/";
        m_icon = addChild<ThemeIcon>(search_core::kPackage, 46);
        m_title = addText(*this, "", 18, 650, 0.96);
        m_subtitle = addText(*this, notes.title, 13, 400, 0.70);
        m_subtitle->setWrap(false);

        m_stage = addChild<View>();
        m_stage->setClipsChildren(true);
        std::vector<UpdateNote> plain;
        for (const UpdateNote& note : notes.notes) {
            if (note.picture.empty())
                plain.push_back(note);
            else
                m_pages.push_back(m_stage->addChild<PicturePage>(window, note, folder + note.picture));
        }
        const bool only = m_pages.empty();
        for (size_t i = 0; i < plain.size(); i += kNotesInList) {
            const std::vector<UpdateNote> some(plain.begin() + static_cast<long>(i),
                                               plain.begin() + static_cast<long>(std::min(i + kNotesInList, plain.size())));
            m_pages.push_back(m_stage->addChild<ListPage>(some, only));
        }

        m_dots = addChild<DotsView>();
        m_dots->count = static_cast<int>(m_pages.size());
        m_dots->onPicked = [this](int page) { show(page); };
        m_link = addChild<LinkView>(tr("See all changes"));
        m_link->onClicked = [this] {
            search_core::spawn_detached({"xdg-open", std::string(search_core::kReleases) + "/tag/v" + m_version});
        };

        m_note = addText(*this, "", 12, 400, 0.62);
        m_bar = addChild<ProgressBar>();
        m_next = addChild<DialogButton>("", true);
        m_later = addChild<DialogButton>(tr("Later"));
        m_skip = addChild<DialogButton>(tr("Skip This Version"));
        m_next->onClicked = [this] { m_mode == Mode::Installed ? onDone() : install(); };
        m_later->onClicked = [this] { onDone(); };
        m_skip->onClicked = [this] {
            UpdateState now = UpdateState::load();
            now.skipped = m_version;
            now.save();
            onDone();
        };

        m_frames.advance = [this](double dt) {
            const bool moving = m_at.step(dt, .001);
            slide();
            return moving;
        };
        m_polling.onTimeout = [this] { follow(UpdateState::load()); };
        follow(state);
        show(0);
    }

    std::function<void()> onDone;

    int pages() const { return static_cast<int>(m_pages.size()); }
    int page() const { return m_page; }
    const DialogButton& nextButton() const { return *m_next; }
    const DialogButton& laterButton() const { return *m_later; }
    const DialogButton& skipButton() const { return *m_skip; }
    bool isLoaded() const { return std::ranges::all_of(m_pages, [](const Page* page) { return page->isLoaded(); }); }

    void show(int page)
    {
        m_page = std::clamp(page, 0, std::max(0, pages() - 1));
        for (int i = 0; i < pages(); ++i)
            m_pages[static_cast<size_t>(i)]->setCurrent(i == m_page);
        m_at.aim(m_page, {20, .86});
        if (m_still) {
            m_at.x = m_page;
            slide();
        } else {
            m_frames.start();
        }
    }

    // Shows how far the update went.
    void follow(const UpdateState& state)
    {
        Mode mode = Mode::Offer;
        std::string note = tr("Search closes for a moment. Your preferences, shortcuts and history stay the same.");
        const bool ours = state.version == m_version;
        if (ours && state.phase == "installed") {
            mode = Mode::Installed;
            note.clear();
        } else if (ours && state.phase == "installing") {
            mode = Mode::Installing;
        } else if (ours && !state.error.empty() && (m_started || state.phase == "failed")) {
            mode = Mode::Failed;
            note = search_core::update_error(state.error);
        } else if (m_started) {
            // The program has not begun yet. It waits for a check that is
            // running, but not forever.
            mode = std::chrono::steady_clock::now() - m_since < 3min ? Mode::Installing : Mode::Failed;
            if (mode == Mode::Failed)
                note = search_core::update_error("install");
        }
        if (mode == Mode::Installing)
            note = tr("Installing… This takes less than a minute.");
        else
            m_polling.stop();
        if (mode != Mode::Installing)
            m_started = false;
        m_mode = mode;
        m_title->setText(format(mode == Mode::Installed ? tr("{product} was updated to {version}")
                                : mode == Mode::Installing ? tr("Updating {product} to {version}")
                                                           : tr("{product} {version} is ready"),
                                {{"product", search_core::kProductName}, {"version", m_version}}));
        m_note->setText(note);
        m_next->setText(mode == Mode::Installed ? tr("Done") : mode == Mode::Failed ? tr("Try Again") : tr("Update Now"));
        const bool waiting = mode == Mode::Installing;
        m_next->setVisible(!waiting && !(mode == Mode::Failed && state.phase == "failed"));
        m_later->setVisible(mode == Mode::Offer || mode == Mode::Failed);
        m_later->setText(mode == Mode::Failed ? tr("Close") : tr("Later"));
        m_skip->setVisible(mode == Mode::Offer);
        m_bar->setVisible(waiting);
        m_bar->setIndeterminate(waiting && !m_still); // hidden, it would still draw
        resizeToContent();
    }

    void resizeToContent()
    {
        m_window.resize({kWidth, std::ceil(place(false))});
        layout();
        requestPaint();
    }

    double heightForWidth(double) const override { return place(false); }
    bool acceptsFocus() const override { return true; }
    bool acceptsPointer() const override { return true; }

protected:
    void layout() override
    {
        place(true);
        slide();
        m_window.setBackgroundBlur({0, 0, geometry().width, geometry().height}, Theme::current().windowRadius);
    }

    bool keyPress(const KeyEvent& e) override
    {
        if (e.key == key::Left || e.key == key::Right) {
            show(m_page + (e.key == key::Right ? 1 : -1));
            return true;
        }
        // The window comes by itself, maybe while the person types: Enter does
        // not install anything.
        const bool enter = e.key == key::Return || e.key == key::KeypadEnter;
        if (e.key == key::Escape || (enter && !e.repeat && m_mode == Mode::Installed)) {
            onDone();
            return true;
        }
        return enter;
    }

    // Two fingers to the side turn the page, once per gesture.
    bool scroll(const ScrollEvent& e) override
    {
        const auto now = std::chrono::steady_clock::now();
        if (now - m_scrolled > 250ms) {
            m_pulled = 0;
            m_turned = false;
        }
        m_scrolled = now;
        m_pulled += e.deltaX;
        if (!m_turned && std::abs(m_pulled) > 40) {
            m_turned = true;
            show(m_page + (m_pulled > 0 ? 1 : -1));
        }
        return true;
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
        p.save();
        p.clipRoundedRect(all, theme.windowRadius, theme.continuousCorners ? Corners::Continuous : Corners::Circular);
        p.fillRect(all, m_window.backgroundGlassAvailable()
                            ? (theme.darkMode ? Color::rgb(0x17181c).withAlpha(0.66) : Color::rgb(0xf8faff).withAlpha(0.74))
                            : theme.background);
        p.restore();
    }

private:
    enum class Mode { Offer, Installing, Installed, Failed };

    void install()
    {
        UpdateState now = UpdateState::load();
        now.error.clear(); // what comes next is of this attempt
        now.save();
        m_started = true;
        m_since = std::chrono::steady_clock::now();
        if (!search_core::spawn_detached({std::string(search_core::kProgramFolder) + "/update", "--install"}))
            m_since -= 1h;
        follow(now);
        if (m_started)
            m_polling.start(300ms);
    }

    void slide()
    {
        const double width = m_stage->geometry().width;
        const double height = m_stage->geometry().height;
        for (int i = 0; i < pages(); ++i) {
            const double away = i - m_at.x;
            Page* page = m_pages[static_cast<size_t>(i)];
            page->setVisible(std::abs(away) < 1.0);
            page->setOpacity(std::clamp(1.0 - std::abs(away) * 0.8, 0.0, 1.0));
            page->setGeometry({away * (width + kMargin), 0, width, height});
        }
        m_dots->at = m_at.x;
        m_dots->requestPaint();
    }

    double place(bool apply) const
    {
        const auto put = [&](View* view, const RectF& rect) {
            if (apply)
                view->setGeometry(rect);
        };
        put(m_icon, {kMargin, 22, 46, 46});
        put(m_title, {kMargin + 60, 23, kInner - 60, 24});
        put(m_subtitle, {kMargin + 60, 48, kInner - 60, 19});
        double y = 86;
        double stage = 0;
        for (const Page* page : m_pages)
            stage = std::max(stage, std::ceil(page->heightForWidth(kInner)));
        put(m_stage, {kMargin, y, kInner, stage});
        y += stage + 14;

        const SizeF dots = m_dots->sizeHint();
        const SizeF link = m_link->sizeHint();
        if (m_dots->count > 1)
            put(m_dots, {(kWidth - dots.width) / 2, y, dots.width, dots.height});
        put(m_link, {kWidth - kMargin - link.width, y + 3, link.width, link.height});
        y += 24 + 12;

        if (!m_note->text().empty()) {
            const double note = std::ceil(m_note->heightForWidth(kInner));
            put(m_note, {kMargin, y, kInner, note});
            y += note + 14;
        }
        const double height = std::max(32.0, m_next->sizeHint().height);
        put(m_bar, {kMargin, y + height / 2 - 3, kInner, 6});
        double x = kWidth - kMargin;
        for (DialogButton* button : {m_next, m_later}) {
            if (!button->isVisible())
                continue;
            const double width = std::max(108.0, std::ceil(button->sizeHint().width));
            x -= width;
            put(button, {x, y, width, height});
            x -= 10;
        }
        put(m_skip, {kMargin, y, std::ceil(m_skip->sizeHint().width), height});
        return y + height + 22;
    }

    Window& m_window;
    std::string m_version;
    bool m_still;
    motion::FrameLoop m_frames;
    motion::Spring m_at;
    base::Timer m_polling;
    Mode m_mode = Mode::Offer;
    bool m_started = false;
    std::chrono::steady_clock::time_point m_since;
    std::chrono::steady_clock::time_point m_scrolled;
    double m_pulled = 0;
    bool m_turned = false;
    int m_page = 0;
    ThemeIcon* m_icon = nullptr;
    Label* m_title = nullptr;
    Label* m_subtitle = nullptr;
    View* m_stage = nullptr;
    std::vector<Page*> m_pages;
    DotsView* m_dots = nullptr;
    LinkView* m_link = nullptr;
    Label* m_note = nullptr;
    ProgressBar* m_bar = nullptr;
    DialogButton* m_next = nullptr;
    DialogButton* m_later = nullptr;
    DialogButton* m_skip = nullptr;
};

} // namespace news
