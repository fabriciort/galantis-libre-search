#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unordered_map>
#include <vector>
#include <sys/epoll.h>
#include <unistd.h>
#include <base/event_loop.h>
#include <base/json.h>
#include <base/timer.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <ui/animation.h>
#include <ui/application.h>
#include <ui/canvas_2d.h>
#include <ui/clipboard.h>
#include <ui/embedded_gpu.h>
#include <ui/icon.h>
#include <ui/image_view.h>
#include <ui/keys.h>
#include <ui/label.h>
#include <ui/painter.h>
#include <ui/path.h>
#include <ui/text_field.h>
#include <ui/test_input.h>
#include <ui/theme.h>
#include <ui/window.h>
#include "app_grid.h"
#include "elegant_panel.h"
#include "icon_file.h"
#include "overlay_panel.h"
#include "preview_pixels.h"
#include "system_theme.h"
#include "core/app_icon.h"
#include "core/filters.h"
#include "core/i18n.h"
#include "identity.h"

using namespace cutefish;
using namespace cutefish::ui;
using namespace std::chrono_literals;
using Json = base::json::Value;
using search_core::format;
using search_core::tr;
using search_core::trc;
using search_core::trNoop;

namespace {
constexpr int page = 7;
constexpr double pill = 640, header = 56, rowHeight = 55, pitch = 66;
constexpr double pillRestWidth = pill - 4 * pitch; // 376 px (docs/VISUAL.md)
constexpr double expandedRadius = 22.0;            // continuous corners
constexpr double listThumbSize = 38.0;
constexpr double ownerBadgeSize = 16.0;
constexpr double filesStripH = 40.0;
constexpr double filesSecH = 28.0;
constexpr double filesCellH = 124.0;
constexpr double filesThumbW = 96.0;
constexpr double filesThumbH = 64.0;
constexpr int columns = AppGrid::cols, gridPage = columns * 4;
constexpr int filesGridPage = columns * 3;         // 15 visible (T3: 5 sug + 10 rec)
constexpr double indexBarH = 30.0;
constexpr double welcomeHeight = 444.0;
constexpr double cellWidth = 124, cellHeight = 96;
constexpr double center(int i) { return pill - header/2 - (3-i)*pitch; }
constexpr std::array hints{trNoop("Search"), trNoop("Applications"), trNoop("Files"), trNoop("Actions"),
                           trNoop("Clipboard")};
constexpr double filterHeight = 40, sectionHeight = 156, sectionTitle = 48;
using History = std::vector<std::string>;

bool isThumbCandidatePath(std::string_view path)
{
    const size_t slash = path.find_last_of('/');
    const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    if (dot == std::string_view::npos || dot == 0)
        return false;
    std::string ext(name.substr(dot));
    for (char& ch : ext)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp"
        || ext == ".gif" || ext == ".bmp" || ext == ".pdf";
}

class BadgeWrap : public View {
public:
    bool dark = true;
    void paint(Painter& p) override
    {
        const RectF r{0, 0, geometry().width, geometry().height};
        p.fillRoundedRect(r, r.height * 0.30,
                          dark ? Color::rgb(0x1f232b).withAlpha(0.92)
                               : Color::rgb(0xffffff).withAlpha(0.94));
        p.strokeRoundedRect({0.5, 0.5, r.width - 1.0, r.height - 1.0},
                            std::max(1.0, r.height * 0.30 - 0.5),
                            dark ? Color::rgb(0xffffff).withAlpha(0.24)
                                 : Color::rgb(0x15171a).withAlpha(0.16), 1.0);
    }
};

class ThumbFrame : public View {
public:
    bool dark = true;
    bool framed = true;
    bool cardBorder = false;
    void paint(Painter& p) override
    {
        if (!framed) return;
        const RectF r{0, 0, geometry().width, geometry().height};
        p.fillRoundedRect(r, 6.0, dark ? Color::rgb(0xffffff).withAlpha(0.08)
                                       : Color::rgb(0xffffff).withAlpha(cardBorder ? 0.52 : 0.08));
        if (cardBorder) {
            p.strokeRoundedRect({0.5, 0.5, r.width - 1.0, r.height - 1.0}, 5.5,
                                dark ? Color::rgb(0xffffff).withAlpha(0.20)
                                     : Color::rgb(0x15171a).withAlpha(0.14), 1.0);
        }
    }
};

void send(Json::Object fields)
{
    std::cout << Json::object(std::move(fields)).serialize() << std::endl;
}

class Field : public TextField {
public:
    std::function<bool(const KeyEvent&)> handle;
    std::function<void(bool)> showPath;
    std::function<void()> onComposed;
    // The input method composes: Chinese, Japanese, Korean, dead keys.
    void textInput(const TextInputEvent& event) override
    {
        TextField::textInput(event);
        if (onComposed) onComposed();
    }
    // XKB Control_L/R and Super_L/R, in the same namespace as KeyEvent::key.
    static bool pathKey(uint32_t key) { return key==0xffe3 || key==0xffe4 || key==0xffeb || key==0xffec; }
    bool keyRelease(const KeyEvent& e) override
    {
        if (pathKey(e.key)) showPath(false);
        return TextField::keyRelease(e);
    }
    bool keyPress(const KeyEvent& e) override { return handle(e) || TextField::keyPress(e); }
    // With nothing written, the field moves the window too.
    std::function<Placer*()> placer;
    void pointerMove(const PointerEvent& e) override
    {
        if (!placer()->move(mapToWindow(e.position)))
            TextField::pointerMove(e);
    }
    void pointerRelease(const PointerEvent& e) override
    {
        if (!placer()->release())
            TextField::pointerRelease(e);
    }
    void pointerPress(const PointerEvent& e) override
    {
        if (text().empty() && e.button == MouseButton::Left) {
            setFocus();
            placer()->press(mapToWindow(e.position));
        } else TextField::pointerPress(e);
    }
};

class Panel : public OverlayPanel {
    Window& host;
    Field* field;
    Label *ghost, *status, *shortcut;
    Label* chipPillLabel = nullptr;
    std::string chipKey, chipLabel, chipPrefix;
    std::array<Label*, 6> chips;
    Json::Array facets;
    std::string facet;
    bool answer = false, pathHeld = false;
    AppGrid catalog;
    std::array<Label*,3> headings, links;
    Label *previewTitle, *previewBody, *previewHelp;
    ImageView* picture;
    bool showingWelcome = false;
    bool welcomeMarkedSeen = false;
    std::array<Label*, 3> welcomeTitles{}, welcomeDescs{};
    Label *welcomePrivacy = nullptr, *welcomePrefsBtn = nullptr, *welcomeContinueBtn = nullptr;
    Label* indexingLabel = nullptr;
    bool indexingActive = false;
    int64_t idxProcessed = 0, idxEstimated = 0;
    double idxPhase = 0.0;
    base::Timer indexPollTimer;
    struct ActionParamState {
        std::string id;
        std::string label;
        std::string prefix;
        std::string value;
        bool required = true;
        std::vector<std::string> suggestions;
    };
    std::vector<ActionParamState> actionParams;
    int activeParam = 0;
    double paramsHeaderH = header;
    std::vector<RectF> paramChipRects;
    std::vector<std::string> paramFilteredSugs;
    std::vector<RectF> paramSugRects;
    std::array<Label*, 4> paramPrefixLbls{}, paramChipLbls{}, paramSugLbls{};
    ThemeIcon* paramActionIcon = nullptr;
    History& history;
    int recalled = -1;
    enum class Form { None, Alias, Params };
    Form form = Form::None;
    std::string original;
    std::string paramNote; // progress, confirmation or error under the fields
    bool submitting = false;
    bool looking = false, navigated = false;
    bool hasChip() const { return !chipPrefix.empty(); }
    double idxOffset() const { return (indexingActive && !usingCapsules() && !showingWelcome) ? indexBarH : 0.0; }
    double curHeaderH() const { return form == Form::Params ? paramsHeaderH : header; }
    bool filtered() const { return !hasChip() && !showingWelcome && form==Form::None && !looking && !field->text().empty() && facets.size()>1; }
    RectF activeChipRect() const
    {
        if (!hasChip()) return {};
        measure.setFontSize(14.5);
        measure.setText(chipLabel + "  ×");
        const double w = std::clamp(measure.sizeHint().width + 20.0, 62.0, 175.0);
        measure.setFontSize(21);
        return {52.0, (header - 28.0) * 0.5, w, 28.0};
    }
    double labelWidth(const char* text, double fontSize) const
    {
        measure.setFontSize(fontSize);
        measure.setText(text);
        const double w = measure.sizeHint().width;
        measure.setFontSize(21);
        return w;
    }
    RectF welcomePrefsRect() const
    {
        const double w = std::clamp(labelWidth(tr("Search Preferences"), 12.5) + 32.0, 196.0, 300.0);
        return {36.0, welcomeHeight + (indexingActive ? indexBarH : 0.0) - 52.0, w, 32.0};
    }
    RectF welcomeContinueRect() const
    {
        const double w = std::clamp(labelWidth(tr("Continue"), 13.0) + 36.0, 112.0, 200.0);
        return {pill - 36.0 - w, welcomeHeight + (indexingActive ? indexBarH : 0.0) - 52.0, w, 32.0};
    }
    double chipWidth() const { return std::min(124., (pill-20)/std::max<size_t>(1,facets.size())); }
    double chipLeft() const { return (pill-chipWidth()*facets.size())/2; }
    double chipTop() const { return header + idxOffset() + (answer && first==0 ? rowHeight : 0); }
    double top() const { return curHeaderH() + idxOffset() + (filtered() ? filterHeight : 0); }
    double rowTop(int i) const {
        if (grouped()) return header + idxOffset() + sectionTitle + (i/columns)*(catalog.overview() ? sectionHeight : cellHeight);
        if (grid()) return header + idxOffset() + 4 + i/columns*cellHeight;
        return (answer && first==0 && !i ? header + idxOffset() : top()) + 4 + i*rowHeight;
    }
    mutable Label measure;
    struct Row {
        ThumbFrame* thumbWrap = nullptr;
        ImageView* thumb = nullptr;
        ThemeIcon* icon = nullptr;
        BadgeWrap* ownerWrap = nullptr;
        ThemeIcon* ownerIcon = nullptr;
        Label* title = nullptr;
        Label* detail = nullptr;
        std::string thumbKey;
    };
    std::array<Row, gridPage> rows;
    std::unordered_map<std::string, std::string> thumbPaths;
    base::Timer thumbTimer;
    int thumbRetries = 0;
    Json::Array results;
    int mode = 0, selected = 0, first = 0;
    int& generation;
    std::function<void()> closePanel;
    bool visible = false, pending = false, confirming = false;
    std::string completion;
    double height = header, target = header, wheel = 0;
    motion::FrameLoop frames;
    motion::Spring expansion{header}, buttons{1.0};
    Path outline;
    View* content = nullptr;
    double bodyWidth = pillRestWidth;
    double progress = 1.0, endProgress = 1.0;
    int hovered = 0;
    bool listApps = false;
    bool listFiles = false;
    Json::Array suggestedFileApps;
    std::string activeFileAppId;
    std::vector<std::string> activeMimeFilter;
    std::array<Label*, 5> appChips{};
    Label *filesSugHeading = nullptr, *filesRecHeading = nullptr;
    bool browsingApps() const { return !showingWelcome && mode==1 && field->text().empty() && !hasChip(); }
    bool browsingFiles() const { return !showingWelcome && mode==2 && field->text().empty() && !hasChip() && form==Form::None && !looking; }
    bool grid() const { return browsingApps() && !listApps; }
    bool filesGrid() const { return browsingFiles() && !listFiles; }
    bool anyGrid() const { return grid() || filesGrid(); }
    bool filesSplit() const { return filesGrid() && activeFileAppId.empty() && int(results.size()) > columns; }
    bool grouped() const { return grid() && !catalog.empty(); }
    double filesTopOffset() const { return header + idxOffset() + (suggestedFileApps.empty() ? 0.0 : filesStripH); }
    double filesDividerY() const { return filesTopOffset() + filesSecH + filesCellH + 5.0; }
    double filesRowTop(int r) const
    {
        if (filesSplit()) {
            if (r == 0) return filesTopOffset() + filesSecH;
            return filesTopOffset() + filesSecH + filesCellH + 12.0 + filesSecH + (r - 1) * filesCellH;
        }
        return filesTopOffset() + 8.0 + r * filesCellH;
    }
    std::vector<RectF> filesChipRects() const
    {
        std::vector<RectF> rects;
        const size_t n = std::min<size_t>(suggestedFileApps.size(), appChips.size());
        if (n == 0) return rects;
        constexpr double gap = 8.0, padX = 16.0, chipH = 28.0;
        const double maxW = pill - padX * 2.0;
        const double w = std::clamp((maxW - gap * double(n - 1)) / double(n), 84.0, 180.0);
        const double total = w * double(n) + gap * double(n - 1);
        const double startX = (pill - total) * 0.5;
        const double y = header + idxOffset() + (filesStripH - chipH) * 0.5;
        for (size_t i = 0; i < n; ++i)
            rects.push_back({startX + double(i) * (w + gap), y, w, chipH});
        return rects;
    }
    void toggleLayout()
    {
        if (browsingFiles()) {
            listFiles = !listFiles;
            first = 0;
            refresh();
            return;
        }
        listApps=!listApps;
        if (grouped()) catalog.focus(selected);
        first=0;
        field->setGeometry({56,0,pill-123,header});
        if (Application::instance() && Application::instance()->platform() == Application::Platform::Wayland)
            send({{"op", "set_apps_view_mode"}, {"mode", listApps ? "list" : "grid"}});
        refresh();
    }
    base::Timer debounce;

    template<class T> T* child(RectF frame)
    {
        auto view = std::make_unique<T>();
        auto ptr = view.get();
        ptr->setGeometry(frame);
        (content ? content : this)->addChild(std::move(view));
        return ptr;
    }

    Label* label(RectF frame, double size, int weight = 400)
    {
        auto text = child<Label>(frame);
        text->setFontSize(size);
        text->setWeight(weight);
        text->setVerticallyCentered(true);
        return text;
    }

    double panelRadius() const
    {
        const double t = std::clamp((height - header) / 28.0, 0.0, 1.0);
        return (header * 0.5) + (expandedRadius - header * 0.5) * t;
    }

    bool usingCapsules() const
    {
        return height <= header + 0.5 && progress > 0.02;
    }

    // Resting state: a true circular capsule pill (376x56, r=28) plus
    // four 56x56 circular mode buttons (10 px gaps, total 640 px). Expanded
    // states become one continuous translucent panel (r=22, compositor uRim=1).
    Path contour() const
    {
        Path path;
        constexpr double r = header * 0.5;
        if (height <= header + 0.5 && progress >= 0.99) {
            path.addRoundedRect({0, 0, pillRestWidth, header}, r, r);
            for (int i = 0; i < 4; ++i)
                path.addRoundedRect({center(i) - r, 0, header, header}, r, r);
            return path;
        }
        if (height > header + 0.5 && progress <= 0.02) {
            const RectF aligned = elegant::alignRectToPixels({0, 0, bodyWidth, height});
            return elegant::roundedRectPath(aligned, std::round(panelRadius()),
                                                Theme::current().continuousCorners);
        }
        const double curR = usingCapsules() ? r : panelRadius();
        path.addRoundedRect({0, 0, bodyWidth, height}, curR, curR);
        if (height <= header + 0.5 && progress > 0.02) {
            for (int i = 0; i < 4; ++i) {
                const double left = center(i) - r;
                if (left >= bodyWidth + 1.0)
                    path.addRoundedRect({left, 0, header, header}, r, r);
            }
        }
        return path;
    }

    void shape(double h)
    {
        height = h;
        bodyWidth = progress > 0.001
            ? std::clamp(pill - 4.0 * pitch * progress, pillRestWidth, pill)
            : pill;
        const bool capsules = usingCapsules();
        syncGlassMaterial(capsules);
        content->setGeometry({0, 0, bodyWidth, progress > 0.02 && height <= header + 0.5 ? header : h});
        content->setOpacity(std::clamp((h - header) / 32.0, 0.0, 1.0));
        host.resize({pill, h});
        outline = contour();
        host.setBodyShape(outline);
        if (capsules || progress > 0.02) {
            host.setBackgroundBlur({0, 0, pill, h}, 0);
            host.setBackgroundBlurShape(outline);
        } else {
            const RectF aligned = elegant::alignRectToPixels({0, 0, bodyWidth, h});
            host.setBackgroundBlur(aligned, std::round(panelRadius()));
            host.setBackgroundBlurShape(Path{});
        }
        if (form != Form::Params) {
            const double fieldLeft = hasChip() ? (activeChipRect().right() + 10.0) : 56.0;
            const double rightReserve = capsules
                ? (hovered ? 70.0 : 18.0)
                : ((browsingApps() || browsingFiles()) ? 67.0 : 25.0);
            field->setGeometry({fieldLeft, 0, std::max(80.0, bodyWidth - fieldLeft - rightReserve), header});
        }
        requestPaint();
    }

    void morph(double to)
    {
        if (endProgress == to) return;
        endProgress = to;
        buttons.aim(to, {22.0, 0.84});
        frames.start();
    }

    void resizePanel(double h)
    {
        if (target == h) return;
        target = h;
        expansion.aim(h, {22.0, 0.84});
        if (placer) placer->fit({0, 0, pill, h});
        frames.start();
    }

    void editAlias(const std::string& value)
    {
        if (form==Form::None) original=field->text();
        form=Form::Alias;
        looking=confirming=false;
        for (auto* chip : chips) chip->setVisible(false);
        for (auto* chip : appChips) chip->setVisible(false);
        filesSugHeading->setVisible(false);
        filesRecHeading->setVisible(false);
        for (auto& r : rows) {
            r.thumbWrap->setVisible(false);
            r.thumb->setVisible(false);
            r.icon->setVisible(false);
            r.ownerWrap->setVisible(false);
            r.ownerIcon->setVisible(false);
            r.title->setVisible(false);
            r.detail->setVisible(false);
        }
        for (Label* label : {ghost,previewTitle,previewBody,previewHelp}) label->setVisible(false);
        picture->setVisible(false);
        field->setText(value);
        field->selectAll();
        field->setPlaceholder(tr("Quick key"));
        status->setGeometry({24,header,592,48});
        status->setVisible(true);
        status->setText(format(tr("{name}  ·  Enter saves, empty removes"),
                               {{"name", results[selected]["title"].toString()}}));
        resizePanel(header+54);
        requestPaint();
    }

    void setChip(const std::string& key, const std::string& lbl, const std::string& prefix)
    {
        chipKey = key;
        chipLabel = lbl;
        chipPrefix = prefix;
        if (chipPillLabel) {
            chipPillLabel->setText(lbl + "  ×");
            chipPillLabel->setVisible(!prefix.empty());
        }
        const double fieldLeft = hasChip() ? (activeChipRect().right() + 10.0) : 56.0;
        const double rightReserve = usingCapsules() ? (hovered ? 70.0 : 18.0) : 25.0;
        field->setGeometry({fieldLeft, 0, std::max(80.0, bodyWidth - fieldLeft - rightReserve), header});
        requestPaint();
    }

    void clearFilterChip(bool rerunSearch = true)
    {
        if (!hasChip()) return;
        chipKey.clear();
        chipLabel.clear();
        chipPrefix.clear();
        if (chipPillLabel) chipPillLabel->setVisible(false);
        const double rightReserve = usingCapsules() ? (hovered ? 70.0 : 18.0) : 25.0;
        field->setGeometry({56, 0, std::max(80.0, bodyWidth - 56.0 - rightReserve), header});
        requestPaint();
        if (rerunSearch) search();
    }

    bool tryConsumeTypedFilter()
    {
        if (hasChip() || form != Form::None || mode == 4 || showingWelcome)
            return false;
        const auto typed = search_core::typed_filter(field->text());
        if (!typed)
            return false;
        mode = 0;
        setChip(typed->key, typed->label, typed->prefix);
        field->setText(typed->rest);
        return true;
    }

    void openHelpOverlay()
    {
        showingWelcome = true;
        looking = confirming = pending = false;
        form = Form::None;
        results.clear();
        debounce.stop();
        field->setPlaceholder(tr(hints[mode]));
        morph(0.0);
        refresh();
    }

    void closeWelcome(bool markSeen = true)
    {
        if (!showingWelcome) return;
        showingWelcome = false;
        if (markSeen && !welcomeMarkedSeen) {
            welcomeMarkedSeen = true;
            send({{"op", "welcome_seen"}});
        }
        if (field->text() == "?") field->setText("");
        search();
    }

    void hideExtraOverlays()
    {
        for (auto* t : welcomeTitles) if (t) t->setVisible(false);
        for (auto* d : welcomeDescs) if (d) d->setVisible(false);
        if (welcomePrivacy) welcomePrivacy->setVisible(false);
        if (welcomePrefsBtn) welcomePrefsBtn->setVisible(false);
        if (welcomeContinueBtn) welcomeContinueBtn->setVisible(false);
        for (auto* l : paramPrefixLbls) if (l) l->setVisible(false);
        for (auto* l : paramChipLbls) if (l) l->setVisible(false);
        for (auto* l : paramSugLbls) if (l) l->setVisible(false);
        if (paramActionIcon) paramActionIcon->setVisible(false);
    }

    void updateParamSuggestions()
    {
        paramFilteredSugs.clear();
        if (activeParam < 0 || size_t(activeParam) >= actionParams.size()) return;
        const auto& param = actionParams[size_t(activeParam)];
        std::string needle = param.value;
        for (char& ch : needle) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        for (const std::string& sug : param.suggestions) {
            std::string low = sug;
            for (char& ch : low) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (needle.empty() || low.find(needle) != std::string::npos) {
                paramFilteredSugs.push_back(sug);
                if (paramFilteredSugs.size() >= 4) break;
            }
        }
    }

    void layoutParamsForm()
    {
        paramChipRects.clear();
        paramSugRects.clear();
        if (actionParams.empty()) return;

        const bool dark = Theme::current().darkMode;
        const Color ink = Color::rgb(dark ? 0xffffff : 0x15171a);
        const Color accentText = Color::rgb(dark ? 0x8ac1ff : 0x2566cc);

        // Wrap variable sentence tokens cleanly across 1-2 lines inside the 640 px header (T2).
        const double startX = 56.0;
        const double maxRight = pill - 20.0;
        const double chipH = 28.0;
        const double linePitch = 36.0;
        double x = startX;
        double y = 14.0;
        int lineIdx = 0;
        const size_t n = std::min<size_t>(actionParams.size(), paramChipLbls.size());

        measure.setFontSize(14.5);
        for (size_t i = 0; i < n; ++i) {
            const auto& param = actionParams[i];
            double preW = 0.0;
            if (!param.prefix.empty()) {
                measure.setText(param.prefix);
                preW = measure.sizeHint().width + 4.0;
            }
            const bool isActive = int(i) == activeParam;
            const std::string chipText = param.value.empty() ? param.label : param.value;
            measure.setText(chipText);
            const double chipW = std::clamp(measure.sizeHint().width + 22.0, 68.0, isActive ? 290.0 : 260.0);
            if (i > 0 && x + preW + 6.0 + chipW > maxRight && lineIdx == 0) {
                lineIdx = 1;
                x = startX;
                y += linePitch;
            }
            if (!param.prefix.empty()) {
                paramPrefixLbls[i]->setText(param.prefix);
                paramPrefixLbls[i]->setGeometry({x, y, preW, chipH});
                paramPrefixLbls[i]->setColor(ink.withAlpha(0.88));
                paramPrefixLbls[i]->setVisible(true);
                x += preW + 6.0;
            } else {
                paramPrefixLbls[i]->setVisible(false);
            }
            const double clampedW = std::max(64.0, std::min(chipW, maxRight - x));
            const RectF cr{x, y, clampedW, chipH};
            paramChipRects.push_back(cr);
            if (isActive) {
                paramChipLbls[i]->setVisible(false);
                field->setFontSize(14.5);
                field->setTextColor(ink);
                field->setPlaceholder(param.label);
                field->setPlaceholderColor(accentText);
                field->setGeometry({cr.x + 8.0, cr.y, std::max(24.0, cr.width - 16.0), cr.height});
            } else {
                paramChipLbls[i]->setText(chipText);
                paramChipLbls[i]->setGeometry({cr.x + 6.0, cr.y, std::max(16.0, cr.width - 12.0), cr.height});
                paramChipLbls[i]->setColor(param.value.empty() ? accentText : ink);
                paramChipLbls[i]->setVisible(true);
            }
            x += clampedW + 10.0;
        }
        for (size_t i = n; i < 4; ++i) {
            paramPrefixLbls[i]->setVisible(false);
            paramChipLbls[i]->setVisible(false);
        }
        measure.setFontSize(21);
        paramsHeaderH = lineIdx > 0 ? (14.0 + linePitch + chipH + 14.0) : header;

        if (paramActionIcon) {
            const std::string ico = (selected >= 0 && selected < int(results.size()))
                ? results[selected]["icon"].toString("mail-message-new")
                : "mail-message-new";
            paramActionIcon->setIconName(ico);
            if (paramActionIcon->path(1).empty())
                paramActionIcon->setIconName("mail-message-new");
            paramActionIcon->setGeometry({18.0, (header - 28.0) * 0.5, 28.0, 28.0});
            paramActionIcon->setSize(28);
            paramActionIcon->setVisible(!paramActionIcon->path(1).empty());
        }

        updateParamSuggestions();
        if (!paramNote.empty()) paramFilteredSugs.clear();
        double sy = paramsHeaderH + 6.0;
        for (size_t i = 0; i < paramSugLbls.size(); ++i) {
            if (i < paramFilteredSugs.size()) {
                const RectF sr{16.0, sy, pill - 32.0, 38.0};
                paramSugRects.push_back(sr);
                paramSugLbls[i]->setText(paramFilteredSugs[i]);
                paramSugLbls[i]->setGeometry({sr.x + 14.0, sr.y, sr.width - 28.0, sr.height});
                paramSugLbls[i]->setColor(ink.withAlpha(0.92));
                paramSugLbls[i]->setVisible(true);
                sy += 40.0;
            } else {
                paramSugLbls[i]->setVisible(false);
            }
        }
        const double totalH = !paramNote.empty() ? paramsHeaderH + 54.0
                            : paramFilteredSugs.empty() ? paramsHeaderH : (sy + 6.0);
        status->setGeometry({24, paramsHeaderH, 592, 48});
        status->setText(paramNote);
        status->setVisible(!paramNote.empty());
        resizePanel(totalH);
        requestPaint();
    }

    void focusActionParam(int idx)
    {
        if (actionParams.empty()) return;
        if (activeParam >= 0 && size_t(activeParam) < actionParams.size())
            actionParams[size_t(activeParam)].value = field->text();
        activeParam = std::clamp(idx, 0, int(actionParams.size()) - 1);
        confirming = false;
        paramNote.clear();
        field->setText(actionParams[size_t(activeParam)].value);
        field->selectAll();
        field->setFocus();
        layoutParamsForm();
    }

    void enterParamsForm(const Json& paramsJson, const std::string& argument = "")
    {
        if (form == Form::None) original = field->text();
        actionParams.clear();
        for (const auto& p : paramsJson.toArray()) {
            ActionParamState st;
            st.id = p["id"].toString();
            st.label = p["label"].toString();
            st.prefix = p["prefix"].toString();
            st.required = !p.contains("required") || p["required"].toBool();
            if (p["suggestions"].isArray()) {
                for (const auto& s : p["suggestions"].toArray()) {
                    if (s.isString() && !s.toString().empty())
                        st.suggestions.push_back(s.toString());
                }
            }
            actionParams.push_back(std::move(st));
        }
        if (actionParams.empty()) return;
        // What was typed after the quick key goes to the first required field.
        const auto target = std::find_if(actionParams.begin(), actionParams.end(),
                                         [](const ActionParamState& p) { return p.required; });
        (target == actionParams.end() ? actionParams.front() : *target).value = argument;
        paramNote.clear();
        form = Form::Params;
        showingWelcome = looking = confirming = false;
        activeParam = 0;
        for (size_t i = 0; i < actionParams.size(); ++i) {
            if (actionParams[i].value.empty()) { activeParam = int(i); break; }
        }
        for (auto* chip : chips) chip->setVisible(false);
        for (auto* chip : appChips) chip->setVisible(false);
        filesSugHeading->setVisible(false);
        filesRecHeading->setVisible(false);
        for (auto& r : rows) {
            r.thumbWrap->setVisible(false);
            r.thumb->setVisible(false);
            r.icon->setVisible(false);
            r.ownerWrap->setVisible(false);
            r.ownerIcon->setVisible(false);
            r.title->setVisible(false);
            r.detail->setVisible(false);
        }
        for (Label* l : {ghost, previewTitle, previewBody, previewHelp, status}) l->setVisible(false);
        picture->setVisible(false);
        if (chipPillLabel) chipPillLabel->setVisible(false);
        morph(0.0);
        field->setText(actionParams[size_t(activeParam)].value);
        field->setFocus();
        layoutParamsForm();
    }

    void finishForm()
    {
        form = Form::None;
        submitting = confirming = false;
        paramNote.clear();
        actionParams.clear();
        paramChipRects.clear();
        paramSugRects.clear();
        paramFilteredSugs.clear();
        paramsHeaderH = header;
        hideExtraOverlays();
        const bool dark = Theme::current().darkMode;
        field->setFontSize(21);
        field->setTextColor(Color::rgb(dark ? 0xffffff : 0x15171a));
        field->setPlaceholderColor(Color::rgb(dark ? 0xffffff : 0x15171a).withAlpha(0.45));
        field->setText(original);
        search();
    }

    void requestThumbs()
    {
        if (!visible || results.empty()) return;
        Json::Array paths;
        for (const auto& r : results) {
            const std::string p = r["path"].toString();
            if (p.empty() || !isThumbCandidatePath(p) || thumbPaths.contains(p))
                continue;
            paths.push_back(p);
            if (paths.size() >= 30) break;
        }
        if (paths.empty()) return;
        send({{"op", "thumb"}, {"id", generation}, {"paths", std::move(paths)}});
    }

    void refresh()
    {
        const int count = results.size();
        const bool tiles = grid();
        const bool ftiles = filesGrid();
        const bool splitFiles = filesSplit();
        const bool dark = Theme::current().darkMode;
        const Color ink = Color::rgb(dark ? 0xffffff : 0x15171a);
        if (chipPillLabel) {
            if (hasChip() && form == Form::None) {
                const RectF cr = activeChipRect();
                chipPillLabel->setGeometry({cr.x + 8, cr.y, cr.width - 16, cr.height});
                chipPillLabel->setColor(dark ? Color::rgb(0xffffff) : Color::rgb(0x050c16));
                chipPillLabel->setVisible(true);
            } else {
                chipPillLabel->setVisible(false);
            }
        }
        if (showingWelcome) {
            hideExtraOverlays();
            for (auto* chip : chips) chip->setVisible(false);
            for (auto* chip : appChips) chip->setVisible(false);
            filesSugHeading->setVisible(false);
            filesRecHeading->setVisible(false);
            for (int i = 0; i < 3; ++i) { headings[i]->setVisible(false); links[i]->setVisible(false); }
            for (auto& rw : rows) {
                rw.thumbWrap->setVisible(false);
                rw.thumb->setVisible(false);
                rw.icon->setVisible(false);
                rw.ownerWrap->setVisible(false);
                rw.ownerIcon->setVisible(false);
                rw.title->setVisible(false);
                rw.detail->setVisible(false);
            }
            for (Label* l : {ghost, previewTitle, previewBody, previewHelp, status}) l->setVisible(false);
            picture->setVisible(false);
            const double idxY = indexingActive ? indexBarH : 0.0;
            const double startY = header + idxY + 42.0;
            for (int i = 0; i < 3; ++i) {
                welcomeTitles[i]->setGeometry({182.0, startY + i * 74.0, 410.0, 22.0});
                welcomeTitles[i]->setColor(ink);
                welcomeTitles[i]->setVisible(true);
                welcomeDescs[i]->setGeometry({182.0, startY + i * 74.0 + 23.0, 410.0, 38.0});
                welcomeDescs[i]->setColor(ink.withAlpha(0.72));
                welcomeDescs[i]->setVisible(true);
            }
            welcomePrivacy->setGeometry({64.0, header + idxY + 278.0, pill - 128.0, 42.0});
            welcomePrivacy->setColor(ink.withAlpha(0.62));
            welcomePrivacy->setVisible(true);
            const RectF pr = welcomePrefsRect();
            const RectF cr = welcomeContinueRect();
            welcomePrefsBtn->setGeometry(pr);
            welcomePrefsBtn->setColor(Color::rgb(dark ? 0x8ac1ff : 0x2566cc));
            welcomePrefsBtn->setVisible(true);
            welcomeContinueBtn->setGeometry(cr);
            welcomeContinueBtn->setColor(Color::rgb(0xffffff));
            welcomeContinueBtn->setVisible(true);
            resizePanel(welcomeHeight + idxY);
            requestPaint();
            return;
        }
        if (form == Form::Params) {
            layoutParamsForm();
            return;
        }
        hideExtraOverlays();
        const int capacity = grouped() ? catalog.page()*columns : ftiles ? filesGridPage : tiles ? gridPage : page;
        const int stride = (tiles || ftiles) ? columns : 1;
        first = stride * std::clamp(first/stride, std::max(0, selected/stride - capacity/stride + 1), selected/stride);
        for (size_t i=0; i<chips.size(); ++i) {
            bool show = filtered() && i<facets.size();
            chips[i]->setVisible(show);
            if (show) {
                chips[i]->setText(facets[i]["title"].toString());
                chips[i]->setGeometry({chipLeft()+i*chipWidth(),chipTop()+6,chipWidth(),27});
            }
        }
        const auto fChipRects = ftiles ? filesChipRects() : std::vector<RectF>{};
        for (size_t i = 0; i < appChips.size(); ++i) {
            const bool show = ftiles && !looking && i < fChipRects.size();
            appChips[i]->setVisible(show);
            if (!show) continue;
            const auto& app = suggestedFileApps[i];
            const bool active = app["app_id"].toString() == activeFileAppId;
            appChips[i]->setText(app["name"].toString());
            appChips[i]->setGeometry({fChipRects[i].x + 8, fChipRects[i].y, fChipRects[i].width - 16, fChipRects[i].height});
            appChips[i]->setColor(active ? Color::rgb(dark ? 0xffffff : 0x15171a) : ink.withAlpha(0.86));
            appChips[i]->setWeight(active ? 600 : 500);
        }
        filesSugHeading->setVisible(splitFiles && !looking);
        filesRecHeading->setVisible(splitFiles && !looking);
        if (splitFiles && !looking) {
            filesSugHeading->setGeometry({20, filesTopOffset() + 2, pill - 40, filesSecH - 4});
            filesSugHeading->setColor(ink.withAlpha(0.92));
            filesRecHeading->setGeometry({20, filesDividerY() + 7, pill - 40, filesSecH - 4});
            filesRecHeading->setColor(ink.withAlpha(0.92));
        }
        for (int i=0; i<3; ++i) {
            bool show = grouped() && !looking && i<(catalog.overview() ? catalog.visibleLines() : 1);
            headings[i]->setVisible(show);
            links[i]->setVisible(show && (!catalog.overview() || catalog.more(i)));
            if (!show) continue;
            headings[i]->setText(catalog.title(i));
            links[i]->setText(!catalog.overview() ? tr("Back") :
                              catalog.suggested(i) ? tr("Show More") : tr("Show All"));
        }
        previewTitle->setVisible(looking);
        previewBody->setVisible(looking);
        previewHelp->setVisible(looking);
        picture->setVisible(false);
        picture->setSource("");
        if (looking) {
            previewTitle->setText(results[selected]["title"].toString());
            previewBody->setText(tr("Loading…"));
            send({{"op","preview"},{"id",generation},{"index",selected},
                  {"width",std::ceil(592*host.scale())},{"height",std::ceil(244*host.scale())}});
        }
        for (int i = 0; i < gridPage; ++i) {
            auto& rw = rows[i];
            int idx = grouped() ? catalog.index(i) : first+i;
            bool show = !looking && i < capacity && idx>=0 && idx < count;
            if (!show) {
                rw.thumbWrap->setVisible(false);
                rw.thumb->setVisible(false);
                rw.icon->setVisible(false);
                rw.ownerWrap->setVisible(false);
                rw.ownerIcon->setVisible(false);
                rw.title->setVisible(false);
                rw.detail->setVisible(false);
                continue;
            }
            const auto& r = results[idx];
            const std::string itemPath = r["path"].toString();
            const auto thumbIt = itemPath.empty() ? thumbPaths.end() : thumbPaths.find(itemPath);
            const bool hasThumb = thumbIt != thumbPaths.end() && !thumbIt->second.empty();
            const std::string ownerName = r["owner_icon"].toString();
            const bool showOwner = !tiles && !ftiles && !ownerName.empty();

            double x = 10 + (i%columns)*cellWidth;
            double y = ftiles ? filesRowTop(i / columns) : rowTop(i);
            const double thumbY = y + (rowHeight - listThumbSize) * 0.5;
            if (ftiles) {
                rw.ownerWrap->setVisible(false);
                rw.ownerIcon->setVisible(false);
                rw.thumbWrap->dark = dark;
                rw.thumbWrap->framed = hasThumb;
                rw.thumbWrap->cardBorder = true;
                rw.thumbWrap->setGeometry({x + (cellWidth - filesThumbW) * 0.5, y + 8, filesThumbW, filesThumbH});
                rw.thumbWrap->setVisible(hasThumb);
                if (hasThumb) {
                    if (rw.thumbKey != thumbIt->second) {
                        rw.thumbKey = thumbIt->second;
                        rw.thumb->setSource(thumbIt->second);
                    }
                    rw.thumb->setGeometry({0, 0, filesThumbW, filesThumbH});
                    rw.thumb->setVisible(true);
                    rw.icon->setVisible(false);
                    rw.thumbWrap->requestPaint();
                } else {
                    rw.thumb->setVisible(false);
                    rw.icon->setGeometry({x + (cellWidth - 52) * 0.5, y + 14, 52, 52});
                    rw.icon->setSize(52);
                    rw.icon->setVisible(true);
                }
                rw.title->setGeometry({x + 6, y + 77, cellWidth - 12, 36});
                rw.title->setFontSize(12);
                rw.title->setWeight(400);
                rw.title->setWrap(true);
                rw.title->setMaximumLineCount(2);
                rw.title->setVerticallyCentered(false);
                rw.title->setTextAlignment(Label::TextAlignment::Center);
                rw.detail->setVisible(false);
            } else if (tiles) {
                rw.thumbWrap->setVisible(false);
                rw.thumb->setVisible(false);
                rw.ownerWrap->setVisible(false);
                rw.ownerIcon->setVisible(false);
                rw.icon->setVisible(true);
                rw.icon->setGeometry({x+34, y+8, 56, 56});
                rw.icon->setSize(56);
                rw.title->setGeometry({x+4, y+66, cellWidth-8, 22});
                rw.title->setFontSize(13);
                rw.title->setWeight(400);
                rw.title->setWrap(false);
                rw.title->setMaximumLineCount(1);
                rw.title->setVerticallyCentered(true);
                rw.title->setTextAlignment(Label::TextAlignment::Center);
                rw.detail->setVisible(false);
            } else {
                rw.thumbWrap->dark = dark;
                rw.thumbWrap->framed = hasThumb;
                rw.thumbWrap->cardBorder = false;
                rw.thumbWrap->setGeometry({20, thumbY, listThumbSize, listThumbSize});
                rw.thumbWrap->setVisible(hasThumb);
                if (hasThumb) {
                    if (rw.thumbKey != thumbIt->second) {
                        rw.thumbKey = thumbIt->second;
                        rw.thumb->setSource(thumbIt->second);
                    }
                    rw.thumb->setGeometry({0, 0, listThumbSize, listThumbSize});
                    rw.thumb->setVisible(true);
                    rw.icon->setVisible(false);
                } else {
                    rw.thumb->setVisible(false);
                    rw.icon->setGeometry({20, thumbY, listThumbSize, listThumbSize});
                    rw.icon->setSize(static_cast<int>(listThumbSize));
                    rw.icon->setVisible(true);
                }
                if (showOwner) {
                    rw.ownerWrap->dark = dark;
                    rw.ownerWrap->setGeometry({20 + listThumbSize - 13,
                                               thumbY + listThumbSize - 13,
                                               ownerBadgeSize + 2, ownerBadgeSize + 2});
                    rw.ownerIcon->setIconName(ownerName);
                    const bool ok = !rw.ownerIcon->path(1).empty();
                    rw.ownerIcon->setGeometry({2, 2, ownerBadgeSize - 2, ownerBadgeSize - 2});
                    rw.ownerIcon->setSize(static_cast<int>(ownerBadgeSize - 2));
                    rw.ownerIcon->setVisible(ok);
                    rw.ownerWrap->setVisible(ok);
                    if (ok) rw.ownerWrap->requestPaint();
                } else {
                    rw.ownerWrap->setVisible(false);
                    rw.ownerIcon->setVisible(false);
                }
                rw.title->setGeometry({69, y + 7, pill - 102, 22});
                rw.title->setFontSize(15);
                rw.title->setWeight(550);
                rw.title->setWrap(false);
                rw.title->setMaximumLineCount(1);
                rw.title->setVerticallyCentered(true);
                rw.title->setTextAlignment(Label::TextAlignment::Left);
                rw.detail->setGeometry({69, y + 29, pill - 102, 18});
                rw.detail->setFontSize(12.5);
                rw.detail->setVisible(true);
            }
            rw.title->setVisible(true);
            if (!hasThumb || tiles) {
                const double iconSize = ftiles ? 52 : tiles ? 56 : listThumbSize;
                showIcon(*rw.icon, search_core::app_icon_for(r["icon"].toString(), iconSize * host.scale()),
                         r["fallback"].toString("application-x-executable"));
            }
            rw.title->setText(r["title"].toString());
            bool active = grouped() ? i==catalog.slot() : idx==selected;
            const Color color = active && navigated ? Color::rgb(0xffffff) : ink;
            rw.title->setColor(color);
            rw.detail->setColor(color.withAlpha(idx == selected && navigated ? .88 : .84));
            auto detailText = r["detail"].toString();
            if (pathHeld && active && r["path"].isString()) detailText=r["path"].toString();
            if (r["action"].toBool()) {
                auto alias = r["alias"].toString();
                detailText = (alias.empty() ? "Ctrl+K" : alias+" · Ctrl+K")+"  ·  "+detailText;
            }
            rw.detail->setText(idx == selected && confirming ? tr("Press Enter again to confirm") : detailText);
        }
        completion = count ? results[selected]["suffix"].toString() : "";
        measure.setText(field->text());
        double offset = measure.sizeHint().width;
        const double fieldX = hasChip() ? (activeChipRect().right() + 10.0) : 56.0;
        const double maxGhostW = std::max(0.0, bodyWidth - fieldX - 24.0 - offset);
        ghost->setGeometry({fieldX + offset, 0, maxGhostW, header});
        ghost->setText(completion);
        ghost->setColor(ink.withAlpha(.4));
        ghost->setVisible(!looking && !completion.empty() && maxGhostW > 4.0);
        bool empty = !count && !pending && (mode || !field->text().empty() || hasChip());
        status->setVisible(empty);
        status->setGeometry({28, ftiles ? filesTopOffset() : top(), pill-56, 54});
        status->setText(mode == 4 && field->text().empty() ? tr("Open the Cutefish history ↵") :
                        !activeFileAppId.empty() ? tr("No files found for this application") : tr("No results"));
        int lines = (std::min(capacity,count)+stride-1)/stride;
        double h = top() + (count || empty ? 12 + (tiles && count ? cellHeight : rowHeight) * std::max(1,lines) : 0);
        if (ftiles) {
            if (!count)
                h = filesTopOffset() + (empty ? 66.0 : 0.0);
            else if (splitFiles)
                h = filesRowTop(std::max(1, lines - 1)) + filesCellH + 8.0;
            else
                h = filesTopOffset() + 16.0 + std::max(1, lines) * filesCellH;
        }
        if (grouped()) h = header+6+(catalog.overview() ? sectionHeight*catalog.visibleLines() :
                                   sectionTitle+cellHeight*catalog.visibleLines());
        if (!pending) resizePanel(looking ? 442 : h);
        requestPaint();
    }

    void search()
    {
        ++generation;
        debounce.stop();
        confirming = false;
        looking = navigated = false;
        selected = first = 0;
        catalog = {};
        answer = false;
        if (field->text().empty()) { facet.clear(); facets.clear(); }
        results.clear();
        pending = mode || !field->text().empty() || hasChip();
        hovered = 0;
        shortcut->setVisible(false);
        field->setPlaceholder(hasChip() ? format(tr("Search in {filter}"), {{"filter", chipLabel}}) : tr(hints[mode]));
        const bool wantCollapsed = !mode && field->text().empty() && !hasChip() && form == Form::None
            && !looking && !showingWelcome && !indexingActive;
        morph(wantCollapsed ? 1.0 : 0.0);
        if (pending) debounce.start(field->text().empty() ? 1ms : 24ms);
        refresh();
    }

    void switchMode(int next)
    {
        showingWelcome = false;
        facet.clear();
        clearFilterChip(false);
        activeFileAppId.clear();
        activeMimeFilter.clear();
        if (next != 2) suggestedFileApps.clear();
        mode = next == mode ? 0 : next;
        frames.start(); // it has a sound also with the same height
        field->setFocus();
        search();
    }

    void dismiss()
    {
        if (!visible) return;
        auto text = field->text();
        if (form==Form::None && !showingWelcome && mode!=4 && facet!="clipboard" && !text.empty()
            && text!="/" && text!="?" && text!="/ajuda" && recalled<0) {
            std::erase(history,text);
            history.insert(history.begin(),text);
            if (history.size()>20) history.pop_back();
        }
        visible = false;
        ++generation;
        debounce.stop();
        thumbTimer.stop();
        indexPollTimer.stop();
        frames.stop();
        cues->show(false, 0);
        // Wayland toplevels stay mapped on Window::hide() (embedded only).
        // Drop the window after the current input callback has unwound.
        closePanel();
    }

    void select(int index)
    {
        if (results.empty()) return;
        navigated = true;
        selected = std::clamp(index, 0, int(results.size()) - 1);
        confirming = false;
        refresh();
    }

    void moveBy(int lines, int cells=0)
    {
        if (grouped()) {
            catalog.move(lines,cells);
            select(catalog.current());
        } else select(selected + lines*(anyGrid() ? columns : 1)+cells);
    }

    void activate(bool secondary)
    {
        if (pending) return;
        if (results.empty()) {
            if (mode == 4 && field->text().empty()) {
                dismiss();
                send({{"op", "history"}});
            }
            return;
        }
        auto& result = results[selected];
        if (result["open_help"].toBool()) {
            openHelpOverlay();
            return;
        }
        if (result["params"].isArray() && !result["params"].toArray().empty()) {
            enterParamsForm(result["params"], result["argument"].toString());
            return;
        }
        if (result["filter_key"].isString() && result["prefix"].isString()) {
            setChip(result["filter_key"].toString(),
                    result["filter_label"].toString(result["title"].toString()),
                    result["prefix"].toString());
            field->setText("");
            search();
            return;
        }
        if (result["prefix"].isString()) {
            field->setText(result["prefix"].toString());
            search();
            return;
        }
        if (!confirming && result["confirm"].toBool()) {
            looking=false;
            confirming = true;
            refresh();
            return;
        }
        if (result["copy"].isString())
            Clipboard::setText(result["copy"].toString());
        else
            send({{"op", "activate"}, {"id", generation}, {"index", selected}, {"secondary", secondary}});
        dismiss();
    }

    bool keyDown(const KeyEvent& e)
    {
        bool ctrl = e.modifiers & (ControlModifier | SuperModifier);
        if (Field::pathKey(e.key)) field->showPath(true);
        if (showingWelcome) {
            if (e.key == key::Escape || e.key == key::Return || e.key == key::KeypadEnter) {
                closeWelcome(true);
                return true;
            }
            return false;
        }
        if (form != Form::None) {
            if (submitting) {
                if (e.key == key::Escape && form == Form::Params) send({{"op", "cancel_action"}});
                return true;
            }
            if (e.key == key::Escape) { finishForm(); return true; }
            if (form == Form::Params) {
                const bool shift = e.modifiers & ShiftModifier;
                if (e.key == key::Tab || e.key == 0xfe20) {
                    const int n = int(actionParams.size());
                    if (n > 0) focusActionParam((activeParam + ((shift || e.key == 0xfe20) ? n - 1 : 1)) % n);
                    return true;
                }
                if (e.key == key::Return || e.key == key::KeypadEnter) {
                    if (e.repeat) return true;
                    if (activeParam >= 0 && size_t(activeParam) < actionParams.size())
                        actionParams[size_t(activeParam)].value = field->text();
                    for (size_t i = 0; i < actionParams.size(); ++i) {
                        if (actionParams[i].required && actionParams[i].value.empty()) {
                            focusActionParam(int(i));
                            return true;
                        }
                    }
                    if (!confirming && results[selected]["confirm"].toBool()) {
                        confirming = true;
                        paramNote = tr("Press Enter again to confirm  ·  Esc goes back");
                        layoutParamsForm();
                        return true;
                    }
                    confirming = false;
                    submitting = true;
                    paramNote.clear();
                    Json::Object vals;
                    for (const auto& p : actionParams)
                        vals.emplace_back(p.id, Json(p.value));
                    send({{"op", "run_action"}, {"id", generation}, {"index", selected},
                          {"values", Json::object(std::move(vals))}});
                    return true;
                }
                return false;
            }
            if (e.key!=key::Return && e.key!=key::KeypadEnter && e.key!=key::Tab) return false;
            if (e.repeat) return true;
            submitting=true;
            send({{"op","assign"},{"id",generation},{"index",selected},{"alias",field->text()}});
            return true;
        }
        if (ctrl && e.key >= '0' && e.key <= '4') {
            switchMode(e.key - '0');
            return true;
        }
        if (ctrl && e.key=='l' && (browsingApps() || browsingFiles()) && !looking) { toggleLayout(); return true; }
        if (ctrl && e.key==key::Down && grouped() && catalog.overview() && !looking) {
            auto line=catalog.slot()/columns;
            if (catalog.more(line)) { catalog.open(line); select(catalog.current()); }
            return true;
        }
        if (ctrl && e.key == 'v' && mode == 4) {
            dismiss();
            send({{"op", "history"}});
            return true;
        }
        if (ctrl && !results.empty()) {
            const auto& r = results[selected];
            if (e.key=='k' && r["action"].toBool()) { editAlias(r["alias"].toString()); return true; }
            if (e.key=='r' && r["path"].isString()) { activate(true); return true; }
            if (e.key=='c' && !field->hasSelection()) {
                if (r["uri"].isString()) {
                    MimeData data;
                    data.setText(r["path"].toString());
                    data.setUrls({r["uri"].toString()});
                    Clipboard::setMimeData(data);
                } else Clipboard::setText(r["copy"].toString(r["url"].toString(r["title"].toString())));
                return true;
            }
        }
        if ((e.key==key::Space && (navigated || looking || grid())) || (ctrl && e.key=='y')) {
            if (!results.empty() && !results[selected]["prefix"].isString()) {
                if (!e.repeat) { looking = !looking; confirming = false; refresh(); }
                return true;
            }
        }
        if (!mode && !looking && !history.empty() &&
            ((e.key==key::Up && (field->text().empty() || recalled>=0)) ||
             (e.key==key::Down && recalled>=0))) {
            clearFilterChip(false);
            recalled = std::clamp(recalled+(e.key==key::Up ? 1 : -1),-1,int(history.size())-1);
            field->setText(recalled<0 ? "" : history[recalled]);
            search();
            return true;
        }
        switch (e.key) {
        case key::Escape:
            if (looking) { looking=false; confirming=false; refresh(); }
            else if (grouped() && !catalog.overview()) { catalog.back(); select(catalog.current()); }
            else if (hasChip()) { clearFilterChip(true); }
            else if (!activeFileAppId.empty()) { activeFileAppId.clear(); activeMimeFilter.clear(); search(); }
            else if (!facet.empty()) { facet.clear(); search(); }
            else dismiss();
            return true;
        case key::BackSpace:
            if (hasChip() && field->cursorPosition() == 0 && !field->hasSelection()) {
                clearFilterChip(true);
                return true;
            }
            if (!mode || !field->text().empty()) return false;
            switchMode(0); return true;
        case key::PageDown: moveBy(grouped() ? catalog.page() : filesGrid() ? 3 : grid() ? gridPage/columns : page); return true;
        case key::PageUp: moveBy(-(grouped() ? catalog.page() : filesGrid() ? 3 : grid() ? gridPage/columns : page)); return true;
        case key::Down: moveBy(1); return true;
        case key::Up: moveBy(-1); return true;
        case key::Left:
            if (!anyGrid()) return false;
            moveBy(0,-1); return true;
        case key::Return: case key::KeypadEnter:
            if (!e.repeat) activate(ctrl);
            return true;
        case key::Tab: case key::Right:
            if (anyGrid()) { moveBy(0,1); return true; }
            if (completion.empty() || field->hasSelection() || field->cursorPosition() != field->text().size())
                return false;
            field->setText(field->text() + completion);
            search();
            return true;
        default: return false;
        }
    }

    bool acceptsPointer() const override { return true; }
    int buttonAt(double x, double y) const
    {
        if (height > header + 0.5 || progress < 0.65) return 0;
        for (int i = 0; i < 4; ++i)
            if (std::hypot(x - center(i), y - header * 0.5) <= header * 0.5) return i + 1;
        return 0;
    }
    void pointerPress(const PointerEvent& e) override
    {
        auto [x, y] = e.position;
        if (e.button != MouseButton::Left) return;
        if (showingWelcome) {
            const RectF pr = welcomePrefsRect();
            const RectF cr = welcomeContinueRect();
            if (x >= pr.x && x < pr.right() && y >= pr.y && y < pr.bottom()) {
                send({{"op", "open_settings"}});
                return;
            }
            if (x >= cr.x && x < cr.right() && y >= cr.y && y < cr.bottom()) {
                closeWelcome(true);
                return;
            }
            if (y < header) placer->press(mapToWindow(e.position));
            return;
        }
        if (form == Form::Params) {
            for (size_t i = 0; i < paramChipRects.size(); ++i) {
                const auto& r = paramChipRects[i];
                if (x >= r.x && x < r.right() && y >= r.y && y < r.bottom()) {
                    focusActionParam(int(i));
                    return;
                }
            }
            for (size_t i = 0; i < paramSugRects.size(); ++i) {
                const auto& r = paramSugRects[i];
                if (x >= r.x && x < r.right() && y >= r.y && y < r.bottom()
                    && i < paramFilteredSugs.size() && activeParam >= 0
                    && size_t(activeParam) < actionParams.size()) {
                    actionParams[size_t(activeParam)].value = paramFilteredSugs[i];
                    field->setText(paramFilteredSugs[i]);
                    layoutParamsForm();
                    return;
                }
            }
            if (y < curHeaderH()) placer->press(mapToWindow(e.position));
            return;
        }
        if (form!=Form::None) return;
        if (hasChip()) {
            const RectF cr = activeChipRect();
            if (x >= cr.x && x < cr.right() && y >= cr.y && y < cr.bottom()) {
                clearFilterChip(true);
                return;
            }
        }
        if (int next = buttonAt(x,y)) { switchMode(next); return; }
        if ((browsingApps() || browsingFiles()) && !looking && x>=pill-88 && y<header) { toggleLayout(); return; }
        if (mode && x<56 && y<header) { switchMode(0); return; }
        if (y < header) { field->setFocus(); placer->press(mapToWindow(e.position)); return; }
        if (looking) { looking=false; confirming=false; refresh(); return; }
        if (grouped()) {
            double dy=y-header;
            int line = catalog.overview() ? int(dy/sectionHeight) : 0;
            if (line>=catalog.visibleLines()) return;
            dy-=line*sectionHeight;
            if (dy<sectionTitle) {
                if (x<pill-150) return;
                if (!catalog.overview()) catalog.back();
                else if (catalog.more(line)) catalog.open(line);
                else return;
                select(catalog.current());
                return;
            }
            dy-=sectionTitle;
            if (x<10 || x>=pill-10 || (catalog.overview() && dy>=cellHeight)) return;
            int slot=(line+int(dy/cellHeight))*columns+int((x-10)/cellWidth);
            if (slot>=catalog.page()*columns || catalog.index(slot)<0) return;
            catalog.pick(slot);
            select(catalog.current());
            activate(false);
            return;
        }
        if (filtered() && y>=chipTop() && y<chipTop()+filterHeight) {
            if (x<chipLeft() || x>=pill-chipLeft()) return;
            auto index = size_t((x-chipLeft())/chipWidth());
            if (index>=facets.size()) return;
            auto next=facets[index]["key"].toString();
            facet=next=="all" || next==facet ? "" : next;
            mode=0;
            search();
            return;
        }
        if (filesGrid()) {
            const auto rects = filesChipRects();
            for (size_t i = 0; i < rects.size(); ++i) {
                const auto& r = rects[i];
                if (x >= r.x && x < r.right() && y >= r.y && y < r.bottom()) {
                    const auto& app = suggestedFileApps[i];
                    const std::string clickedId = app["app_id"].toString();
                    if (clickedId == activeFileAppId) {
                        activeFileAppId.clear();
                        activeMimeFilter.clear();
                    } else {
                        activeFileAppId = clickedId;
                        activeMimeFilter.clear();
                        for (const auto& m : app["mimes"].toArray()) {
                            if (m.isString() && !m.toString().empty())
                                activeMimeFilter.push_back(m.toString());
                        }
                    }
                    search();
                    return;
                }
            }
            if (x < 10 || x >= pill - 10) return;
            const int col = int((x - 10) / cellWidth);
            for (int row = 0; row < 3; ++row) {
                const double ry = filesRowTop(row);
                if (y >= ry && y < ry + filesCellH) {
                    const int i = row * columns + col;
                    if (i < filesGridPage && first + i < int(results.size())) {
                        if (selected != first + i) select(first + i);
                        activate(false);
                    }
                    return;
                }
            }
            return;
        }
        double base = answer && y<chipTop() ? header : top();
        if (y<base+4) return;
        int i = int((y - base - 4) / rowHeight);
        if (grid()) {
            if (x<10 || x>=pill-10) return;
            i = int((y-header-4)/cellHeight)*columns + int((x-10)/cellWidth);
        }
        if (i < (grid() ? gridPage : page) && first + i < int(results.size())) {
            if (selected != first + i) select(first + i);
            activate(false);
        } else if (results.empty()) activate(false);
    }

    bool scroll(const ScrollEvent& e) override
    {
        if (form!=Form::None) return true;
        wheel += e.deltaY;
        if (std::abs(wheel) >= 25) {
            moveBy(int(wheel / 25));
            wheel = std::fmod(wheel, 25.);
        }
        return true;
    }

    void paint(Painter& p) override
    {
        const bool dark = Theme::current().darkMode;
        const Color ink = Color::rgb(dark ? 0xffffff : 0x15171a);
        const bool native = host.backgroundGlassAvailable();
        const bool capsules = usingCapsules();
        const Color washTop = Color::rgb(dark ? 0x1e2026 : (native ? 0xf8faff : 0xf0f5fa));
        const Color washBot = Color::rgb(dark ? 0x1e2026 : (native ? 0xedf3fa : 0xf0f5fa));
        p.fillPath(outline, LinearGradient::vertical({0, 0, pill, height},
            washTop.withAlpha(native ? (dark ? 0.34 : 0.68) : (dark ? 0.88 : 0.92)),
            washBot.withAlpha(native ? (dark ? 0.24 : 0.56) : (dark ? 0.82 : 0.86))));
        if (capsules) {
            constexpr double r = header * 0.5;
            elegant::paintCapsuleRim(p, {0, 0, bodyWidth, header}, r, dark);
            for (int i = 0; i < 4; ++i) {
                const double left = center(i) - r;
                if (left < bodyWidth + 1.0 && progress < 0.99)
                    continue;
                if (hovered == i + 1)
                    p.fillRoundedRect({left + 2, 2, header - 4, header - 4}, r - 2,
                                      ink.withAlpha(dark ? 0.12 : 0.08));
                elegant::paintCapsuleRim(p, {left, 0, header, header}, r, dark);
            }
        } else if (!native) {
            p.strokePath(outline, dark ? Color::rgb(0xffffff).withAlpha(0.18)
                                       : Color::rgb(0x15171a).withAlpha(0.14), 1.0);
        }
        if (form == Form::Params) {
            if (!paramActionIcon || !paramActionIcon->isVisible()) {
                // Original minimal rounded envelope glyph fallback when mail icon is absent from theme.
                const RectF box{18, 15, 28, 26};
                p.fillRoundedRect(box, 7, Color::rgb(0x2f80ed).withAlpha(0.92));
                Path env;
                env.addRoundedRect({23, 21, 18, 14}, 2.5, 2.5);
                env.moveTo(24, 22.5); env.lineTo(32, 29.0); env.lineTo(40, 22.5);
                Canvas2D ec(p);
                ec.save();
                ec.setStrokeColor({1.0, 1.0, 1.0, 0.96});
                ec.setLineWidth(1.6);
                ec.setLineCap(LineCap::Round);
                ec.setLineJoin(LineJoin::Round);
                ec.strokePath(env);
                ec.restore();
            }
        } else if (!mode) {
            Path lens;
            lens.addEllipse({21, 19, 15.5, 15.5});
            lens.moveTo(34.5, 32.5);
            lens.lineTo(40.5, 38.5);
            Canvas2D c(p);
            c.save();
            const Color lc = ink.withAlpha(dark ? 0.72 : 0.66);
            c.setStrokeColor({lc.r / 255.0, lc.g / 255.0, lc.b / 255.0, lc.a / 255.0});
            c.setLineWidth(2.0);
            c.setLineCap(LineCap::Round);
            c.strokePath(lens);
            c.restore();
        } else {
            elegant::drawModeIcon(p, mode - 1, {31.0, header * 0.5}, ink.withAlpha(0.82), 21.0);
        }
        if ((browsingApps() || browsingFiles()) && !looking && !capsules) {
            const RectF btn{pill - 46, (header - 26) * 0.5, 26, 26};
            p.strokeRoundedRect(btn, 13, ink.withAlpha(dark ? 0.30 : 0.24), 1.2);
            elegant::drawEllipsisIcon(p, {btn.x + 13, btn.y + 13}, ink.withAlpha(0.76), 1.0);
        }
        if (capsules || (height <= header + 0.5 && progress > 0.02)) {
            constexpr double r = header * 0.5;
            for (int i = 0; i < 4; ++i) {
                const double left = center(i) - r;
                if (left < bodyWidth + 1.0 && progress < 0.99)
                    continue;
                const double fade = progress >= 0.99 ? 1.0 : std::clamp((progress - 0.55) / 0.45, 0.0, 1.0);
                if (fade > 0.01) {
                    const double alpha = hovered == i + 1 ? 0.96 : 0.80;
                    elegant::drawModeIcon(p, i, {center(i), header * 0.5},
                                              ink.withAlpha(alpha * fade), 21.0);
                }
            }
        }
        if (hasChip() && form == Form::None) {
            const RectF cr = activeChipRect();
            p.fillRoundedRect(cr, 9.0, dark ? Color::rgb(0xffffff).withAlpha(0.16)
                                            : Color::rgb(0x000000).withAlpha(0.08));
        }
        const double clipR = capsules ? header * 0.5 : panelRadius();
        // Not through a Canvas2D: while one is open, the output scale applies twice
        // to what the painter draws.
        p.save();
        p.clipRoundedRect({0, 0, bodyWidth, height}, clipR,
                          !capsules && Theme::current().continuousCorners ? Corners::Continuous : Corners::Circular);
        if (height > curHeaderH())
            p.drawHorizontalLine(18, curHeaderH(), bodyWidth - 36, ink.withAlpha(.14));
        if (indexingLabel) {
            const bool showBar = indexingActive && !usingCapsules() && height > curHeaderH() + 4.0;
            indexingLabel->setVisible(showBar);
            if (showBar) {
                const double ratio = idxEstimated > 0
                    ? std::clamp(double(idxProcessed) / double(idxEstimated), 0.04, 1.0)
                    : 0.0;
                const std::string txt = idxEstimated > 0
                    ? format(tr("Indexing… {percent}%"), {{"percent", std::to_string(int(std::round(ratio * 100.0)))}})
                    : std::string(tr("Indexing…"));
                indexingLabel->setText(txt);
                indexingLabel->setGeometry({20.0, curHeaderH(), 124.0, indexBarH});
                indexingLabel->setColor(ink.withAlpha(0.76));
            }
        }
        if (indexingActive && !capsules && height > curHeaderH() + 4.0) {
            const double barY = curHeaderH();
            const Color barTrack = ink.withAlpha(0.14);
            const Color barFill = Color::rgb(dark ? 0x4a96ff : 0x43699a);
            p.drawHorizontalLine(18, barY + indexBarH, pill - 36, ink.withAlpha(0.10));
            const double ratio = idxEstimated > 0
                ? std::clamp(double(idxProcessed) / double(idxEstimated), 0.04, 1.0)
                : 0.0;
            const double trackX = 146.0;
            const double trackW = pill - trackX - 20.0;
            const double trackY = barY + (indexBarH - 8.0) * 0.5;
            p.fillRoundedRect({trackX, trackY, trackW, 8.0}, 4.0, barTrack);
            if (idxEstimated > 0) {
                p.fillRoundedRect({trackX, trackY, std::max(8.0, trackW * ratio), 8.0}, 4.0, barFill);
            } else {
                const double segW = trackW * 0.28;
                const double segX = trackX + (trackW - segW) * (0.5 - 0.5 * std::cos(idxPhase));
                p.fillRoundedRect({segX, trackY, segW, 8.0}, 4.0, barFill);
            }
        }
        if (showingWelcome) {
            const double idxY = indexingActive ? indexBarH : 0.0;
            const double startY = header + idxY + 42.0;
            const std::array<Color, 3> iconBg = {
                Color::rgb(0x2f80ed).withAlpha(0.22),
                Color::rgb(0x8e5cf6).withAlpha(0.22),
                Color::rgb(0x34a853).withAlpha(0.22),
            };
            const std::array<Color, 3> iconFg = {
                Color::rgb(dark ? 0x82b8ff : 0x1d65d6),
                Color::rgb(dark ? 0xc8adff : 0x6f42c1),
                Color::rgb(dark ? 0x7ee2a8 : 0x1f7a44),
            };
            for (int i = 0; i < 3; ++i) {
                const RectF box{132.0, startY + i * 74.0 + 4.0, 34.0, 34.0};
                p.fillRoundedRect(box, 9.0, iconBg[i]);
                if (i == 0) elegant::drawModeIcon(p, 0, {box.x + 17.0, box.y + 17.0}, iconFg[i], 19.0);
                else if (i == 1) elegant::drawModeIcon(p, 2, {box.x + 17.0, box.y + 17.0}, iconFg[i], 19.0);
                else {
                    Path l;
                    l.addEllipse({box.x + 10.0, box.y + 9.5, 11.5, 11.5});
                    l.moveTo(box.x + 20.0, box.y + 19.5); l.lineTo(box.x + 24.5, box.y + 24.0);
                    Canvas2D lc(p);
                    lc.save();
                    lc.setStrokeColor({iconFg[i].r / 255.0, iconFg[i].g / 255.0, iconFg[i].b / 255.0, 1.0});
                    lc.setLineWidth(1.8);
                    lc.setLineCap(LineCap::Round);
                    lc.strokePath(l);
                    lc.restore();
                }
            }
            const RectF cr = welcomeContinueRect();
            p.fillRoundedRect(cr, cr.height * 0.5, Color::rgb(0x2f80ed));
            elegant::paintCapsuleRim(p, cr, cr.height * 0.5, dark);
        } else if (form == Form::Params) {
            for (size_t i = 0; i < paramChipRects.size(); ++i) {
                const auto& r = paramChipRects[i];
                const bool active = int(i) == activeParam;
                p.fillRoundedRect(r, 8.0, dark ? Color::rgb(0xffffff).withAlpha(active ? 0.22 : 0.14)
                                                : Color::rgb(0xffffff).withAlpha(active ? 0.88 : 0.62));
                if (active) {
                    p.strokeRoundedRect({r.x + 0.5, r.y + 0.5, r.width - 1.0, r.height - 1.0}, 7.5,
                                        Color::rgb(0x2f80ed).withAlpha(dark ? 0.85 : 0.72), 1.5);
                }
            }
            for (size_t i = 0; i < paramSugRects.size(); ++i) {
                p.fillRoundedRect(paramSugRects[i], 10.0,
                                  i == 0 ? ink.withAlpha(dark ? 0.12 : 0.08)
                                         : ink.withAlpha(dark ? 0.05 : 0.03));
            }
        } else if (filtered()) {
            for (size_t i=0; i<facets.size(); ++i)
                p.fillRoundedRect({chipLeft()+3+i*chipWidth(),chipTop()+6,chipWidth()-6,27},10,
                                  facets[i]["key"].toString()==facet ? Color::rgb(0x087df6).withAlpha(.26) :
                                  Color::rgb(0xffffff).withAlpha(.29));
        }
        if (filesGrid() && !looking) {
            const auto rects = filesChipRects();
            for (size_t i = 0; i < rects.size(); ++i) {
                const bool active = suggestedFileApps[i]["app_id"].toString() == activeFileAppId;
                const Color fill = active
                    ? Color::rgb(0x2f80ed).withAlpha(dark ? 0.42 : 0.26)
                    : (dark ? Color::rgb(0xffffff).withAlpha(0.14) : Color::rgb(0xffffff).withAlpha(0.62));
                p.fillRoundedRect(rects[i], rects[i].height * 0.5, fill);
                if (active) {
                    p.strokeRoundedRect({rects[i].x + 0.5, rects[i].y + 0.5,
                                         rects[i].width - 1.0, rects[i].height - 1.0},
                                        (rects[i].height - 1.0) * 0.5,
                                        Color::rgb(0x2f80ed).withAlpha(dark ? 0.72 : 0.55), 1.2);
                }
            }
            if (filesSplit())
                p.drawHorizontalLine(18, filesDividerY(), pill - 36, ink.withAlpha(.14));
        }
        if (grouped() && catalog.overview() && !looking)
            for (int i=1; i<catalog.visibleLines(); ++i)
                p.drawHorizontalLine(20,header+i*sectionHeight,pill-40,ink.withAlpha(.12));
        if (!showingWelcome && !looking && form==Form::None && !results.empty() && (!anyGrid() || navigated)) {
            int i = grouped() ? catalog.slot() : selected-first;
            RectF selection = filesGrid() ? RectF{12 + (i % columns) * cellWidth, filesRowTop(i / columns), cellWidth - 4, filesCellH - 4}
                            : grid() ? RectF{12+i%columns*cellWidth,rowTop(i),cellWidth-4,cellHeight}
                                     : RectF{9,rowTop(i),pill-18,rowHeight};
            p.fillRoundedRect(selection, filesGrid() ? 12 : 17, navigated ? Color::rgb(0x087df6) : ink.withAlpha(.10));
        }
        p.restore();
    }

    void syncGlassMaterial(bool capsules)
    {
        const bool dark = Theme::current().darkMode;
        const GlassMaterial material = elegant::buildGlassMaterial(
            dark, glassTint, glass.followDock, glass.blur, capsules ? 0.0 : 1.0);
        if (!appliedGlass || !(*appliedGlass == material)) {
            appliedGlass = material;
            host.setBackgroundGlass(material);
        }
    }

    void applyGlassMaterial()
    {
        glassTint = glass.tintAmount();
        appliedGlass.reset();
        syncGlassMaterial(usingCapsules());
    }

    elegant::GlassSettings glass;
    double glassTint = 0.5;
    std::optional<GlassMaterial> appliedGlass;
    motion::Spring seen{1};

public:
    Panel(Window& w, int& serial, History& recent, std::function<void()> close)
        : host(w), history(recent), generation(serial), closePanel(std::move(close)), frames(&w)
    {
        host.setBackgroundColor(Color{0,0,0,0});
        host.setUserResizable(false);
        host.setSkipTaskbar(true);
        host.setLevel(WindowLevel::AboveDock);
        host.setResizeAroundCenter(false);
        glass = elegant::readGlassSettings();
        applyGlassMaterial();
        frames.advance = [this](double dt) {
            bool moving = expansion.step(dt);
            cues->show(target > header, mode + 8 * int(form) + 64 * int(looking) + 128 * int(showingWelcome));
            if (seen.x != seen.target) {
                moving |= seen.step(dt, .002);
                host.setOpacity(std::clamp(seen.x, 0., 1.));
            }
            moving |= buttons.step(dt, .001);
            if (indexingActive && idxEstimated <= 0) {
                idxPhase = std::fmod(idxPhase + dt * 3.0, M_PI * 2.0);
                moving = true;
            }
            progress = std::clamp(buttons.x, 0., 1.);
            shape(std::max(header, std::round(expansion.x)));
            preview();
            return moving;
        };
        debounce.setSingleShot(true);
        debounce.onTimeout = [this] {
            Json::Object req{{"op","query"}, {"id",generation}, {"mode",mode},
                             {"text", chipPrefix + field->text()}, {"filter",facet}};
            if (mode == 2 && field->text().empty() && !hasChip() && !activeMimeFilter.empty()) {
                Json::Array mimes;
                for (const std::string& m : activeMimeFilter)
                    mimes.push_back(m);
                req.emplace_back("mime_filter", std::move(mimes));
            }
            send(std::move(req));
        };
        indexPollTimer.setSingleShot(true);
        indexPollTimer.onTimeout = [this] {
            if (visible && Application::instance()
                && Application::instance()->platform() == Application::Platform::Wayland) {
                send({{"op", "status"}});
            }
        };
        thumbTimer.setSingleShot(true);
        thumbTimer.onTimeout = [this] {
            if (visible && thumbRetries < 8) {
                ++thumbRetries;
                requestThumbs();
            }
        };
        field = child<Field>({56, 0, pillRestWidth - 74, header});
        field->placer = [this] { return placer; };
        field->setFrameVisible(false);
        field->setTextMargins(0, 0);
        field->setMaximumLength(1024);
        field->setFontSize(21);
        field->setCaretWidth(2);
        field->handle = [this](auto& e) { return keyDown(e); };
        field->onComposed = [this] { ghost->setOpacity(field->preedit().empty() ? 1.0 : 0.0); };
        field->showPath = [this](bool down) {
            if (down==pathHeld) return;
            pathHeld=down;
            if (!looking && form==Form::None && !results.empty() && results[selected]["path"].isString())
                refresh();
        };
        field->onTextEdited = [this] {
            if (form == Form::Params) {
                if (activeParam >= 0 && size_t(activeParam) < actionParams.size())
                    actionParams[size_t(activeParam)].value = field->text();
                confirming = false;
                paramNote.clear();
                layoutParamsForm();
                return;
            }
            if (form != Form::None) return;
            if (field->text() == "?" && mode == 0 && !hasChip()) {
                openHelpOverlay();
                return;
            }
            if (showingWelcome) {
                showingWelcome = false;
                if (field->text() != "?") {
                    recalled = -1;
                    tryConsumeTypedFilter();
                    search();
                }
                return;
            }
            recalled = -1;
            tryConsumeTypedFilter();
            search();
        };
        measure.setFontSize(21);
        ghost = label({}, 21);
        chipPillLabel = label({56, 14, 96, 28}, 14.5, 550);
        chipPillLabel->setTextAlignment(Label::TextAlignment::Center);
        chipPillLabel->setVisible(false);
        const std::array<const char*, 3> wTitles = {
            trNoop("Browse by mode"),
            trNoop("Actions and quick keys"),
            trNoop("Filter and recent searches"),
        };
        const std::array<const char*, 3> wDescs = {
            trNoop("Ctrl+1 Applications   ·   Ctrl+2 Files\nCtrl+3 Actions   ·   Ctrl+4 Clipboard"),
            trNoop("Run actions, and use Ctrl+K to set\nquick keys right from the search."),
            trNoop("/ to filter by type   ·   ↑ for the history\nCtrl+Y for a quick preview of files."),
        };
        for (int i = 0; i < 3; ++i) {
            welcomeTitles[i] = label({}, 14.5, 600);
            welcomeTitles[i]->setText(tr(wTitles[i]));
            welcomeTitles[i]->setVisible(false);
            welcomeDescs[i] = label({}, 12.5, 400);
            welcomeDescs[i]->setWrap(true);
            welcomeDescs[i]->setMaximumLineCount(2);
            welcomeDescs[i]->setVerticallyCentered(false);
            welcomeDescs[i]->setText(tr(wDescs[i]));
            welcomeDescs[i]->setVisible(false);
        }
        welcomePrivacy = label({}, 11.5, 400);
        welcomePrivacy->setWrap(true);
        welcomePrivacy->setMaximumLineCount(3);
        welcomePrivacy->setTextAlignment(Label::TextAlignment::Center);
        welcomePrivacy->setText(tr("Your searches, index and usage stay on this computer. Web search and the online dictionary "
                                  "only use the network when you ask."));
        welcomePrivacy->setVisible(false);
        welcomePrefsBtn = label({}, 12.5, 500);
        welcomePrefsBtn->setText(tr("Search Preferences"));
        welcomePrefsBtn->setVisible(false);
        welcomeContinueBtn = label({}, 13.0, 600);
        welcomeContinueBtn->setTextAlignment(Label::TextAlignment::Center);
        welcomeContinueBtn->setText(tr("Continue"));
        welcomeContinueBtn->setVisible(false);
        indexingLabel = label({20.0, header, 100.0, indexBarH}, 11.5, 500);
        indexingLabel->setVisible(false);
        paramActionIcon = child<ThemeIcon>({18, 14, 28, 28});
        paramActionIcon->setVisible(false);
        for (int i = 0; i < 4; ++i) {
            paramPrefixLbls[i] = label({}, 14.5, 500);
            paramPrefixLbls[i]->setVisible(false);
            paramChipLbls[i] = label({}, 14.5, 450);
            paramChipLbls[i]->setTextAlignment(Label::TextAlignment::Center);
            paramChipLbls[i]->setElide(Label::Elide::Right);
            paramChipLbls[i]->setVisible(false);
            paramSugLbls[i] = label({}, 13.5, 500);
            paramSugLbls[i]->setElide(Label::Elide::Right);
            paramSugLbls[i]->setVisible(false);
        }
        shortcut = label({pillRestWidth - 72, 0, 56, header}, 12.5, 550);
        shortcut->setTextAlignment(Label::TextAlignment::Right);
        shortcut->setVisible(false);
        content=child<View>({0,0,pill,header});
        content->setClipsChildren(true);
        content->setChildClipRadius(header/2);
        status = label({28,header,pill-56,54},16);
        for (auto& chip : chips) {
            chip=label({},14,500);
            chip->setTextAlignment(Label::TextAlignment::Center);
        }
        for (auto& chip : appChips) {
            chip = label({}, 12.5, 500);
            chip->setTextAlignment(Label::TextAlignment::Center);
            chip->setElide(Label::Elide::Right);
            chip->setVisible(false);
        }
        filesSugHeading = label({20, header + filesStripH, pill - 40, filesSecH - 4}, 13.5, 600);
        filesSugHeading->setText(tr("Suggestions"));
        filesSugHeading->setVisible(false);
        filesRecHeading = label({20, header + filesStripH + filesSecH + filesCellH + 12, pill - 40, filesSecH - 4}, 13.5, 600);
        filesRecHeading->setText(tr("Recent"));
        filesRecHeading->setVisible(false);
        for (int i=0; i<3; ++i) {
            double y=header+sectionHeight*i;
            headings[i]=label({20,y,440,sectionTitle},15,550);
            links[i]=label({pill-150,y,130,sectionTitle},13);
            links[i]->setTextAlignment(Label::TextAlignment::Right);
        }
        previewTitle=label({24,66,592,32},19,600);
        previewBody=label({24,104,592,290},15);
        previewBody->setWrap(true);
        previewBody->setVerticallyCentered(false);
        previewHelp=label({24,402,592,26},13);
        previewHelp->setText(tr("↑ ↓  Navigate       Esc  Back       Ctrl+C  Copy       Enter  Open"));
        picture=child<ImageView>({24,102,592,244});
        picture->setFillMode(ImageView::FillMode::PreserveAspectFit);
        picture->setSourceSize({592,244});
        picture->setAutoTransform(true);
        for (int i = 0; i < gridPage; ++i) {
            double y = header + 4 + i*rowHeight;
            auto* wrap = child<ThumbFrame>({20, y + 8.5, listThumbSize, listThumbSize});
            wrap->setClipsChildren(true);
            wrap->setChildClipRadius(6.0);
            wrap->setVisible(false);
            auto imgView = std::make_unique<ImageView>();
            auto* imgPtr = imgView.get();
            imgPtr->setGeometry({0, 0, listThumbSize, listThumbSize});
            imgPtr->setFillMode(ImageView::FillMode::PreserveAspectFit);
            imgPtr->setSourceSize({76, 76});
            imgPtr->setAutoTransform(true);
            imgPtr->setVisible(false);
            wrap->addChild(std::move(imgView));
            auto* ico = child<ThemeIcon>({20, y + 8.5, listThumbSize, listThumbSize});
            auto* oWrap = child<BadgeWrap>({20 + listThumbSize - 13, y + 8.5 + listThumbSize - 13,
                                            ownerBadgeSize + 2, ownerBadgeSize + 2});
            oWrap->setVisible(false);
            auto oIcoView = std::make_unique<ThemeIcon>();
            auto* oIcoPtr = oIcoView.get();
            oIcoPtr->setGeometry({2, 2, ownerBadgeSize - 2, ownerBadgeSize - 2});
            oIcoPtr->setSize(static_cast<int>(ownerBadgeSize - 2));
            oIcoPtr->setVisible(false);
            oWrap->addChild(std::move(oIcoView));
            auto* titleLbl = label({69, y + 7, pill - 102, 22}, 15, 550);
            auto* detailLbl = label({69, y + 29, pill - 102, 18}, 12.5);
            detailLbl->setElide(Label::Elide::Right);
            titleLbl->setElide(Label::Elide::Right);
            rows[i] = {wrap, imgPtr, ico, oWrap, oIcoPtr, titleLbl, detailLbl, {}};
        }
        shape(header);
    }

    void receive(const Json& msg) override
    {
        auto op = msg["op"].toString();
        if (op == "form") {
            if (!submitting || msg["id"].toInt()!=generation) return;
            submitting=false;
            auto error=msg["error"].toString();
            if (!error.empty()) {
                if (form==Form::Params) { paramNote=error; layoutParamsForm(); }
                else status->setText(error);
            } else if (form==Form::Alias) finishForm();
            else dismiss();
        } else if (op == "form_progress") {
            if (!submitting || form!=Form::Params || msg["id"].toInt()!=generation) return;
            const auto text=msg["message"].toString();
            paramNote=format(tr("{message}  ·  Esc cancels"), {{"message", text.empty() ? std::string(tr("Running…")) : text}});
            layoutParamsForm();
        } else if (op == "preview") {
            if (!looking || msg["id"].toInt()!=generation || msg["index"].toInt()!=selected) return;
            bool image = msg["image"].toBool();
            picture->setVisible(image);
            previewBody->setGeometry(image ? RectF{24,352,592,46} : RectF{24,104,592,290});
            previewBody->setMaximumLineCount(image ? 2 : 14);
            previewBody->setText(msg["body"].toString());
        } else if (op == "preview_pixels") {
            const auto file=msg["file"].toString();
            if (!looking || msg["id"].toInt()!=generation || msg["index"].toInt()!=selected)
                discardPreviewPixels(file);
            else
                showPreviewPixels(*picture,file,host.scale());
        } else if (op == "results") {
            if (!visible || msg["id"].toInt() != generation) return;
            pending = false;
            results = msg["rows"].toArray();
            if (msg["filters"].isArray()) {
                facets=msg["filters"].toArray();
                if (facets.size()>chips.size()) facets.resize(chips.size());
            }
            answer=msg["answer"].toBool();
            if (browsingApps()) {
                catalog.load(msg["sections"],results.size());
                if (grouped()) selected=catalog.current();
            }
            if (msg["suggested_apps"].isArray())
                suggestedFileApps = msg["suggested_apps"].toArray();
            thumbRetries = 0;
            refresh();
            requestThumbs();
        } else if (op == "thumbs") {
            if (!visible || msg["id"].toInt() != generation) return;
            bool added = false;
            if (msg["items"].isObject()) {
                for (const auto& [src, dst] : msg["items"].toObject()) {
                    if (!dst.isString() || dst.toString().empty()) continue;
                    if (thumbPaths.size() > 256) thumbPaths.clear();
                    if (thumbPaths.emplace(src, dst.toString()).second)
                        added = true;
                }
            }
            if (added) refresh();
            if (msg["pending"].toInt(0) > 0 && thumbRetries < 8)
                thumbTimer.start(220ms);
        } else if (op == "index_status") {
            const bool running = msg["indexing"].toBool();
            idxProcessed = msg["processed"].toInt(0);
            idxEstimated = std::max<int64_t>(msg["estimated_total"].toInt(0), msg["total_files"].toInt(0));
            const bool wasActive = indexingActive;
            indexingActive = running;
            if (running && usingCapsules())
                morph(0.0);
            if (running) {
                frames.start();
                if (visible && Application::instance()
                    && Application::instance()->platform() == Application::Platform::Wayland) {
                    indexPollTimer.start(320ms);
                }
            } else {
                indexPollTimer.stop();
            }
            if (wasActive != running || running)
                refresh();
        } else if (op == "preview_params") {
            if (msg["params"].isArray()) {
                progress = endProgress = 0.0;
                buttons = motion::Spring(0.0);
                enterParamsForm(msg["params"], msg["argument"].toString());
                if (msg["values"].isObject()) {
                    for (size_t i = 0; i < actionParams.size(); ++i) {
                        const auto& id = actionParams[i].id;
                        if (msg["values"].contains(id) && msg["values"][id].isString())
                            actionParams[i].value = msg["values"][id].toString();
                    }
                    if (msg.contains("active_index"))
                        activeParam = std::clamp<int>(msg["active_index"].toInt(), 0, int(actionParams.size()) - 1);
                    field->setText(actionParams[size_t(activeParam)].value);
                    layoutParamsForm();
                }
            }
        } else if (op == "clear_history") {
            history.clear();
            recalled = -1;
        } else if (op == "reload_config") {
            glass.update(msg);
            if (msg.contains("apps_view_mode") && msg["apps_view_mode"].isString())
                listApps = msg["apps_view_mode"].toString() == "list";
            applyGlassMaterial();
            refresh();
        } else if (op == "close") {
            dismiss();
        } else if (op == "show" || op == "toggle") {
            if (visible && op == "toggle") { dismiss(); return; }
            glass.update(msg);
            if (msg.contains("apps_view_mode") && msg["apps_view_mode"].isString())
                listApps = msg["apps_view_mode"].toString() == "list";
            if (msg["history"].isArray()) {
                history.clear();
                for (const auto& entry : msg["history"].toArray()) {
                    if (entry.isString()) history.push_back(entry.toString());
                }
            }
            applyGlassMaterial();
            visible = true;
            form = Form::None;
            submitting = false;
            recalled = -1;
            showingWelcome = false;
            clearFilterChip(false);
            activeFileAppId.clear();
            activeMimeFilter.clear();
            suggestedFileApps.clear();
            const std::string initText = msg["text"].toString();
            const int initMode = std::clamp<int>(msg["mode"].toInt(), 0, 4);
            field->setText(initText);
            const bool wantWelcome = msg.contains("welcome_seen") && !msg["welcome_seen"].toBool()
                && initMode == 0 && initText.empty();
            if (wantWelcome) {
                mode = 0;
                progress = endProgress = 0.0;
                buttons = motion::Spring(0.0);
                openHelpOverlay();
            } else if (!initMode && initText.empty()) {
                progress = endProgress = 1.0;
                buttons = motion::Spring(1.0);
                expansion = motion::Spring(header);
                target = header;
                shape(header);
                mode = 0;
                switchMode(0);
            } else {
                progress = endProgress = 0.0;
                buttons = motion::Spring(0.0);
                mode = initMode;
                tryConsumeTypedFilter();
                mode = hasChip() ? 0 : initMode;
                shape(height);
                field->setFocus();
                search();
            }
            if (Application::instance()
                && Application::instance()->platform() == Application::Platform::Wayland) {
                send({{"op", "status"}});
            }
            placer->onReady = [this] {
                seen.aim(1, {30, 1});
                frames.start();
            };
            placer->fit({0, 0, pill, target});
            placer->open({0, 0, pill, header}, {pill, height});
            if (!placer->isReady()) {
                seen = motion::Spring(0);
                host.setOpacity(0);
            }
            host.show();
            field->setFocus();
        }
    }

    void lostFocus() override { dismiss(); }
    void pointerMove(const PointerEvent& e) override { placer->move(mapToWindow(e.position)); }
    void pointerRelease(const PointerEvent&) override { placer->release(); }
    void preview()
    {
        auto point = host.pointerPosition();
        int next = host.pointerInside() ? buttonAt(point.x,point.y) : 0;
        if (next == hovered) return;
        hovered = next;
        field->setPlaceholder(hovered==4 ? tr("History") : tr(hints[hovered ? hovered : mode]));
        shortcut->setVisible(hovered!=0);
        if (hovered) shortcut->setText("Ctrl+"+std::to_string(hovered));
        const bool capsules = usingCapsules();
        const double rightReserve = capsules ? (hovered ? 70.0 : 18.0) : (browsingApps() ? 67.0 : 25.0);
        field->setGeometry({56, 0, std::max(80.0, bodyWidth - 56.0 - rightReserve), header});
        requestPaint();
    }
    void motion(bool) override
    {
        preview();
    }
    bool isOpen() const override { return visible; }
};
} // namespace

// Offscreen snapshot mode (--render-states <dir>): deterministically renders
// empty, menu, typing, list and grid states as transparent RGBA PNGs so they
// can be checked against docs/VISUAL.md and compared side-by-side
// with the reference frames.
int renderStates(const std::string& outputDir, const std::string& style, bool glassAvailable)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(outputDir, ec);
    Theme::setCurrent(Theme::dark());
    if (glassAvailable)
        TestInput::setGlassAvailable(true);

    // Made-up data, to compare the two languages side by side.
    const bool portuguese = search_core::ui_language() == "pt_BR";
    const auto sample = [portuguese](const char* english, const char* translated) {
        return std::string(portuguese ? translated : english);
    };

    int serial = 0;
    History history;
    std::unique_ptr<Window> window;
    std::unique_ptr<Placer> placer; // goes before its window
    Cues cues;
    OverlayPanel* view = nullptr;
    auto loop = base::EventLoop::current();
    auto release = [&] {
        if (view && !view->isOpen()) {
            view = nullptr;
            placer.reset();
            window.reset();
        }
    };
    auto create = [&] {
        view = nullptr;
        placer.reset();
        window = std::make_unique<Window>();
        placer = std::make_unique<Placer>(*window, PlaceSettings{}, RectF{0, 0, 2560, 1440});
        std::unique_ptr<OverlayPanel> panel;
        if (style == "golden-gate")
            panel = std::make_unique<ElegantPanel>(*window, serial, history, [&] { loop->post(release); });
        else
            panel = std::make_unique<Panel>(*window, serial, history, [&] { loop->post(release); });
        view = panel.get();
        view->placer = placer.get();
        view->cues = &cues;
        window->setContentView(std::move(panel));
    };

    auto capture = [&](const std::string& name, int64_t timeNs) {
        auto* gg = dynamic_cast<ElegantPanel*>(view);
        auto frame = gg ? gg->grabComposite(timeNs) : window->grab(timeNs);
        const std::string path = (fs::path(outputDir) / (name + ".png")).string();
        const bool saved = frame.savePng(path);
        Json::Object report{
            {"state", name},
            {"style", style},
            {"width", frame.width()},
            {"height", frame.height()},
            {"path", path},
            {"saved", saved},
        };
        send(std::move(report));
        return saved;
    };

    auto makeRow = [](const std::string& title, const std::string& detail,
                      const std::string& icon, bool isAction = false,
                      const std::string& alias = "", const std::string& section = "") {
        Json::Object o{
            {"title", title},
            {"detail", detail},
            {"icon", icon},
            {"fallback", isAction ? "preferences-system" : "application-x-executable"},
        };
        if (isAction) {
            o.emplace_back("action", true);
            o.emplace_back("alias", alias);
        }
        if (!section.empty())
            o.emplace_back("section", section);
        return Json::object(std::move(o));
    };

    bool ok = true;

    // 1. Vazio (empty pill, glowing caret, placeholder).
    create();
    view->receive(Json::object({{"op", "show"}, {"mode", 0}, {"text", ""}}));
    TestInput::setKeyboardFocus(*window, true);
    if (auto* gg = dynamic_cast<ElegantPanel*>(view)) gg->grabComposite(0); else window->grab(0);
    ok = capture("empty", 150000000LL) && ok;

    // 2. Menu (4 detached quick mode rows).
    if (auto* gg = dynamic_cast<ElegantPanel*>(view)) {
        gg->setQuickMenuVisible(true);
        gg->grabComposite(200000000LL);
        ok = capture("menu", 550000000LL) && ok;
    } else {
        TestInput::movePointer(*window, {120, 28});
        TestInput::movePointer(*window, {160, 28});
        window->grab(200000000LL);
        ok = capture("menu", 550000000LL) && ok;
    }

    // 3. Digitando (sample("new rem", "novo lemb") em português, formato V1 f_0010).
    create();
    view->receive(Json::object({{"op", "show"}, {"mode", 3}, {"text", sample("new rem", "novo lemb")}}));
    TestInput::setKeyboardFocus(*window, true);
    Json::Array typingRows{
        makeRow(sample("New reminder", "Novo lembrete"), sample("Shortcuts", "Atalhos"), "cutefish-clock", true),
        makeRow(sample("New reminder", "Novo lembrete"), sample("Reminders", "Lembretes"), "preferences-desktop-notification", true),
    };
    view->receive(Json::object({{"op", "results"}, {"id", serial}, {"rows", typingRows}}));
    if (auto* gg = dynamic_cast<ElegantPanel*>(view)) gg->grabComposite(600000000LL); else window->grab(600000000LL);
    ok = capture("typing", 950000000LL) && ok;

    // 4. Lista (Ações agrupadas com badges "Tecla rápida" + barra de rolagem, V2).
    create();
    view->receive(Json::object({{"op", "show"}, {"mode", 3}, {"text", ""}}));
    TestInput::setKeyboardFocus(*window, true);
    Json::Array listRows{
        makeRow(sample("Send message", "Enviar mensagem"), sample("Messages", "Mensagens"), "preferences-desktop-notification", true, "", sample("Suggestions", "Sugestões")),
        makeRow(sample("Start timer", "Iniciar timer"), sample("Clock", "Relógio"), "cutefish-clock", true, "", sample("Suggestions", "Sugestões")),
        makeRow(sample("Create note", "Criar nota"), sample("Notes", "Notas"), "text-editor", true, "", sample("Suggestions", "Sugestões")),
        makeRow(sample("Send email", "Enviar e-mail"), sample("Email", "E-mail"), "preferences-system-network", true, "", sample("Suggestions", "Sugestões")),
        makeRow(sample("New event", "Novo evento"), sample("Calendar", "Calendário"), "office-calendar", true, "", sample("Suggestions", "Sugestões")),
        makeRow(sample("Open settings", "Abrir ajustes"), sample("System", "Sistema"), "preferences-system", true, "", sample("System", "Sistema")),
        makeRow(sample("Empty trash", "Esvaziar lixeira"), sample("Files", "Arquivos"), "system-file-manager", true, "", sample("System", "Sistema")),
        makeRow(sample("Lock screen", "Bloquear tela"), sample("Session", "Sessão"), "system-lock-screen", true, "", sample("System", "Sistema")),
        makeRow(sample("Restart", "Reiniciar"), sample("Session", "Sessão"), "preferences-desktop-screensaver", true, "", sample("System", "Sistema")),
    };
    view->receive(Json::object({{"op", "results"}, {"id", serial}, {"rows", listRows}}));
    if (auto* gg = dynamic_cast<ElegantPanel*>(view)) gg->grabComposite(1000000000LL); else window->grab(1000000000LL);
    ok = capture("list", 1350000000LL) && ok;

    // 5. Grade (7 colunas com faixa de categorias e divisor abaixo da linha 1, V2).
    create();
    view->receive(Json::object({{"op", "show"}, {"mode", 1}, {"text", ""}}));
    TestInput::setKeyboardFocus(*window, true);
    const std::vector<std::pair<std::string, std::string>> sampleApps = {
        {"Firefox", "firefox"}, {sample("Files", "Arquivos"), "system-file-manager"}, {sample("Videos", "Vídeos"), "cutefish-videoplayer"},
        {sample("Music", "Música"), "cutefish-music"}, {sample("Settings", "Ajustes"), "preferences-system"}, {sample("Recorder", "Gravador"), "cutefish-voice-memos"},
        {sample("Preview", "Prévia"), "cutefish-preview"},
        {sample("Calculator", "Calculadora"), "cutefish-calculator"}, {sample("Calendar", "Calendário"), "office-calendar"}, {sample("Clock", "Relógio"), "cutefish-clock"},
        {sample("Notes", "Notas"), "text-editor"}, {sample("Documents", "Documentos"), "folder-documents"}, {"PDF", "application-pdf"},
        {"Downloads", "folder-download"},
        {sample("Camera", "Câmera"), "camera-photo"}, {sample("Photos", "Fotos"), "folder-images"}, {sample("Capture", "Captura"), "cutefish-screenshot"},
        {sample("Colors", "Cores"), "preferences-color"}, {sample("Display", "Tela"), "preferences-desktop-display"}, {sample("Fonts", "Fontes"), "preferences-desktop-font"},
        {"Chromium", "chromium"},
        {"Terminal", "utilities-terminal"}, {sample("Monitor", "Monitor"), "utilities-system-monitor"}, {sample("Disks", "Discos"), "gnome-disks"},
        {"Bluetooth", "bluetooth"}, {sample("Network", "Rede"), "preferences-system-network"}, {sample("Printer", "Impressora"), "printer"},
        {sample("Help", "Ajuda"), "help-browser"},
    };
    Json::Array gridRows;
    for (const auto& [name, icon] : sampleApps)
        gridRows.push_back(makeRow(name, "", icon));
    auto makeSec = [](const std::string& title, std::initializer_list<int> ids) {
        Json::Array items;
        for (int id : ids)
            items.push_back(id);
        Json::Object section{{"title", title}, {"items", items}};
        if (ids.begin() != ids.end() && *ids.begin() == 0)
            section.emplace_back("suggested", true);
        return Json::object(std::move(section));
    };
    Json::Array sections{
        makeSec(sample("Suggestions", "Sugestões"), {0, 1, 2, 3, 4, 5, 6}),
        makeSec(sample("Utilities", "Utilitários"), {21, 22, 23, 24, 25}),
        makeSec(sample("Productivity", "Produtividade"), {7, 8, 9, 10, 11, 12, 13}),
        makeSec(sample("Creativity", "Criatividade"), {14, 15, 16, 17, 18, 19, 20}),
        makeSec(sample("Other", "Outros"), {26, 27}),
    };
    view->receive(Json::object({{"op", "results"}, {"id", serial}, {"rows", gridRows}, {"sections", sections}}));
    if (auto* gg = dynamic_cast<ElegantPanel*>(view)) gg->grabComposite(1400000000LL); else window->grab(1400000000LL);
    ok = capture("grid", 1800000000LL) && ok;

    // 6. Área de transferência (+16,5 px vs Ações com botão circular de copiar, V0).
    create();
    view->receive(Json::object({{"op", "show"}, {"mode", 4}, {"text", ""}}));
    TestInput::setKeyboardFocus(*window, true);
    Json::Array clipRows{
        makeRow(sample("4 items", "4 itens"), sample("Copied at 12:00 PM", "Copiado às 12:00"), "system-file-manager"),
        makeRow(sample("report_2026.pdf", "relatorio_2026.pdf"), sample("PDF document · Copied at 11:50 AM", "Documento PDF · Copiado às 11:50"), "application-pdf"),
        makeRow(sample("screenshot.png", "captura_tela.png"), sample("PNG image · Copied at 11:49 AM", "Imagem PNG · Copiado às 11:49"), "image-x-generic"),
        makeRow("https://example.org", sample("Link · Copied at 11:48 AM", "Link · Copiado às 11:48"), "text-html"),
        makeRow(sample("2 items", "2 itens"), sample("Copied at 11:47 AM", "Copiado às 11:47"), "system-file-manager"),
        makeRow(sample("Meeting notes", "Anotações da reunião"), sample("Text · Copied at 11:46 AM", "Texto · Copiado às 11:46"), "text-plain"),
        makeRow(sample("C++ code snippet", "Trecho de código C++"), sample("Text · Copied at 11:45 AM", "Texto · Copiado às 11:45"), "text-x-c++src"),
        makeRow(sample("Saved address", "Endereço salvo"), sample("Text · Copied at 11:44 AM", "Texto · Copiado às 11:44"), "text-plain"),
    };
    view->receive(Json::object({{"op", "results"}, {"id", serial}, {"rows", clipRows}}));
    if (auto* gg = dynamic_cast<ElegantPanel*>(view)) gg->grabComposite(1850000000LL); else window->grab(1850000000LL);
    ok = capture("clipboard", 2250000000LL) && ok;

    // 7. Help, opened with "?".
    create();
    view->receive(Json::object({{"op", "show"}, {"mode", 0}, {"text", ""}}));
    TestInput::setKeyboardFocus(*window, true);
    window->grab(2300000000LL);
    TestInput::typeKey(*window, '?', 0, "?");
    if (auto* gg = dynamic_cast<ElegantPanel*>(view)) gg->grabComposite(2350000000LL); else window->grab(2350000000LL);
    ok = capture("help", 2900000000LL) && ok;

    if (style == "golden-gate") {
        create();
        view->receive(Json::object({{"op","show"}, {"text",sample("How is the weather?", "Como vai o tempo?")}, {"simulate_answers",true}}));
        TestInput::setKeyboardFocus(*window, true);
        window->grab(3000000000LL);
        ok = capture("question", 3500000000LL) && ok;
        TestInput::typeKey(*window, key::Return);
        window->grab(3600000000LL);
        ok = capture("working", 4300000000LL) && ok;
        ok = capture("searching", 5800000000LL) && ok;
        ok = capture("response", 9100000000LL) && ok;
    }
    window.reset();
    return ok ? 0 : 1;
}

std::string normalizeStyle(std::string_view raw)
{
    return raw == "classic" ? "classic" : "golden-gate";
}

void prewarmOffscreen(Application& app)
{
    // Windowless pre-warm: never creates an xdg_toplevel/wl_surface, so it
    // cannot steal keyboard focus, appear in Alt-Tab, or trigger compositor
    // open animations. Warms fonts plus EGL/GLES driver and Skia's GPU context
    // via a small offscreen pbuffer (or surfaceless context if unavailable).
    (void)app.text();
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (dpy == EGL_NO_DISPLAY)
        return;
    EGLint major = 0, minor = 0;
    if (!eglInitialize(dpy, &major, &minor))
        return;
    eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint cfgAttribs[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE,
    };
    EGLConfig cfg = nullptr;
    EGLint num = 0;
    EGLSurface surf = EGL_NO_SURFACE;
    if (eglChooseConfig(dpy, cfgAttribs, &cfg, 1, &num) && num > 0) {
        const EGLint pbufAttribs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        surf = eglCreatePbufferSurface(dpy, cfg, pbufAttribs);
    } else {
        const EGLint anyAttribs[] = {
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
            EGL_NONE,
        };
        eglChooseConfig(dpy, anyAttribs, &cfg, 1, &num);
    }
    if (cfg && num > 0) {
        const EGLint ctxAttribs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
        EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttribs);
        if (ctx != EGL_NO_CONTEXT) {
            if (eglMakeCurrent(dpy, surf, surf, ctx)) {
                auto gpu = EmbeddedGpu::createForCurrentContext();
                if (surf != EGL_NO_SURFACE) {
                    glViewport(0, 0, 16, 16);
                    glClearColor(0.f, 0.f, 0.f, 0.f);
                    glClear(GL_COLOR_BUFFER_BIT);
                    glFlush();
                }
                gpu.reset();
                eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            }
            eglDestroyContext(dpy, ctx);
        }
    }
    if (surf != EGL_NO_SURFACE)
        eglDestroySurface(dpy, surf);
    eglTerminate(dpy);
}

int main(int argc, char** argv)
{
    bool test = false;
    bool glassAvailable = false;
    double testWidth = 2560, testHeight = 1440, testScale = 1;
    std::string defaultStyle = "golden-gate";
    std::string renderDir;
    std::string language = search_core::kSystemLanguage;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--headless") {
            test = true;
        } else if (test && arg == "--screen-width" && i+1 < argc) {
            testWidth = std::clamp(std::atof(argv[++i]), 640., 7680.);
        } else if (test && arg == "--screen-height" && i+1 < argc) {
            testHeight = std::clamp(std::atof(argv[++i]), 480., 4320.);
        } else if (test && arg == "--scale" && i+1 < argc) {
            testScale = std::clamp(std::atof(argv[++i]), 1., 4.);
        } else if (arg == "--glass-available") {
            glassAvailable = true;
        } else if (arg == "--style" && i + 1 < argc) {
            defaultStyle = normalizeStyle(argv[++i]);
        } else if (arg == "--language" && i + 1 < argc) {
            language = argv[++i];
        } else if (arg == "--render-states" && i + 1 < argc) {
            renderDir = argv[++i];
            test = true;
        }
    }
    std::string activeStyle = defaultStyle;

    Application app(argc, argv, test ? Application::Platform::Headless : Application::Platform::Wayland);
    if (!test && !app.hasConnection()) return 1;
    app.setApplicationId(search_core::kPackage);
    findNewIcons();
    Theme systemTheme = Theme::current();
    std::string themeChoice = "auto";
    bool applyingTheme = false;
    OverlayPanel* view = nullptr;
    auto applyTheme = [&] {
        applyingTheme = true;
        Theme::setCurrent(themeForPanel(systemTheme, themeChoice));
        applyingTheme = false;
    };
    // The system changed its mode or its icons. An open panel takes the colors
    // and the glass of the new mode at once.
    const auto themeWatch = Theme::changed().connect([&] {
        if (applyingTheme)
            return;
        systemTheme = Theme::current();
        applyTheme();
        if (view)
            view->receive(Json::object({{"op", "reload_config"}}));
    });
    search_core::use_language(language);
    if (!renderDir.empty())
        return renderStates(renderDir, defaultStyle, glassAvailable);
    std::string buffer;
    auto loop = base::EventLoop::current();
    std::unique_ptr<Window> window;
    std::unique_ptr<Placer> placer; // goes before its window
    PlaceSettings place;
    Cues cues;
    std::string heard;
    if (test)
        cues.recorded = &heard;
    int serial = 0;
    History history;
    auto primaryScreenRect = [&]() -> RectF {
        auto screens = app.screens();
        if (screens.empty())
            return {0.0, 0.0, testWidth/testScale, testHeight/testScale};
        auto primary = std::find_if(screens.begin(), screens.end(), [](const auto& s) { return s.primary; });
        return (primary == screens.end() ? screens.front() : *primary).geometry;
    };
    if (!test && activeStyle == "golden-gate") {
        // Windowless pre-warm avoids mapping a hidden xdg_toplevel (which the
        // official compositor's ShellSurface::mapToplevel activates and focuses).
        prewarmOffscreen(app);
    }
    Window::setPointerMovedHandler([](Window* w, PointF from, bool wasInside) {
        auto point = w->pointerPosition();
        const bool moved = wasInside && w->pointerInside() && (point.x != from.x || point.y != from.y);
        if (auto panel = dynamic_cast<OverlayPanel*>(w->contentView()))
            panel->motion(moved);
        else if (w->parentWindow()) {
            if (auto parent = dynamic_cast<ElegantPanel*>(w->parentWindow()->contentView()))
                parent->popupMotion(moved);
        }
    });
    auto release = [&] {
        if (view && !view->isOpen()) {
            view = nullptr;
            placer.reset();
            window.reset();
            cues.closed();
        }
    };
    auto open = [&] {
        window = std::make_unique<Window>();
        if (test) window->setScale(testScale);
        placer = std::make_unique<Placer>(*window, place, primaryScreenRect());
        placer->onPlaced = [&](const PlaceSettings& to) {
            if (place.remember)
                place = to;
            send({{"op", "place"}, {"x", to.spot.x}, {"y", to.spot.y}, {"screen", to.screen}});
        };
        std::unique_ptr<OverlayPanel> panel;
        if (activeStyle == "golden-gate") {
            auto gg = std::make_unique<ElegantPanel>(*window, serial, history, [&] { loop->post(release); },
                                                        placer->screen());
            panel = std::move(gg);
        } else {
            panel = std::make_unique<Panel>(*window, serial, history, [&] { loop->post(release); });
        }
        view = panel.get();
        view->placer = placer.get();
        view->cues = &cues;
        loop->post([&] { cues.opened(); }); // the window comes first
        window->setContentView(std::move(panel));
        window->onCloseRequested = [&] { if (view) view->lostFocus(); };
        window->onActiveChanged = [&] { if (view && !window->isActive()) view->lostFocus(); };
    };
    // The resident has no session bus of its own: it follows the language that
    // the toolkit reads here, so the results and the panel always agree.
    auto sendSessionLanguage = [] {
        Json::Object variables;
        for (const auto& [name, value] : search_core::session_variables())
            variables.emplace_back(name, value);
        send({{"op", "session_language"}, {"variables", Json::object(std::move(variables))}});
    };
    const auto languageWatch = app.languageChanged.connect([&] {
        search_core::capture_session_variables();
        sendSessionLanguage();
    });
    if (!test)
        sendSessionLanguage();
    int watch = loop->watch(STDIN_FILENO, EPOLLIN, [&](uint32_t) {
        char bytes[16384];
        ssize_t n = read(STDIN_FILENO, bytes, sizeof bytes);
        if (n <= 0) { app.quit(); return; }
        buffer.append(bytes, n);
        for (auto end = buffer.find('\n'); end != std::string::npos; end = buffer.find('\n')) {
            if (auto msg = Json::parse(buffer.substr(0, end))) {
                auto op = (*msg)["op"].toString();
                release();
                if ((*msg).contains("visual_style") && (*msg)["visual_style"].isString())
                    activeStyle = normalizeStyle((*msg)["visual_style"].toString());
                // An open panel keeps its text; the next one is in the new language.
                if ((*msg)["ui_language"].isString())
                    search_core::use_language((*msg)["ui_language"].toString());
                if ((*msg).contains("theme") && (*msg)["theme"].isString()) {
                    themeChoice = (*msg)["theme"].toString();
                    applyTheme();
                }
                place.update(*msg);
                if (placer)
                    placer->setGrid(place.grid);
                if ((*msg)["morph_sounds"].isBool())
                    cues.setEnabled(!test && (*msg)["morph_sounds"].toBool());
                if (op == "reload_config") {
                    if (view) view->receive(*msg);
                    buffer.erase(0, end+1);
                    continue;
                }
                if (op == "reset") {
                    if (view) view->lostFocus();
                    release();
                    place.spot = {};
                    place.screen.clear();
                    open();
                    view->receive(Json::object({{"op", "show"}}));
                } else if (!window && (op == "toggle" || op == "show")) {
                    open();
                }
                if (test && op == "theme") {
                    // As when the system changes its mode.
                    Theme::setCurrent((*msg)["dark"].toBool() ? Theme::dark() : Theme::light());
                } else if (test && op == "glass") {
                    TestInput::setGlassAvailable((*msg)["available"].toBool());
                } else if (test && op == "state") {
                    send({{"open", bool(window)}, {"style", activeStyle}, {"heard", std::exchange(heard, {})}});
                } else if (!window) {
                    // Late results from a dismissed search.
                } else if (test && op == "frame") {
                    if (auto* gg = dynamic_cast<ElegantPanel*>(view)) {
                        auto frame = gg->grabComposite((*msg)["time"].toInt());
                        const RectF pr = gg->pillScreenRect();
                        const RectF cr = gg->cardScreenRect();
                        send({{"width",frame.width()}, {"height",frame.height()},
                              {"pill_x",pr.x}, {"pill_y",pr.y}, {"pill_w",pr.width}, {"pill_h",pr.height},
                              {"card_x",cr.x}, {"card_y",cr.y}, {"card_w",cr.width}, {"card_h",cr.height},
                              {"saved",frame.savePng((*msg)["path"].toString())}});
                    } else {
                        auto frame = window->grab((*msg)["time"].toInt());
                        send({{"width",frame.width()}, {"height",frame.height()},
                              {"saved",frame.savePng((*msg)["path"].toString())}});
                    }
                } else if (test && op == "navigation") {
                    if (auto* gg = dynamic_cast<ElegantPanel*>(view)) send(gg->navigationState());
                } else if (test && op == "scroll") {
                    ScrollEvent e;
                    e.deltaY = (*msg)["dy"].toDouble();
                    e.precise = (*msg)["precise"].toBool();
                    e.stop = (*msg)["stop"].toBool();
                    e.value120Y = (*msg)["wheel"].toInt();
                    PointF pt{(*msg)["x"].toDouble(), (*msg)["y"].toDouble()};
                    if (auto* gg = dynamic_cast<ElegantPanel*>(view)) {
                        pt = gg->windowPoint(pt);
                        if (gg->cardWindow() && pt.y >= gg->cardWindowTop())
                            TestInput::scroll(*gg->cardWindow(), {pt.x, pt.y - gg->cardWindowTop()}, e);
                        else
                            TestInput::scroll(*window, pt, e);
                    } else {
                        TestInput::scroll(*window, pt, e);
                    }
                } else if (test && op == "drag") {
                    // Where the top left of the bar goes, as with the pointer: a step
                    // starts it and the other one takes it there.
                    auto* gg = dynamic_cast<ElegantPanel*>(view);
                    const PointF corner = gg ? gg->windowPoint({0, 0}) : PointF{};
                    placer->press({0, 0});
                    placer->move({5, 0});
                    placer->move(PointF{(*msg)["x"].toDouble() + 5, (*msg)["y"].toDouble()} - corner - placer->windowPosition());
                    std::this_thread::sleep_for(70ms); // held still, not thrown
                    placer->release();
                } else if (test && op == "move") {
                    const double mx = (*msg)["x"].toDouble();
                    const double my = (*msg).contains("y") ? (*msg)["y"].toDouble() : 25.0;
                    if (auto* gg = dynamic_cast<ElegantPanel*>(view)) {
                        const PointF pt = gg->windowPoint({mx, my});
                        if (gg->cardWindow() && pt.y >= gg->cardWindowTop())
                            TestInput::movePointer(*gg->cardWindow(), {pt.x, pt.y - gg->cardWindowTop()});
                        else
                            TestInput::movePointer(*window, pt);
                    } else {
                        TestInput::movePointer(*window, {mx, my});
                    }
                } else if (test && op == "click") {
                    const PointF pt{(*msg)["x"].toDouble(), (*msg)["y"].toDouble()};
                    if (auto* gg = dynamic_cast<ElegantPanel*>(view)) {
                        const PointF wp = gg->windowPoint(pt);
                        if (gg->cardWindow() && wp.y >= gg->cardWindowTop())
                            TestInput::click(*gg->cardWindow(), {wp.x, wp.y - gg->cardWindowTop()});
                        else
                            TestInput::click(*window, wp);
                    } else {
                        TestInput::click(*window, pt);
                    }
                } else if (test && op == "key") {
                    TestInput::typeKey(*window, (*msg)["key"].toInt(), (*msg)["mods"].toInt(), (*msg)["text"].toString());
                } else if (test && op == "input_method") {
                    TextInputEvent event;
                    event.commit = (*msg)["commit"].toString();
                    event.preedit = (*msg)["preedit"].toString();
                    event.preeditCursorBegin = event.preeditCursorEnd = static_cast<int>(event.preedit.size());
                    TestInput::inputMethod(*window, event);
                } else if (test && op == "focus") {
                    TestInput::setKeyboardFocus(*window, (*msg)["focused"].toBool());
                } else if (op == "menu") {
                    if (auto* gg = dynamic_cast<ElegantPanel*>(view))
                        gg->setQuickMenuVisible((*msg)["show"].toBool());
                } else view->receive(*msg);
            }
            buffer.erase(0, end+1);
        }
    });
    if (!watch) return 2;
    int code = app.run();
    loop->unwatch(watch);
    Window::setPointerMovedHandler(nullptr);
    window.reset();
    return code;
}
