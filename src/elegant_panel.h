// "Elegante" visual style (docs/VISUAL.md). Its internal name is golden-gate.
//
// Isolated from the classic Panel so the existing visual style, geometry,
// animations and search engine remain untouched. Selected when config.json sets
// "visual_style": "golden-gate" or when overlay is started with
// --style golden-gate.
#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include <base/json.h>
#include <base/timer.h>
#include <ui/animation.h>
#include "soft_layer.h"
#include <ui/icon.h>
#include <ui/image.h>
#include <ui/image_view.h>
#include <ui/label.h>
#include <ui/path.h>
#include <ui/window.h>

#include "flow_grid.h"
#include "transition.h"
#include "assistant.h"
#include "overlay_panel.h"
#include "core/config.h"

namespace elegant {

// Logical coordinates. The toolkit applies the output scale exactly once.
struct Metrics {
    explicit Metrics(cutefish::ui::RectF screen)
        : scale(std::min(screen.width * 210 / 990 / 384, screen.height * .86 / 467)) {}
    const double scale;
    const double pillW = 384.0 * scale;
    const double pillH = 64.0 * scale;
    const double pillRadius = pillH / 2.0;          // Full capsule (0.5 * H_pill)
    const double gap = 8.0 * scale;                 // 0.125 * H_pill (transparent gap)
    const double cardRadius = 21.0 * scale;         // 0.328 * H_pill

    // Detached 4-row quick mode menu card.
    const double menuW = pillW;
    const double menuPadY = 10.0 * scale;
    const double menuRowH = 35.0 * scale;
    const double menuH = menuPadY * 2.0 + 4.0 * menuRowH;  // 160 px

    // Detached list card (search results / actions.1 / §4.2).
    const double listW = pillW;
    const double listMaxH = 361.0 * scale;
    const double clipboardMaxH = 378.0 * scale;  // +16.5..17 px vs Actions (V0)
    const double listPadY = 8.0 * scale;
    const double listRowH = 42.0 * scale;        // fits 7 rows + 2 headers inside 361 px (V2)
    const double clipboardRowH = 46.0 * scale;   // 25.2 px video -> ~46 px at H=64 (V0)
    const double listIconSize = 26.0 * scale;
    const double listSectionH = 22.0 * scale;
    const double filterBarH = 34.0 * scale;
    const double copyBtnDiameter = 20.0 * scale;
    const double copyBtnRightInset = 28.0 * scale;  // 0.443 * H_pill (V0/I3)

    // Detached 7-column app grid card.
    static constexpr int gridCols = 7;
    static constexpr int gridRows = 4;
    static constexpr int gridCapacity = gridCols * gridRows;  // 28 cells
    // Extra row of pooled widgets so fractional-pixel scrolling glides both
    // the outgoing top row and incoming bottom row simultaneously.
    static constexpr int rowPoolCapacity = gridCapacity + gridCols;  // 35 cells
    const double gridW = pillW * 330 / 210;
    const double gridH = 383.0 * scale;
    const double gridChipStripH = 38.0 * scale;
    const double gridPadX = 20.0 * scale;
    const double gridCellW = (gridW - gridPadX * 2.0) / gridCols;
    const double gridCellH = 80.0 * scale;
    const double gridIconSize = 44.0 * scale;
    const double gridTopOffset = 44.0 * scale;

    // Scrollbar & badges.
    const double scrollbarW = 3.5 * scale;
    const double scrollbarInset = 3.5 * scale;
    const double badgeH = 13.0 * scale;
    const double badgeMaxW = 92.0 * scale;

    // Field & glowing caret.
    const double fieldLeftEmpty = 31.0 * scale;
    const double fieldLeftMode = 55.0 * scale;
    const double fieldRightReserve = 46.0 * scale;
    const double fieldFontSize = 17.0 * scale;
    const double caretHeight = 20.0 * scale;
    const double caretWidth = 2.0 * scale;
    const double caretGapToText = 3.0 * scale;  // caret center ~28 px (x=27..29), text at 31 px -> 2 px clear
};

// Caret blink opacity over the 1000 ms cycle measured in M2 (f640..f692):
// ~600 ms ON, ~133 ms smooth fade-out, ~167 ms OFF, ~100 ms smooth fade-in.
double caretBlinkOpacity(double cyclePhase01);

// Read [Dock] GlassTint from Cutefish shell.conf (0 = clear, 0.5 = default, 1 = tinted).
double readDockGlassTint();

// What the person chose for the glass, from 0 to 100.
struct GlassSettings {
    int blur = search_core::SearchConfig::kDefaultBlurStrength;
    int tint = search_core::SearchConfig::kDefaultGlassTint;
    bool followDock = false;

    // Takes the values present in config.json or in a message of the resident.
    void update(const cutefish::base::json::Value& message);
    // The chosen tint, or the one of the dock, from 0 to 1.
    double tintAmount() const;
};

// Read them from config.json with stat cache.
GlassSettings readGlassSettings();

// Build the compositor glass material matching Cutefish Dock's glass
// and GlassTint ramp (cutefish-compositor src/shell/dock/dock_window.cpp).
// With dockScale, tint is the setting of the dock. Without it, tint goes from the
// most transparent glass of the dock (0) to a solid color (1).
// blurStrength maps 0 -> 0.76, 50 -> blend(16, 18, 24), 100 -> blend(28, 32, 40).
cutefish::ui::GlassMaterial buildGlassMaterial(bool darkMode, double tint, bool dockScale,
                                               int blurStrength, double rim = 1.0);

// Align a rectangle's edges to whole logical pixels so client Skia fills match
// the integer rectangles sent over cutefish_surface_blur_v1.
cutefish::ui::RectF alignRectToPixels(const cutefish::ui::RectF& rect);

// Whole-pixel capsule corner radius matching cutefish_surface_blur_v1's
// std::min(width, height) / 2 clamp (within +/-0.5 px of height / 2).
double capsuleRadius(const cutefish::ui::RectF& rect);

// Build a rounded-rectangle path matching cutefish-compositor's exact corner
// geometry: cubic superellipse (cornerExtent = clamp(r*1.5, 0, half),
// (x/rx)^3 + (y/ry)^3 = 1) when continuous is true, circular arcs otherwise.
cutefish::ui::Path roundedRectPath(const cutefish::ui::RectF& rect, double radius, bool continuous);

// Paint the pill surface (vertical dark scrim gradient in dark mode, light
// translucent glass in light mode) and a solid fallback when glass is unavailable.
void paintPillSurface(cutefish::ui::Painter& p, const cutefish::ui::RectF& pillRect,
                      bool darkMode, bool nativeGlass, double radius, bool continuous = true);

// Paint a single Skia edge rim along a true circular capsule matching the
// measured Cutefish Dock glass rim (top bright hairline + inner glow, fading
// to zero at the sides and 0.35x at the bottom, with a subtle dark outer edge).
void paintCapsuleRim(cutefish::ui::Painter& p, const cutefish::ui::RectF& rect,
                     double radius, bool darkMode);

// Only fill the card when native glass is unavailable.
void paintCardSurface(cutefish::ui::Painter& p, const cutefish::ui::RectF& cardRect,
                      bool darkMode, bool nativeGlass, double radius, bool continuous = true);

// Vector glyph renderers of the mode icons.
void drawModeIcon(cutefish::ui::Painter& p, int modeIndex, cutefish::ui::PointF center,
                  cutefish::ui::Color color, double size = 18.0);
void drawMicrophoneIcon(cutefish::ui::Painter& p, cutefish::ui::PointF center,
                        cutefish::ui::Color color, double scale);
void drawEllipsisIcon(cutefish::ui::Painter& p, cutefish::ui::PointF center,
                      cutefish::ui::Color color, double scale);

// Render the two-tone symmetric caret glow (cool blue-white top -> pure white
// mid -> warm amber bottom, measured in I3/I4/M2) clipped strictly to pillRect
// and scaled smoothly by blink opacity.
void drawCaretGlow(cutefish::ui::Painter& p, const cutefish::ui::RectF& caretRect,
                   const cutefish::ui::RectF& pillRect, bool darkMode, double opacity = 1.0,
                   bool continuous = true, double pillRadius = -1.0);

} // namespace elegant

// Overlay panel implementation for visual_style = "golden-gate".
// Preserves the full JSON IPC protocol, keyboard shortcuts and pointer flows
// of the classic Panel while rendering the detached pill + card design.
class ElegantPanel final : public OverlayPanel {
public:
    using History = std::vector<std::string>;

    ElegantPanel(cutefish::ui::Window& window, int& serial, History& recent,
                    std::function<void()> closeCallback,
                    cutefish::ui::RectF screen = {0, 0, 2560, 1440});
    ~ElegantPanel() override;

    void receive(const cutefish::base::json::Value& msg) override;
    void lostFocus() override;
    void motion(bool moved) override;
    bool isOpen() const override { return visible || closing; }

    // Exposed strictly for the offscreen --render-states mode so it can
    // deterministically display the detached 4-row quick menu.
    void setQuickMenuVisible(bool show);

    // Screen coordinates refer to the pill, independent of the fixed surface.
    void resetToScreenCenter();
    cutefish::ui::RectF pillScreenRect() const;
    cutefish::ui::RectF cardScreenRect() const;
    void notifyScreenDragged(cutefish::ui::PointF newPillTopLeft);
    void cardPointerMoved(cutefish::ui::PointF cardLocalPos);
    cutefish::base::json::Value::Object navigationState() const;

    // Render pill + detached card composited at their exact screen-relative
    // coordinates (used by --headless frame tests and --render-states).
    cutefish::ui::Image grabComposite(uint64_t frameTimeNs = 0);
    cutefish::ui::PointF windowPoint(cutefish::ui::PointF pillLocal) const;
    cutefish::ui::Window* cardWindow() const { return cardWin.get(); }
    double cardWindowTop() const { return cardWinTop; }
    void popupMotion(bool moved);

private:
    using Json = cutefish::base::json::Value;

    class InputField;
    class CaretOverlay;
    class CardHostView;
    class CardView;
    class CardChromeView;

    enum class Form { None, Alias, Params };
    enum class CardKind { None, ResultsButton, Menu, List, Grid, Preview, Status, Form, Welcome };

    struct ActionParamState {
        std::string id;
        std::string label;
        std::string prefix;
        std::string value;
        bool required = true;
        std::vector<std::string> suggestions;
    };

    struct RowWidgets {
        cutefish::ui::ThemeIcon* icon = nullptr;
        cutefish::ui::View* thumbWrap = nullptr;
        cutefish::ui::ImageView* thumb = nullptr;
        CardChromeView* ownerWrap = nullptr;
        cutefish::ui::ThemeIcon* ownerIcon = nullptr;
        cutefish::ui::Label* title = nullptr;
        cutefish::ui::Label* detail = nullptr;
        cutefish::ui::Label* badge = nullptr;
        cutefish::ui::Label* section = nullptr;
    };

    struct CardSlot {
        int resultIndex = -1;
        double y = 0.0;
        bool hasSectionHeader = false;
        std::string sectionTitle;
    };

    template <class T>
    T* makeChild(cutefish::ui::View* parent, cutefish::ui::RectF frame);
    cutefish::ui::Label* makeLabel(cutefish::ui::View* parent, cutefish::ui::RectF frame,
                                   double size, int weight = 400);

    bool browsingApps() const;
    bool grid() const { return browsingApps() && !listApps; }
    bool groupedGrid() const { return grid() && !catalog.empty(); }
    bool filtered() const;
    bool showingMenu() const;

    // Target geometry computation for the current visual state.
    cutefish::ui::SizeF targetCardSize() const;
    CardKind currentCardKind() const;
    double currentListMaxH() const;
    double currentListRowH() const;
    int listVisibleCapacity() const;
    int listContentRowCount() const;
    double viewportTopInset() const;
    double maxScrollOffset() const;
    void clampScroll();
    void ensureSelectedVisible();
    void applyScrollLayout();
    bool advanceScroll(double dt);
    void buildListSlots();
    void buildGridCategories();
    double caretLogicalX() const;
    void syncCaretOverlay();
    void syncFieldTextMirror();
    void resetCaretBlink();
    void hideCard();
    void updateCardPlacement(double gapY);
    void updateWindowGeometry(double w, double h, bool hasCard);
    void animateCardTo(double nextW, double nextH, CardKind nextKind);
    void applyGlassMaterial();
    void syncGlassMaterials();
    bool isPillCapsule() const { return phase != Phase::Response; }
    bool isCardCapsule() const { return activeCardKind == CardKind::ResultsButton; }
    void syncCardOpacity();
    void markCardContentChanged();

    // State transitions and protocol actions.
    void refresh();
    void search(bool modeTransition = false);
    void switchMode(int nextMode);
    void toggleLayout();
    void dismiss(bool immediate = false);
    void startFadeIn();
    void select(int index);
    void moveBy(int rowsDelta, int colsDelta = 0);
    void activate(bool secondary);
    void editAlias(const std::string& value);
    void finishForm();
    void selectGridCategory(size_t index);
    void layoutMenuRows(const cutefish::ui::RectF& cardRect);
    void layoutListRows(const cutefish::ui::RectF& cardRect);
    void layoutGridCells(const cutefish::ui::RectF& cardRect);
    std::vector<cutefish::ui::RectF> filterChipRects(double cardWidth) const;
    bool showingPillIcon() const;
    void hideAllCardWidgets();
    void warmIcons(int size);
    void preloadResultIcons();
    std::unordered_set<std::string> warmedIcons;

    // Input handlers.
    bool keyDown(const cutefish::ui::KeyEvent& e);
    bool acceptsPointer() const override { return true; }
    void pointerPress(const cutefish::ui::PointerEvent& e) override;
    bool scroll(const cutefish::ui::ScrollEvent& e) override;
    void paint(cutefish::ui::Painter& p) override;
    void paintCard(cutefish::ui::Painter& p);
    void paintCardChrome(cutefish::ui::Painter& p);
    int gridSlotAt(cutefish::ui::PointF point) const;
    void cardPointerPress(const cutefish::ui::PointerEvent& e);
    bool cardScroll(const cutefish::ui::ScrollEvent& e);

    // Helpers for hit-testing inside the pill and detached card.
    cutefish::ui::RectF pillRect() const;
    cutefish::ui::RectF cardRect() const;

    const elegant::Metrics m;
    double px(double design) const { return design * m.scale; }
    cutefish::ui::Window& host;
    std::unique_ptr<cutefish::ui::Window> cardWin;
    double cardWinTop = 0.0;
    bool cardWinShown = false;
    bool cardWinInputTransparent = true;
    CardView* cardRoot = nullptr;
    History& history;
    int& generation;
    std::function<void()> closePanel;
    cutefish::ui::RectF openingScreen;
    cutefish::ui::PointF virtualPillTopLeft{};
    bool virtualPosInitialized = false;

    InputField* field = nullptr;
    cutefish::ui::Label* fieldTextMirror = nullptr;
    cutefish::ui::Label* chipPillLabel = nullptr;
    std::string chipKey;
    std::string chipLabel;
    std::string chipPrefix;
    cutefish::ui::RectF activeChipRect() const;
    bool tryConsumeTypedFilter();
    void clearFilterChip(bool rerunSearch = true);
    CaretOverlay* caretOverlay = nullptr;
    cutefish::ui::Label* ghost = nullptr;
    cutefish::ui::ThemeIcon* pillIcon = nullptr;
    cutefish::ui::View* cardClip = nullptr;
    elegant::SoftLayer* cardBlur = nullptr;
    cutefish::ui::View* cardContent = nullptr;
    cutefish::ui::View* scrollClip = nullptr;
    CardChromeView* cardChrome = nullptr;
    cutefish::ui::Label* status = nullptr;
    cutefish::ui::Label* previewTitle = nullptr;
    cutefish::ui::Label* previewBody = nullptr;
    cutefish::ui::Label* previewHelp = nullptr;
    cutefish::ui::ImageView* picture = nullptr;
    mutable cutefish::ui::Label measure;

    // Detached 4-row quick menu widgets (Applications / Files / Actions / Clipboard).
    std::array<cutefish::ui::Label*, 4> menuTitles{};
    std::array<cutefish::ui::Label*, 4> menuHints{};

    // Contextual search filter chips and app category chips.
    std::array<cutefish::ui::Label*, 7> chips{};
    std::vector<std::string> gridCategories;
    int firstCategory = 0;

    // Shared pool of rows/cells inside the detached card.
    std::array<RowWidgets, elegant::Metrics::rowPoolCapacity> rows{};
    std::array<std::string, elegant::Metrics::rowPoolCapacity> rowIconKeys{};
    std::array<std::string, elegant::Metrics::rowPoolCapacity> rowThumbKeys{};
    std::array<std::string, elegant::Metrics::rowPoolCapacity> rowOwnerKeys{};
    std::unordered_map<std::string, std::string> thumbPaths;
    cutefish::base::Timer thumbTimer;
    int thumbRetries = 0;
    void requestThumbs();
    void setChip(const std::string& key, const std::string& label, const std::string& prefix);
    void openHelpOverlay();
    void closeWelcome(bool markSeen = true);
    bool showingWelcome = false;
    bool welcomeMarkedSeen = false;
    cutefish::ui::Label* welcomeHeading = nullptr;
    std::array<cutefish::ui::Label*, 3> welcomeTitles{};
    std::array<cutefish::ui::Label*, 3> welcomeDescs{};
    cutefish::ui::Label* welcomePrivacy = nullptr;
    cutefish::ui::Label* welcomePrefsBtn = nullptr;
    cutefish::ui::Label* welcomeContinueBtn = nullptr;
    double labelWidth(std::string_view text, double fontSize) const;
    double badgeWidth(const std::string& key) const;
    double busyWidth(double least) const;
    mutable double hintBadgeWidth = 0.0;
    cutefish::ui::RectF welcomePrefsRect() const;
    cutefish::ui::RectF welcomeContinueRect() const;
    cutefish::ui::Label* indexingBadge = nullptr;
    cutefish::base::Timer indexPollTimer;
    bool indexingActive = false;
    int64_t idxProcessed = 0;
    int64_t idxEstimated = 0;
    double idxBarOpacity = 0.0;
    double idxPhase = 0.0;
    std::vector<ActionParamState> actionParams;
    int activeParam = 0;
    std::vector<cutefish::ui::RectF> paramChipRects;
    std::vector<std::string> paramFilteredSugs;
    std::vector<cutefish::ui::RectF> paramSugRects;
    std::array<cutefish::ui::Label*, 4> paramPrefixLbls{};
    std::array<cutefish::ui::Label*, 4> paramChipLbls{};
    std::array<cutefish::ui::Label*, 4> paramSugLbls{};
    cutefish::ui::ThemeIcon* paramActionIcon = nullptr;
    double paramPillW = 0.0;
    void focusActionParam(int idx);
    void updateActionParamSuggestions();
    double computeActionParamsPillWidth() const;
    void layoutActionParamsInPill();
    void layoutActionParamSuggestions(double cardW);
    std::vector<CardSlot> listSlots;
    double listContentH = 0.0;

    // Query and UI state.
    Json::Array results;
    Json::Array facets;
    std::string facet;
    FlowGrid catalog{elegant::Metrics::gridCols, elegant::Metrics::gridRows};
    int mode = 0;
    int selected = -1;
    int hoverRow = -1;
    int first = 0;
    int hoveredMenu = -1;
    int recalled = -1;
    bool visible = false;
    bool closing = false;
    bool mappedOnce = false;
    bool pending = false;
    bool inPlacePending = false;
    bool confirming = false;
    bool looking = false;
    bool hasKeyboardSelection = false;
    bool answer = false;
    bool pathHeld = false;
    bool listApps = false;
    bool quickMenu = false;
    bool submitting = false;
    bool isDarkTheme = true;
    bool isContinuousCorners = true;
    elegant::GlassSettings glass;
    std::optional<cutefish::ui::GlassMaterial> appliedPillGlass;
    std::optional<cutefish::ui::GlassMaterial> appliedCardGlass;
    double glassTint = 0.5;
    Form form = Form::None;
    std::string original;
    std::string paramNote; // progress, confirmation or error under the fields
    std::string completion;
    double scrollY = 0.0;
    double scrollTargetY = 0.0;
    double scrollVel = 0.0;
    bool scrollSmooth = false;
    bool scrollInertial = false;
    uint64_t lastPreciseScrollNs = 0;

    // Current and animated detached-card dimensions (pill stays fixed at 384x64).
    double curCardW = 0.0;
    double curCardH = 0.0;
    double settledCardW = 0.0;
    double settledCardH = 0.0;
    double curCardGap = m.gap;
    double curCardBlur = 0.0;
    using Phase = assistant::Phase;
    Phase phase = Phase::Idle;
    assistant::Demo provider;
    const double unit = m.pillW / 255.;
    bool simulate = false, expanded = false, bodyMoving = false;
    double elapsed = 0;
    motion::Shape body{m.pillW, m.pillH, 0,
                       m.pillRadius};
    CardChromeView* answerPane = nullptr;
    elegant::SoftLayer* answerBlur = nullptr;
    cutefish::ui::Label *busy = nullptr, *summary = nullptr, *detail = nullptr;
    bool inAssistant() const { return phase != Phase::Idle && phase != Phase::Suggest; }
    void ask();
    void backToSearch();
    void setReply(const assistant::Reply&);
    bool advanceAssistant(double dt);
    void paintAnswer(cutefish::ui::Painter& p);

    motion::Shape card{0, 0, m.gap, m.cardRadius};
    motion::Spring opacity, clarity, strip{0}, incoming{1};
    elegant::SoftLayer* outgoing = nullptr;
    void retainContent();
    double gridStripReveal = 1;
    double closeTime = 0;
    double closeDuration = 0;
    bool advance(double dt);
    void layoutTransition();
    CardKind activeCardKind = CardKind::None;
    CardKind targetCardKind = CardKind::None;

    // Reserve the measured spring overshoot once. Never resize while morphing.
    const double surfaceW = m.gridW * 1.03;
    const double surfaceH = m.pillH + m.gap
                                      + m.gridH * 1.03;
    const double pillInset = (surfaceW - m.pillW) * 0.5;
    struct Contours {
        cutefish::ui::RectF pill, card;
        double pillRadius = 0, cardRadius = 0;
        bool pillCapsule = true, cardCapsule = false;
        bool operator==(const Contours&) const = default;
    } submitted;
    double effectivePillRadius(const cutefish::ui::RectF& pr) const;
    double effectiveCardRadius(const cutefish::ui::RectF& cr) const;
    mutable double paintedPillRadius = 0.0;
    mutable double paintedCardRadius = 0.0;
    mutable double paintedCardChromeRadius = 0.0;
    double submittedBlurPillRadius = 0.0;
    double submittedBodyShapePillRadius = 0.0;
    double submittedBlurCardRadius = 0.0;
    double appliedCardClipRadius = 0.0;
    bool submittedPillShapeCircular = false;
    bool submittedBodyShapeCircular = false;
    bool submittedCardShapeCircular = false;
    void submitOutline();
    motion::FrameLoop frames;
    cutefish::ui::Animation caretBlinkAnim;
    double caretOpacity = 1.0;
    cutefish::base::Timer debounce;
};
