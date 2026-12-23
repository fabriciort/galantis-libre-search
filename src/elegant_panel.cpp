#include "elegant_panel.h"
#include "apps_glyph.h"
#include "gpu_probe.h"
#include "preview_pixels.h"
#include "core/config.h"
#include "core/filters.h"
#include "core/i18n.h"
#include "identity.h"

#include <algorithm>
#include <base/transform.h>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <cctype>
#include <sys/stat.h>
#include <unordered_map>

#include <ui/application.h>
#include <ui/canvas_2d.h>
#include <ui/clipboard.h>
#include <ui/icon.h>
#include <ui/frame_submission.h>
#include <ui/keys.h>
#include <ui/painter.h>
#include <ui/test_input.h>
#include <ui/text_field.h>
#include <ui/theme.h>

using namespace cutefish;
using namespace cutefish::ui;
using namespace std::chrono_literals;
using Json = base::json::Value;
using search_core::format;
using search_core::tr;
using search_core::trc;
using search_core::trNoop;

namespace {

unsigned long long monotonicNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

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

constexpr std::array<const char*, 5> kModeHints = {
    trNoop("Search or ask"),
    trNoop("Applications"),
    trNoop("Files"),
    trNoop("Actions"),
    trNoop("Clipboard"),
};

constexpr std::array<const char*, 4> kMenuLabels = {
    trNoop("Applications"),
    trNoop("Files"),
    trNoop("Actions"),
    trNoop("Clipboard"),
};

constexpr std::array<const char*, 4> kMenuShortcuts = {
    "Ctrl+1",
    "Ctrl+2",
    "Ctrl+3",
    "Ctrl+4",
};

// Emit one JSON line to the resident controller on stdout.
void sendIpc(Json::Object fields)
{
    std::cout << Json::object(std::move(fields)).serialize() << std::endl;
}

// Shown after a question typed in the field.
std::string askSuffix()
{
    return std::string("  ") + tr("— Ask");
}

// Draw the circular translucent copy button seen on each Clipboard row (V0).
void drawCopyButton(Painter& p, PointF center, double diameter, bool darkMode)
{
    const double r = diameter * 0.5;
    p.fillEllipse({center.x - r, center.y - r, diameter, diameter},
                  darkMode ? Color::rgb(0xffffff).withAlpha(0.16) : Color::rgb(0x15171a).withAlpha(0.10));

    // Tiny original 2-sheet copy glyph centered inside the button.
    Path glyph;
    glyph.addRoundedRect({-1.6, -2.1, 4.6, 5.8}, 1.0, 1.0);
    glyph.moveTo(-2.1, 1.8);
    glyph.lineTo(-2.9, 1.8);
    glyph.quadTo(-3.6, 1.8, -3.6, 1.0);
    glyph.lineTo(-3.6, -3.1);
    glyph.quadTo(-3.6, -3.9, -2.8, -3.9);
    glyph.lineTo(0.8, -3.9);
    glyph.quadTo(1.5, -3.9, 1.5, -3.2);
    glyph.lineTo(1.5, -2.6);
    glyph = glyph.transformed(base::AffineTransform::fromScale(diameter/20, diameter/20));
    glyph.translate(center.x + 0.3, center.y + 0.3);

    const Color ink = darkMode ? Color::rgb(0xffffff).withAlpha(0.88) : Color::rgb(0x15171a).withAlpha(0.82);
    Canvas2D c(p);
    c.save();
    c.setStrokeColor({ink.r / 255.0, ink.g / 255.0, ink.b / 255.0, ink.a / 255.0});
    c.setLineWidth(1.05);
    c.setLineCap(LineCap::Round);
    c.setLineJoin(LineJoin::Round);
    c.strokePath(glyph);
    c.restore();
}

// Vertical padding inside the detached list card.
double listTopInset(bool hasFilters, const elegant::Metrics& m)
{
    return m.listPadY + (hasFilters ? m.filterBarH : 0.0);
}

// Draw a rounded pill scrollbar inside the right edge of cardRect.
void drawScrollbar(Painter& p, const elegant::Metrics& m, const RectF& cardRect, double topPad, double bottomPad,
                   double scrollOffset, double visibleExtent, double totalExtent, bool darkMode)
{
    if (totalExtent <= visibleExtent + 0.5 || visibleExtent <= 0.0)
        return;
    const double trackH = std::max(24.0, cardRect.height - topPad - bottomPad);
    const double fraction = std::clamp(visibleExtent / totalExtent, 0.14, 1.0);
    const double thumbH = std::max(24.0, trackH * fraction);
    const double maxOffset = totalExtent - visibleExtent;
    const double ratio = maxOffset > 0.0 ? std::clamp(scrollOffset / maxOffset, 0.0, 1.0) : 0.0;
    const double thumbY = cardRect.y + topPad + ratio * (trackH - thumbH);
    const double thumbX = cardRect.right() - m.scrollbarInset - m.scrollbarW;
    const Color color = darkMode ? Color::rgb(0xffffff).withAlpha(0.36) : Color::rgb(0x15171a).withAlpha(0.28);
    p.fillRoundedRect({thumbX, thumbY, m.scrollbarW, thumbH},
                     m.scrollbarW * 0.5, color);
}

Color hoverHighlightColor(bool darkMode)
{
    return darkMode ? Color::rgb(0xffffff).withAlpha(0.06) : Color::rgb(0x15171a).withAlpha(0.05);
}

Color selectionHighlightColor(bool darkMode)
{
    return darkMode ? Color::rgb(0xffffff).withAlpha(0.13) : Color::rgb(0x15171a).withAlpha(0.11);
}

// Compute the active chip highlight fill color.
Color chipFillColor(bool active, bool darkMode)
{
    if (darkMode)
        return Color::rgb(0xffffff).withAlpha(active ? 0.20 : 0.0);
    return Color::rgb(0x15171a).withAlpha(active ? 0.14 : 0.0);
}

} // namespace

namespace elegant {

double caretBlinkOpacity(double cyclePhase01)
{
    // Measured directly on M2 (f640..f692, 30 fps, period = 1000 ms):
    //   0.000..0.600: solid ON (1.0)
    //   0.600..0.733: smooth fade-out (~133 ms)
    //   0.733..0.900: solid OFF (0.0)
    //   0.900..1.000: smooth fade-in (~100 ms)
    double p = std::fmod(cyclePhase01, 1.0);
    if (p < 0.0)
        p += 1.0;
    if (p <= 0.600)
        return 1.0;
    if (p <= 0.733) {
        const double u = (p - 0.600) / (0.733 - 0.600);
        return 0.5 * (1.0 + std::cos(M_PI * u));
    }
    if (p <= 0.900)
        return 0.0;
    const double u = (p - 0.900) / (1.000 - 0.900);
    return 0.5 * (1.0 - std::cos(M_PI * u));
}

namespace {

constexpr double kDockGlassPace[] = {
    0.000, 0.048, 0.116, 0.174, 0.249, 0.314, 0.361,
    0.398, 0.435, 0.469, 0.500, 0.587, 0.630, 0.666,
    0.701, 0.739, 0.781, 0.827, 0.879, 0.931, 1.000,
};

double dockGlassFixed(double value)
{
    return std::round(value * 256.0) / 256.0;
}

double dockColorComponent(double value)
{
    return std::round(std::clamp(value, 0.0, 1.0) * 65535.0) / 65535.0;
}

double dockGlassAmount(double tint)
{
    constexpr int last = int(std::size(kDockGlassPace)) - 1;
    const double x = std::clamp(tint, 0.0, 1.0) * last;
    const int i = std::min(int(std::floor(x)), last - 1);
    return kDockGlassPace[i] + (x - i) * (kDockGlassPace[i + 1] - kDockGlassPace[i]);
}

double dockGlassBlend(double amount, double clearValue, double defaultValue, double tintedValue)
{
    const double d0 = 2.0 * (defaultValue - clearValue);
    const double d1 = 2.0 * (tintedValue - defaultValue);
    const double middle = d0 * d1 > 0 ? 2.0 * d0 * d1 / (d0 + d1) : 0.0;
    const bool upper = amount > 0.5;
    const double t = upper ? 2.0 * amount - 1.0 : 2.0 * amount;
    const double y0 = upper ? defaultValue : clearValue;
    const double y1 = upper ? tintedValue : defaultValue;
    const double m0 = 0.5 * (upper ? middle : d0);
    const double m1 = 0.5 * (upper ? d1 : middle);
    const double t2 = t * t;
    const double t3 = t2 * t;
    return (2.0 * t3 - 3.0 * t2 + 1.0) * y0 + (t3 - 2.0 * t2 + t) * m0
         + (3.0 * t2 - 2.0 * t3) * y1 + (t3 - t2) * m1;
}

std::string shellConfigPath()
{
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg)
        return std::string(xdg) + "/cutefish/shell.conf";
    if (const char* home = std::getenv("HOME"); home && *home)
        return std::string(home) + "/.config/cutefish/shell.conf";
    return {};
}

std::string searchConfigPath()
{
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg)
        return std::string(xdg) + "/" + search_core::kPackage + "/config.json";
    if (const char* home = std::getenv("HOME"); home && *home)
        return std::string(home) + "/.config/" + search_core::kPackage + "/config.json";
    return {};
}

} // namespace

GlassSettings readGlassSettings()
{
    static std::string cachedPath;
    static timespec cachedMtime{};
    static off_t cachedSize = -1;
    static GlassSettings cached;

    const std::string path = searchConfigPath();
    struct stat st{};
    if (path.empty() || ::stat(path.c_str(), &st) != 0)
        return {};
    if (path == cachedPath && st.st_size == cachedSize
        && st.st_mtim.tv_sec == cachedMtime.tv_sec
        && st.st_mtim.tv_nsec == cachedMtime.tv_nsec) {
        return cached;
    }

    GlassSettings settings;
    std::ifstream in(path);
    if (in) {
        std::string contents((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (auto parsed = Json::parse(contents); parsed && parsed->isObject())
            settings.update(*parsed);
    }
    cachedPath = path;
    cachedMtime = st.st_mtim;
    cachedSize = st.st_size;
    cached = settings;
    return settings;
}

void GlassSettings::update(const Json& message)
{
    const auto read = [&](const char* key, int& value) {
        if (message.contains(key) && message[key].isNumber())
            value = static_cast<int>(std::clamp<int64_t>(message[key].toInt(), 0, 100));
    };
    read("blur_strength", blur);
    read("glass_tint", tint);
    if (message.contains("follow_dock_tint") && message["follow_dock_tint"].isBool())
        followDock = message["follow_dock_tint"].toBool();
}

double GlassSettings::tintAmount() const
{
    return followDock ? readDockGlassTint() : tint / 100.0;
}

double readDockGlassTint()
{
    static std::string cachedPath;
    static timespec cachedMtime{};
    static off_t cachedSize = -1;
    static double cachedValue = 0.5;

    const std::string path = shellConfigPath();
    if (path.empty())
        return 0.5;
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0)
        return 0.5;
    if (path == cachedPath && st.st_size == cachedSize
        && st.st_mtim.tv_sec == cachedMtime.tv_sec
        && st.st_mtim.tv_nsec == cachedMtime.tv_nsec) {
        return cachedValue;
    }

    double value = 0.5;
    std::ifstream in(path);
    std::string line;
    bool inDock = false;
    while (std::getline(in, line)) {
        const auto first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos || line[first] == '#' || line[first] == ';')
            continue;
        const auto last = line.find_last_not_of(" \t\r");
        const std::string trimmed = line.substr(first, last - first + 1);
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            inDock = (trimmed == "[Dock]");
            continue;
        }
        if (inDock && trimmed.rfind("GlassTint=", 0) == 0) {
            try {
                const double parsed = std::stod(trimmed.substr(10));
                if (std::isfinite(parsed))
                    value = std::clamp(parsed, 0.0, 1.0);
            } catch (...) {
            }
            break;
        }
    }
    cachedPath = path;
    cachedMtime = st.st_mtim;
    cachedSize = st.st_size;
    cachedValue = value;
    return value;
}

GlassMaterial buildGlassMaterial(bool darkMode, double tint, bool dockScale, int blurStrength, double rim)
{
    // Exact built-in material from cutefish-compositor:
    // src/shell/shell_data.cpp (fishuiGlass) + src/shell/dock/dock_window.cpp (DockWindow::glass).
    const double amount = dockGlassAmount(dockScale ? tint : 0.5);
    const auto blend = [amount](double clearValue, double middleValue, double tintedValue) {
        return dockGlassBlend(amount, clearValue, middleValue, tintedValue);
    };

    const double s = std::clamp(blurStrength, 0, 100) / 100.0;
    const double minSigma = 0.76;
    const double midSigma = blend(16.0, 18.0, 24.0);
    const double maxSigma = blend(28.0, 32.0, 40.0);
    const double sigma = (s <= 0.5)
        ? minSigma + (midSigma - minSigma) * (s * 2.0)
        : midSigma + (maxSigma - midSigma) * ((s - 0.5) * 2.0);

    GlassMaterial material;
    // The search sits over dense text windows, so keep the dock's lens, rim,
    // chroma=0, saturation and GlassTint ramp while allowing configurable
    // blurSigma (0 -> 0.76, 50 -> blend(16,18,24), 100 -> blend(28,32,40)).
    // Capsule surfaces pass rim = 0 and draw their own circular Skia rim.
    material.blurSigma = dockGlassFixed(sigma);
    material.bevel = dockGlassFixed(14.0);
    material.depth = dockGlassFixed(16.0);
    material.ior = dockGlassFixed(1.7);
    material.profile = dockGlassFixed(2.5);
    material.displacement = dockGlassFixed(blend(36.0, 36.0, 0.0));
    material.chroma = 0.0;
    material.lightAngle = dockGlassFixed(50.0);
    material.specularIntensity = 0.0;
    material.shininess = dockGlassFixed(42.0);
    material.sheen = 0.0;
    material.ambientOcclusion = 0.0;
    material.ambientOcclusionRadius = dockGlassFixed(4.0);
    material.saturation = dockGlassFixed(blend(1.4, 1.3, 1.0));
    material.rim = dockGlassFixed(std::clamp(rim, 0.0, 1.0));
    double alpha = darkMode ? blend(0.12, 0.29, 0.50) : blend(0.16, 0.25, 0.53);
    double light = darkMode ? blend(0.046, 0.110, 0.190) : blend(0.060, 0.150, 0.530);
    if (!dockScale) {
        // The dock only holds icons, so its scale ends too soon for text.
        const double t = std::clamp(tint, 0.0, 1.0);
        alpha = std::lerp(darkMode ? 0.12 : 0.16, 1.0, t);
        light = std::lerp(darkMode ? 0.046 : 0.060, darkMode ? 0.122 : 0.980, t);
    }
    const double value = light / alpha;
    const double c = dockGlassFixed(dockColorComponent(value));
    material.tintRed = c;
    material.tintGreen = c;
    material.tintBlue = c;
    material.tintAlpha = dockGlassFixed(dockColorComponent(alpha));
    return material;
}

RectF alignRectToPixels(const RectF& rect)
{
    const double left = std::round(rect.x);
    const double top = std::round(rect.y);
    const double right = std::round(rect.right());
    const double bottom = std::round(rect.bottom());
    return {left, top, std::max(0.0, right - left), std::max(0.0, bottom - top)};
}

double capsuleRadius(const RectF& rect)
{
    if (rect.width <= 0.0 || rect.height <= 0.0)
        return 0.0;
    return std::floor(std::min(rect.width, rect.height) * 0.5);
}

Path roundedRectPath(const RectF& rect, double radius, bool continuous)
{
    Path path;
    if (rect.width <= 0.0 || rect.height <= 0.0)
        return path;
    const double halfW = rect.width * 0.5;
    const double halfH = rect.height * 0.5;
    if (!continuous) {
        const double r = std::clamp(radius, 0.0, std::min(halfW, halfH));
        path.addRoundedRect(rect, r, r);
        return path;
    }
    // Exact cubic superellipse from cutefish-compositor shaders/rounded_clip.glsl:
    // cornerExtent = clamp(radius * 1.5, 0, halfSize), (x/rx)^3 + (y/ry)^3 = 1.
    const double rx = std::clamp(radius * 1.5, 0.0, halfW);
    const double ry = std::clamp(radius * 1.5, 0.0, halfH);
    if (rx <= 0.0 || ry <= 0.0) {
        path.addRect(rect);
        return path;
    }
    constexpr int kSteps = 20;
    const double left = rect.x;
    const double top = rect.y;
    const double right = rect.right();
    const double bottom = rect.bottom();
    auto cornerPoint = [&](double cx, double cy, double sx, double sy, double t) {
        const double c = std::cos(t);
        const double s = std::sin(t);
        return PointF{cx + sx * rx * std::cbrt(c * c), cy + sy * ry * std::cbrt(s * s)};
    };
    path.moveTo(left + rx, top);
    path.lineTo(right - rx, top);
    for (int i = 1; i <= kSteps; ++i) {
        const double t = (M_PI * 0.5) * (1.0 - double(i) / kSteps);
        const PointF pt = cornerPoint(right - rx, top + ry, 1.0, -1.0, t);
        path.lineTo(pt.x, pt.y);
    }
    path.lineTo(right, bottom - ry);
    for (int i = 1; i <= kSteps; ++i) {
        const double t = (M_PI * 0.5) * (double(i) / kSteps);
        const PointF pt = cornerPoint(right - rx, bottom - ry, 1.0, 1.0, t);
        path.lineTo(pt.x, pt.y);
    }
    path.lineTo(left + rx, bottom);
    for (int i = 1; i <= kSteps; ++i) {
        const double t = (M_PI * 0.5) * (1.0 - double(i) / kSteps);
        const PointF pt = cornerPoint(left + rx, bottom - ry, -1.0, 1.0, t);
        path.lineTo(pt.x, pt.y);
    }
    path.lineTo(left, top + ry);
    for (int i = 1; i <= kSteps; ++i) {
        const double t = (M_PI * 0.5) * (double(i) / kSteps);
        const PointF pt = cornerPoint(left + rx, top + ry, -1.0, -1.0, t);
        path.lineTo(pt.x, pt.y);
    }
    path.close();
    return path;
}

void paintPillSurface(Painter& p, const RectF& pillRect, bool darkMode, bool nativeGlass, double radius,
                      bool continuous)
{
    const RectF aligned = alignRectToPixels(pillRect);
    const double r = std::clamp(std::round(radius), 0.0, capsuleRadius(aligned));
    const Path pillPath = roundedRectPath(aligned, r, continuous);

    // Signature vertical scrim: nearly opaque black at the top
    // fading into warm translucent glass along the lower edge.
    // No client border is painted; the compositor's glass rim provides the sole edge.
    if (darkMode) {
        Canvas2D c(p);
        c.save();
        c.clipToPath(pillPath);
        if (nativeGlass) {
            c.fillLinearGradient(
                {
                    {0.00, {0.0, 0.0, 0.0, 0.86}},
                    {0.15, {0.0, 0.0, 0.0, 0.82}},
                    {0.50, {0.0, 0.0, 0.0, 0.62}},
                    {0.88, {0.04, 0.03, 0.03, 0.39}},
                    {1.00, {0.06, 0.04, 0.04, 0.34}},
                },
                {aligned.x, aligned.y}, {aligned.x, aligned.bottom()}, true, true);
        } else {
            // Headless / non-Wayland fallback keeps a strictly monotonic vertical
            // luminance ramp (top 10% < mid 50% < bottom 90%).
            c.fillLinearGradient(
                {
                    {0.00, {0.02, 0.02, 0.02, 0.96}},
                    {0.12, {0.03, 0.03, 0.035, 0.95}},
                    {0.50, {0.09, 0.085, 0.095, 0.92}},
                    {0.88, {0.20, 0.175, 0.165, 0.88}},
                    {1.00, {0.24, 0.21, 0.195, 0.86}},
                },
                {aligned.x, aligned.y}, {aligned.x, aligned.bottom()}, true, true);
        }
        c.restore();

    } else {
        // Light mode counterpart (no dark scrim, translucent frosted pill).
        p.fillPath(pillPath, LinearGradient::vertical(
            aligned,
            Color::rgb(0xf8faff).withAlpha(nativeGlass ? 0.62 : 0.92),
            Color::rgb(0xeef2f8).withAlpha(nativeGlass ? 0.48 : 0.86)));

    }
}

void paintCapsuleRim(Painter& p, const RectF& rect, double radius, bool darkMode)
{
    const RectF aligned = alignRectToPixels(rect);
    const double r = std::clamp(std::round(radius), 0.0, capsuleRadius(aligned));
    if (aligned.width < 4.0 || aligned.height < 4.0 || r < 2.0)
        return;

    // Matches cutefish-compositor src/render/shaders/glass_fragment_shader.glsl:160-205
    // (uRim = 1.0, uRimReflects = 0.0), verified against real DP-1 2560x1440 pixels:
    // - Dock top (50,81,85)->(144,162,164), bottom (38,71,74)->(74,102,104), left (33,61,62)->(18,42,43)
    // - Card top (37,37,37)->(142,142,142), glow +16/+9/+4/+2/+1, bottom (34)->(72)/(28), left (33)->(17)
    // On a true circular capsule, n_y is linear in y, so a single vertical gradient
    // reproduces both lit(n_y) = |n_y| * mix(1.0, 0.35, 0.5 + 0.5 * n_y) and
    // shade(n_y) = 1.0 - 0.7 * n_y^2 analytically around the entire semicircle.
    const double s = std::max(1.0, p.scale());
    const double shadeW = std::max(0.5, 1.0 / s);
    const double litStart = shadeW;
    const double litW = std::max(0.75, 1.0 / s);
    const double litEnd = litStart + litW;

    auto ringPath = [&](double a, double b) {
        Path path;
        path.setFillRule(Path::FillRule::EvenOdd);
        const RectF outer{aligned.x + a, aligned.y + a, aligned.width - 2.0 * a, aligned.height - 2.0 * a};
        if (outer.width <= 0.0 || outer.height <= 0.0)
            return path;
        const double ro = std::clamp(r - a, 0.0, std::min(outer.width, outer.height) * 0.5);
        path.addRoundedRect(outer, ro, ro);
        const RectF inner{aligned.x + b, aligned.y + b, aligned.width - 2.0 * b, aligned.height - 2.0 * b};
        if (inner.width > 0.0 && inner.height > 0.0) {
            const double ri = std::clamp(r - b, 0.0, std::min(inner.width, inner.height) * 0.5);
            path.addRoundedRect(inner, ri, ri);
        }
        return path;
    };

    auto litStops = [](double peak) -> std::vector<GradientStopF> {
        return {
            {0.000, {1.0, 1.0, 1.0, 1.000 * peak}},
            {0.125, {1.0, 1.0, 1.0, 0.689 * peak}},
            {0.250, {1.0, 1.0, 1.0, 0.419 * peak}},
            {0.375, {1.0, 1.0, 1.0, 0.189 * peak}},
            {0.500, {1.0, 1.0, 1.0, 0.000}},
            {0.625, {1.0, 1.0, 1.0, 0.148 * peak}},
            {0.750, {1.0, 1.0, 1.0, 0.256 * peak}},
            {0.875, {1.0, 1.0, 1.0, 0.323 * peak}},
            {1.000, {1.0, 1.0, 1.0, 0.350 * peak}},
        };
    };

    const PointF gStart{aligned.x, aligned.y};
    const PointF gEnd{aligned.x, aligned.bottom()};
    const Path outerClip = roundedRectPath(aligned, r, false);
    const double glowScale = darkMode ? 1.0 : 0.35;

    Canvas2D c(p);
    c.save();
    c.clipToPath(outerClip);

    // 1. Soft inner glow (0.075 * exp(-d / 1.7) * lit, Screen).
    c.setComposite(Canvas2D::Composite::Screen);
    for (const auto& [a, b, alpha] : std::array<std::tuple<double, double, double>, 3>{{
             {litStart, litEnd + 1.0 / s, 0.055 * glowScale},
             {litEnd + 1.0 / s, litEnd + 2.0 / s, 0.031 * glowScale},
             {litEnd + 2.0 / s, litEnd + 3.5 / s, 0.015 * glowScale},
         }}) {
        c.save();
        c.clipToPath(ringPath(a, b));
        c.fillLinearGradient(litStops(alpha), gStart, gEnd, true, true);
        c.restore();
    }

    // 2. Crisp hairline (0.43 * lit, Screen).
    c.save();
    c.clipToPath(ringPath(litStart, litEnd));
    c.fillLinearGradient(litStops(0.43), gStart, gEnd, true, true);
    c.restore();

    // 3. Outer 1 px dark edge (stronger on vertical ends, subtle on top/bottom).
    c.setComposite(Canvas2D::Composite::SourceOver);
    const double shadePeak = darkMode ? 0.47 : 0.20;
    const std::vector<GradientStopF> shadeStops = {
        {0.000, {0.0, 0.0, 0.0, 0.300 * shadePeak}},
        {0.250, {0.0, 0.0, 0.0, 0.825 * shadePeak}},
        {0.500, {0.0, 0.0, 0.0, 1.000 * shadePeak}},
        {0.750, {0.0, 0.0, 0.0, 0.825 * shadePeak}},
        {1.000, {0.0, 0.0, 0.0, 0.300 * shadePeak}},
    };
    c.save();
    c.clipToPath(ringPath(0.0, shadeW));
    c.fillLinearGradient(shadeStops, gStart, gEnd, true, true);
    c.restore();

    c.restore();
}

void paintCardSurface(Painter& p, const RectF& cardRect, bool darkMode, bool nativeGlass, double radius,
                      bool continuous)
{
    if (nativeGlass || cardRect.width <= 1.0 || cardRect.height <= 1.0)
        return;
    const RectF aligned = alignRectToPixels(cardRect);
    const double r = std::clamp(std::round(radius), 0.0, capsuleRadius(aligned));
    p.fillPath(roundedRectPath(aligned, r, continuous),
               darkMode ? Color::rgb(0x1f1f24).withAlpha(.84)
                        : Color::rgb(0xfafcff).withAlpha(.92));
}

void drawModeIcon(Painter& p, int modeIndex, PointF center, Color color, double size)
{
    const double s = size / 24.0;
    const ColorF stroke{color.r / 255.0, color.g / 255.0, color.b / 255.0, color.a / 255.0};
    const double lw = std::max(1.25, 1.75 * s);
    Path glyph;

    if (modeIndex == 0) {
        glyph = appsGlyph(s);
    } else if (modeIndex == 1) {
        // Files: clean smooth rounded folder outline with NO inner horizontal line.
        glyph.moveTo(3.0 * s, 8.2 * s);
        glyph.quadTo(3.0 * s, 5.8 * s, 5.4 * s, 5.8 * s);
        glyph.lineTo(8.8 * s, 5.8 * s);
        glyph.quadTo(9.9 * s, 5.8 * s, 10.6 * s, 6.7 * s);
        glyph.lineTo(11.6 * s, 7.9 * s);
        glyph.quadTo(12.2 * s, 8.5 * s, 13.1 * s, 8.5 * s);
        glyph.lineTo(18.6 * s, 8.5 * s);
        glyph.quadTo(21.0 * s, 8.5 * s, 21.0 * s, 10.9 * s);
        glyph.lineTo(21.0 * s, 16.6 * s);
        glyph.quadTo(21.0 * s, 19.0 * s, 18.6 * s, 19.0 * s);
        glyph.lineTo(5.4 * s, 19.0 * s);
        glyph.quadTo(3.0 * s, 19.0 * s, 3.0 * s, 16.6 * s);
        glyph.close();
    } else if (modeIndex == 2) {
        // Actions: two stacked rounded diamonds.
        glyph.moveTo(10.8 * s, 3.9 * s);
        glyph.quadTo(12.0 * s, 3.1 * s, 13.2 * s, 3.9 * s);
        glyph.lineTo(19.6 * s, 7.9 * s);
        glyph.quadTo(20.7 * s, 8.6 * s, 19.6 * s, 9.3 * s);
        glyph.lineTo(13.2 * s, 13.3 * s);
        glyph.quadTo(12.0 * s, 14.1 * s, 10.8 * s, 13.3 * s);
        glyph.lineTo(4.4 * s, 9.3 * s);
        glyph.quadTo(3.3 * s, 8.6 * s, 4.4 * s, 7.9 * s);
        glyph.close();

        glyph.moveTo(3.9 * s, 13.6 * s);
        glyph.lineTo(10.8 * s, 18.0 * s);
        glyph.quadTo(12.0 * s, 18.8 * s, 13.2 * s, 18.0 * s);
        glyph.lineTo(20.1 * s, 13.6 * s);
    } else {
        // Clipboard: two overlapping rounded document sheets (open back sheet +
        // crisp front sheet, tilted gently in spirit of reference).
        glyph.addRoundedRect({10.2 * s, 7.8 * s, 8.8 * s, 11.4 * s}, 2.1 * s, 2.1 * s);
        glyph.moveTo(9.4 * s, 16.0 * s);
        glyph.lineTo(7.4 * s, 16.6 * s);
        glyph.quadTo(5.4 * s, 17.1 * s, 4.9 * s, 15.1 * s);
        glyph.lineTo(3.4 * s, 8.6 * s);
        glyph.quadTo(2.9 * s, 6.6 * s, 4.9 * s, 6.0 * s);
        glyph.lineTo(10.4 * s, 4.6 * s);
        glyph.quadTo(12.4 * s, 4.1 * s, 12.9 * s, 6.1 * s);
        glyph.lineTo(13.2 * s, 7.0 * s);
    }

    glyph.translate(center.x - 12.0 * s, center.y - 12.0 * s);
    Canvas2D c(p);
    c.save();
    c.setStrokeColor(stroke);
    c.setLineWidth(lw);
    c.setLineCap(LineCap::Round);
    c.setLineJoin(LineJoin::Round);
    c.strokePath(glyph);
    c.restore();
}

void drawMicrophoneIcon(Painter& p, PointF center, Color color, double scale)
{
    // Proportions for a pill 64 px high: 10.5 x 15.7 px.
    Path glyph;
    glyph.addRoundedRect({-2.75, -7.85, 5.5, 9.5}, 2.75, 2.75);
    glyph.arcTo({-5.25, -4.3, 10.5, 8.4}, 180.0, 180.0);
    glyph.moveTo(0.0, 4.1);
    glyph.lineTo(0.0, 7.6);
    glyph.moveTo(-2.7, 7.6);
    glyph.lineTo(2.7, 7.6);
    glyph = glyph.transformed(base::AffineTransform::fromScale(scale, scale));
    glyph.translate(center.x, center.y);

    const ColorF stroke{color.r / 255.0, color.g / 255.0, color.b / 255.0, color.a / 255.0};
    Canvas2D c(p);
    c.save();
    c.setStrokeColor(stroke);
    c.setLineWidth(1.38 * scale);
    c.setLineCap(LineCap::Round);
    c.setLineJoin(LineJoin::Round);
    c.strokePath(glyph);
    c.restore();
}

void drawEllipsisIcon(Painter& p, PointF center, Color color, double scale)
{
    const double r = 1.45 * scale;
    for (int i = -1; i <= 1; ++i)
        p.fillEllipse({center.x + i * 4.9 * scale - r, center.y - r, r * 2.0, r * 2.0}, color);
}

void drawCaretGlow(Painter& p, const RectF& caretRect, const RectF& pillRect, bool darkMode, double opacity,
                   bool continuous, double pillRadius)
{
    const double a = std::clamp(opacity, 0.0, 1.0);
    if (a <= 0.004)
        return;

    const RectF aligned = alignRectToPixels(pillRect);
    const double maxR = capsuleRadius(aligned);
    const double pillR = pillRadius >= 0.0 ? std::clamp(std::round(pillRadius), 0.0, maxR) : maxR;
    const Path pillClip = roundedRectPath(aligned, pillR, continuous);

    Path caretPath;
    const double rx = caretRect.width * 0.5;
    caretPath.addRoundedRect(caretRect, rx, rx);

    Canvas2D c(p);
    c.save();
    c.clipToPath(pillClip);
    if (darkMode) {
        // Two-tone vertical halo measured in I3, I4 and M2:
        // cool blue-white top -> crisp white center -> warm amber bottom.
        const double gradTop = caretRect.y - 10.0;
        const double gradBot = caretRect.bottom() + 10.0;

        auto drawGlowLayer = [&](double blur, ColorF col, double alphaScale) {
            c.setFillColor({col.red, col.green, col.blue, col.alpha * alphaScale * a});
            c.setShadow({0.0, 0.0}, blur * pillRect.height / 64, {col.red, col.green, col.blue, col.alpha * alphaScale * a});
            c.fillPath(caretPath);
        };

        // Upper cool halo (blue-white), masked smoothly downward to transparent.
        c.save();
        c.setComposite(Canvas2D::Composite::Screen);
        c.beginGroup();
        drawGlowLayer(11.5, {0.74, 0.86, 1.00, 0.62}, 1.0);
        drawGlowLayer(6.0,  {0.82, 0.91, 1.00, 0.86}, 1.0);
        c.setShadow({0.0, 0.0}, 0.0, {0.0, 0.0, 0.0, 0.0});
        c.setComposite(Canvas2D::Composite::DestinationIn);
        c.fillLinearGradient(
            {{0.00, {1.0, 1.0, 1.0, 1.0}},
             {0.52, {1.0, 1.0, 1.0, 0.35}},
             {1.00, {1.0, 1.0, 1.0, 0.0}}},
            {caretRect.x, gradTop}, {caretRect.x, gradBot}, true, true);
        c.endGroup();
        c.restore();

        // Lower warm halo (amber-peach), masked smoothly upward to transparent.
        c.save();
        c.setComposite(Canvas2D::Composite::Screen);
        c.beginGroup();
        drawGlowLayer(11.5, {1.00, 0.80, 0.56, 0.62}, 1.0);
        drawGlowLayer(6.0,  {1.00, 0.85, 0.64, 0.86}, 1.0);
        c.setShadow({0.0, 0.0}, 0.0, {0.0, 0.0, 0.0, 0.0});
        c.setComposite(Canvas2D::Composite::DestinationIn);
        c.fillLinearGradient(
            {{0.00, {1.0, 1.0, 1.0, 0.0}},
             {0.48, {1.0, 1.0, 1.0, 0.35}},
             {1.00, {1.0, 1.0, 1.0, 1.0}}},
            {caretRect.x, gradTop}, {caretRect.x, gradBot}, true, true);
        c.endGroup();
        c.restore();

        // Crisp bright inner white bloom + solid core fading with the halo.
        c.setComposite(Canvas2D::Composite::Screen);
        drawGlowLayer(2.8, {1.0, 0.99, 0.97, 0.92}, 1.0);
        c.setShadow({0.0, 0.0}, 0.0, {0.0, 0.0, 0.0, 0.0});
        c.setComposite(Canvas2D::Composite::SourceOver);
        c.setFillColor({1.0, 1.0, 1.0, a});
        c.fillPath(caretPath);
    } else {
        // Subtle cool glow + dark crisp core for light mode, fading together.
        c.setFillColor({0.25, 0.52, 0.96, 0.28 * a});
        c.setShadow({0.0, 0.0}, 3.2, {0.25, 0.52, 0.96, 0.32 * a});
        c.fillPath(caretPath);
        c.setShadow({0.0, 0.0}, 0.0, {0.0, 0.0, 0.0, 0.0});
        c.setFillColor({0.09, 0.10, 0.13, 0.92 * a});
        c.fillPath(caretPath);
    }
    c.restore();
}

} // namespace elegant

// --- ElegantPanel helper views -------------------------------------------

class ElegantPanel::InputField final : public TextField {
public:
    std::function<bool(const KeyEvent&)> handle;
    std::function<void(bool)> showPath;
    std::function<void()> onCaretMoved;
    std::function<void()> onComposed;

    // The input method composes: Chinese, Japanese, Korean, dead keys.
    void textInput(const TextInputEvent& event) override
    {
        TextField::textInput(event);
        if (onComposed)
            onComposed();
    }

    static bool pathKey(uint32_t key)
    {
        return key == 0xffe3 || key == 0xffe4 || key == 0xffeb || key == 0xffec;
    }

    bool keyPress(const KeyEvent& e) override
    {
        const bool handled = handle(e) || TextField::keyPress(e);
        if (onCaretMoved)
            onCaretMoved();
        return handled;
    }

    bool keyRelease(const KeyEvent& e) override
    {
        if (pathKey(e.key))
            showPath(false);
        const bool handled = TextField::keyRelease(e);
        if (onCaretMoved)
            onCaretMoved();
        return handled;
    }

    void pointerPress(const PointerEvent& e) override
    {
        if (text().empty() && e.button == MouseButton::Left) {
            setFocus();
            window()->startMove();
        } else {
            TextField::pointerPress(e);
        }
        if (onCaretMoved)
            onCaretMoved();
    }
};

bool ElegantPanel::browsingApps() const
{
    return mode == 1 && field->text().empty() && !quickMenu;
}

bool ElegantPanel::filtered() const
{
    return form == Form::None && !looking && !quickMenu && !field->text().empty() && facets.size() > 1;
}

bool ElegantPanel::showingMenu() const
{
    return quickMenu && form == Form::None && !looking && !mode && field->text().empty();
}

// Transparent, click-through sibling view stacked above the TextField so the
// glowing caret paints symmetrically over both the pill fill and the edge of
// the placeholder text without intercepting input events.
class ElegantPanel::CaretOverlay final : public View {
public:
    std::function<RectF()> caretRectFn;
    std::function<RectF()> pillRectFn;
    std::function<bool()> darkFn;
    std::function<bool()> activeFn;
    std::function<double()> opacityFn;
    std::function<bool()> continuousFn;
    std::function<double()> pillRadiusFn;

    bool acceptsPointer() const override { return false; }
    bool acceptsFocus() const override { return false; }

protected:
    void paint(Painter& p) override
    {
        if (!activeFn || !activeFn())
            return;
        const double opacity = opacityFn ? opacityFn() : 1.0;
        if (opacity <= 0.004)
            return;
        const RectF caret = caretRectFn();
        const RectF pill = pillRectFn();
        if (caret.height <= 0.0 || pill.width <= 0.0)
            return;
        const bool continuous = continuousFn ? continuousFn() : true;
        const double pillR = pillRadiusFn ? pillRadiusFn() : elegant::capsuleRadius(pill);
        elegant::drawCaretGlow(p, caret, pill, darkFn(), opacity, continuous, pillR);
    }
};

// Transparent root view of the detached card popup window. Clicks outside
// cardRoot dismiss the overlay cleanly.
class ElegantPanel::CardHostView final : public View {
public:
    std::function<void()> onOutsidePress;

    bool acceptsPointer() const override { return true; }
    bool acceptsFocus() const override { return false; }

protected:
    void pointerPress(const PointerEvent& e) override
    {
        if (e.button == MouseButton::Left && onOutsidePress)
            onOutsidePress();
    }
};

class ElegantPanel::CardView final : public View {
public:
    std::function<void(Painter&)> onPaint;
    std::function<void(const PointerEvent&)> onPress;
    std::function<bool(const ScrollEvent&)> onScrollEvent;

    bool acceptsPointer() const override { return true; }
    bool acceptsFocus() const override { return false; }

protected:
    void paint(Painter& p) override
    {
        if (onPaint)
            onPaint(p);
    }
    void pointerPress(const PointerEvent& e) override
    {
        if (onPress)
            onPress(e);
    }
    bool scroll(const ScrollEvent& e) override
    {
        return onScrollEvent ? onScrollEvent(e) : false;
    }
};

// Paints interior card chrome (mode icons, highlights, chips, badges,
// dividers, scrollbar) inside cardContent so elegant::SoftLayer blurs chrome and
// text together.
class ElegantPanel::CardChromeView final : public View {
public:
    std::function<void(Painter&)> onPaint;

    bool acceptsPointer() const override { return false; }
    bool acceptsFocus() const override { return false; }

protected:
    void paint(Painter& p) override
    {
        if (onPaint)
            onPaint(p);
    }
};

// --- ElegantPanel implementation -----------------------------------------

template <class T>
T* ElegantPanel::makeChild(View* parent, RectF frame)
{
    auto view = std::make_unique<T>();
    T* ptr = view.get();
    ptr->setGeometry(frame);
    parent->addChild(std::move(view));
    return ptr;
}

Label* ElegantPanel::makeLabel(View* parent, RectF frame, double size, int weight)
{
    auto* lbl = makeChild<Label>(parent, frame);
    lbl->setFontSize(size);
    lbl->setWeight(weight);
    lbl->setVerticallyCentered(true);
    return lbl;
}

ElegantPanel::ElegantPanel(Window& window, int& serial, History& recent,
                                 std::function<void()> closeCallback, RectF screen)
    : m(screen)
    , host(window)
    , history(recent)
    , generation(serial)
    , closePanel(std::move(closeCallback))
    , openingScreen(screen)
    , isDarkTheme(Theme::current().darkMode)
    , isContinuousCorners(Theme::current().continuousCorners)
    , frames(&window)
    , caretBlinkAnim(&window)
{
    // Commit only the final shape after all frame clients have advanced.
    const bool trace = std::getenv("GALANTIS_SEARCH_FRAME_TRACE");
    if (trace) {
        setFrameDrawnHandler([](const DrawnFrame&) {
#ifdef GALANTIS_SEARCH_GPU_PROBE
            probe::timer.end();
#endif
            std::fprintf(stderr, "GG_DRAW %llu\n", monotonicNs());
        });
    }
    host.setPrepareFrameHandler([this, trace] {
        submitOutline();
        if (trace) {
#ifdef GALANTIS_SEARCH_GPU_PROBE
            probe::timer.begin(host.frameTimeNs());
#endif
            std::fprintf(stderr, "GG_PREPARE %llu\n", monotonicNs());
            const auto& stats = host.frameStatistics();
            const auto pr = pillScreenRect();
            std::fprintf(stderr, "GG_FRAME %llu %llu %llu %llu %llu %.2f %.2f %.2f %.2f %.2f %.2f\n",
                (unsigned long long)host.frameTimeNs(), (unsigned long long)host.refreshNs(),
                (unsigned long long)stats.rendered, (unsigned long long)stats.presented,
                (unsigned long long)stats.discarded, curCardW, curCardH, pr.x, pr.y, pr.width, pr.height);
        }
    });
    host.setBackgroundColor(Color{0, 0, 0, 0});
    host.setUserResizable(false);
    host.setSkipTaskbar(true);
    host.setLevel(WindowLevel::AboveDock);
    host.setResizeAroundCenter(false);
    // Do NOT call setRestoreId: the pill always opens centered at 14% from the
    // top of the primary screen. Any drag only lasts while open.
    // Match min and max size to the fixed morph buffer so the official
    // compositor treats the surface as non-resizable (disables edge snap and
    // maximize previews in SnapDragController while preserving startMove()).
    const SizeF fixedSize{std::ceil(surfaceW), std::ceil(surfaceH)};
    host.setMinimumSize(fixedSize);
    host.setMaximumSize(fixedSize);
    host.resize(fixedSize);
    applyGlassMaterial();
    host.onScreenPositionChanged = [this] {
        if (const auto pos = host.screenPosition()) {
            virtualPillTopLeft = {pos->x + pillInset, pos->y};
            virtualPosInitialized = true;
        }
    };

    frames.advance = [this](double dt) { return advance(dt); };

    // Caret blink loop measured on M2 (1000 ms period with smooth fade-out/in).
    caretBlinkAnim.setDuration(1000ms);
    caretBlinkAnim.setLoops(Animation::Infinite);
    caretBlinkAnim.setEasing(Animation::Easing::Linear);
    caretBlinkAnim.onUpdate = [this](double t) {
        const double next = elegant::caretBlinkOpacity(t);
        if (std::abs(next - caretOpacity) > 0.003) {
            caretOpacity = next;
            syncCaretOverlay();
        }
    };

    debounce.setSingleShot(true);
    debounce.onTimeout = [this] {
        sendIpc({{"op", "query"}, {"id", generation}, {"mode", mode}, {"text", chipPrefix + field->text()}, {"filter", facet}});
    };

    // Main input field inside the pill.
    field = makeChild<InputField>(this, {m.fieldLeftEmpty, 0.0,
                                         m.pillW - m.fieldLeftEmpty - m.fieldRightReserve,
                                         m.pillH});
    field->setFrameVisible(false);
    field->setTextMargins(0, 0);
    field->setMaximumLength(1024);
    chipPillLabel = makeLabel(this, {}, px(12.5), 550);
    chipPillLabel->setTextAlignment(Label::TextAlignment::Center);
    chipPillLabel->setVisible(false);
    field->setFontSize(m.fieldFontSize);
    // Keep native caret off-cycle and fully transparent (via mirror label below)
    // so only our smooth-blinking glowing caret is ever drawn.
    field->setCaretWidth(1.0);
    field->setCursorFlashTime(2000000);
    field->setPlaceholder(tr(kModeHints[0]));
    field->handle = [this](const KeyEvent& e) { return keyDown(e); };
    field->showPath = [this](bool down) {
        if (down == pathHeld)
            return;
        pathHeld = down;
        if (!looking && form == Form::None && !results.empty()) {
            const int activeIdx = selected >= 0 ? selected : 0;
            if (activeIdx < static_cast<int>(results.size()) && results[activeIdx]["path"].isString())
                refresh();
        }
    };
    field->onTextEdited = [this] {
        if (inAssistant()) return;
        if (form == Form::None) {
            recalled = -1;
            quickMenu = false;
            search();
        } else if (form == Form::Params && activeParam >= 0
                   && activeParam < static_cast<int>(actionParams.size())) {
            actionParams[activeParam].value = field->text();
            confirming = false;
            paramNote.clear();
            refresh();
        }
        syncFieldTextMirror();
        resetCaretBlink();
    };
    field->onCaretMoved = [this] {
        if (inAssistant()) return;
        syncFieldTextMirror();
        resetCaretBlink();
    };

    field->onComposed = [this] {
        if (inAssistant()) return;
        syncFieldTextMirror();
        ghost->setOpacity(field->preedit().empty() ? 1.0 : 0.0);
        resetCaretBlink();
    };

    // Click-through text mirror rendered while the TextField's own text/caret
    // color is transparent (no selection, no IME preedit). This guarantees the
    // native TextField caret is 100% invisible with zero double-cursor flash.
    fieldTextMirror = makeLabel(this, field->geometry(), m.fieldFontSize);
    fieldTextMirror->setElide(Label::Elide::Right);
    fieldTextMirror->setVisible(false);

    measure.setFontSize(m.fieldFontSize);
    ghost = makeLabel(this, {}, m.fieldFontSize);
    pillIcon = makeChild<ThemeIcon>(this, {});
    pillIcon->setVisible(false);

    cardWinTop = std::round(m.pillH);
    const double cardSurfW = fixedSize.width;
    const double cardSurfH = std::max(1.0, fixedSize.height - cardWinTop);
    PopupPlacement cardPlacement;
    cardPlacement.anchorRect = {0.0, cardWinTop, cardSurfW, 1.0};
    cardPlacement.anchor = PopupAnchor::TopLeft;
    cardPlacement.gravity = PopupAnchor::BottomRight;
    cardPlacement.offset = {0.0, 0.0};
    cardPlacement.flipX = false;
    cardPlacement.flipY = false;
    cardPlacement.slide = false;
    cardPlacement.resize = false;
    cardWin = Window::createPopup(&host, cardPlacement, false);
    cardWin->setScale(host.scale());
    cardWin->setBackgroundColor(Color{0, 0, 0, 0});
    cardWin->setUserResizable(false);
    cardWin->setMinimumSize({cardSurfW, cardSurfH});
    cardWin->setMaximumSize({cardSurfW, cardSurfH});
    cardWin->resize({cardSurfW, cardSurfH});
    cardWin->setInputTransparent(true);
    cardWin->setOpacity(std::clamp(opacity.x, 0.0, 1.0));
    cardWin->onCloseRequested = [this] { dismiss(); };
    if (appliedCardGlass && !probe::noGlass)
        cardWin->setBackgroundGlass(*appliedCardGlass);
    cardWin->setBackgroundBlur({}, 0);
    cardWin->setBackgroundBlurShape({});

    auto cardHost = std::make_unique<CardHostView>();
    cardHost->setGeometry({0.0, 0.0, cardSurfW, cardSurfH});
    cardHost->onOutsidePress = [this] { dismiss(); };
    View* cardHostPtr = cardHost.get();
    cardWin->setContentView(std::move(cardHost));

    cardRoot = makeChild<CardView>(cardHostPtr, {});
    cardRoot->setVisible(false);
    cardRoot->onPaint = [this](Painter& p) { paintCard(p); };
    cardRoot->onPress = [this](const PointerEvent& e) { cardPointerPress(e); };
    cardRoot->onScrollEvent = [this](const ScrollEvent& e) { return cardScroll(e); };

    // Wrap elegant::SoftLayer inside a rounded-clip container so blurred textures
    // never expose square clamped corners during spring morphs.
    cardClip = makeChild<View>(cardRoot, {});
    cardClip->setClipsChildren(true);
    cardClip->setChildClipRadius(m.cardRadius);
    cardClip->setVisible(false);

    outgoing = makeChild<elegant::SoftLayer>(cardClip, {});
    outgoing->setVisible(false);
    cardBlur = makeChild<elegant::SoftLayer>(cardClip, {});
    cardContent = makeChild<View>(cardClip, {});
    cardContent->setLayered(true);
    cardContent->setClipsChildren(true);
    cardContent->setChildClipRadius(m.cardRadius);
    cardContent->setVisible(false);
    cardChrome = makeChild<CardChromeView>(cardContent, {});
    cardChrome->onPaint = [this](Painter& p) { paintCardChrome(p); };
    scrollClip = makeChild<View>(cardContent, {});
    scrollClip->setClipsChildren(true);
    cardBlur->setVisible(false);

    status = makeLabel(cardContent, {}, px(14.5));
    status->setTextAlignment(Label::TextAlignment::Center);

    for (size_t i = 0; i < menuTitles.size(); ++i) {
        menuTitles[i] = makeLabel(cardContent, {}, px(15.0), 500);
        menuTitles[i]->setText(tr(kMenuLabels[i]));
        menuHints[i] = makeLabel(cardContent, {}, px(12.5), 450);
        menuHints[i]->setText(kMenuShortcuts[i]);
        menuHints[i]->setTextAlignment(Label::TextAlignment::Right);
    }

    for (auto& chip : chips) {
        chip = makeLabel(cardContent, {}, px(11.5), 500);
        chip->setTextAlignment(Label::TextAlignment::Center);
        chip->setElide(Label::Elide::Right);
    }

    previewTitle = makeLabel(cardContent, {}, px(17.5), 600);
    previewBody = makeLabel(cardContent, {}, px(14.0));
    previewBody->setWrap(true);
    previewBody->setVerticallyCentered(false);
    previewHelp = makeLabel(cardContent, {}, px(11.5));
    previewHelp->setText(tr("↑ ↓  Navigate     Esc  Back     Ctrl+C  Copy     Enter  Open"));

    // Welcome / Help overlay widgets (shown on first run, "?" or "/ajuda").
    welcomeHeading = makeLabel(cardContent, {}, px(17.5), 650);
    welcomeHeading->setText(tr("Welcome to Search"));
    static constexpr std::array<const char*, 3> kWelcomeTitles = {{
        trNoop("Browse by mode"),
        trNoop("Actions and quick keys"),
        trNoop("Filter and history"),
    }};
    static constexpr std::array<const char*, 3> kWelcomeDescs = {{
        trNoop("Ctrl+1 Applications · Ctrl+2 Files · Ctrl+3 Actions · Ctrl+4 Clipboard."),
        trNoop("Run actions right from the search, and use Ctrl+K to create quick keys."),
        trNoop("/ to filter by type · ↑ for recent searches · Ctrl+Y for a preview."),
    }};
    for (size_t i = 0; i < 3; ++i) {
        welcomeTitles[i] = makeLabel(cardContent, {}, px(13.5), 600);
        welcomeTitles[i]->setText(tr(kWelcomeTitles[i]));
        welcomeDescs[i] = makeLabel(cardContent, {}, px(11.8), 400);
        welcomeDescs[i]->setText(tr(kWelcomeDescs[i]));
        welcomeDescs[i]->setWrap(true);
    }
    welcomePrivacy = makeLabel(cardContent, {}, px(11.0), 400);
    welcomePrivacy->setText(tr("Your searches, index and usage stay on this computer. Web search and the online dictionary "
                                  "only use the network when you ask."));
    welcomePrivacy->setWrap(true);
    welcomePrefsBtn = makeLabel(cardContent, {}, px(12.0), 550);
    welcomePrefsBtn->setText(tr("Search Preferences"));
    welcomePrefsBtn->setTextAlignment(Label::TextAlignment::Center);
    welcomeContinueBtn = makeLabel(cardContent, {}, px(12.8), 600);
    welcomeContinueBtn->setText(tr("Continue"));
    welcomeContinueBtn->setTextAlignment(Label::TextAlignment::Center);

    for (size_t i = 0; i < 4; ++i) {
        // Sentence prefixes and token chips live inside the pill itself.
        paramPrefixLbls[i] = makeLabel(this, {}, px(13.0), 480);
        paramPrefixLbls[i]->setVerticallyCentered(true);
        paramPrefixLbls[i]->setVisible(false);
        paramChipLbls[i] = makeLabel(this, {}, px(12.8), 550);
        paramChipLbls[i]->setTextAlignment(Label::TextAlignment::Center);
        paramChipLbls[i]->setVerticallyCentered(true);
        paramChipLbls[i]->setElide(Label::Elide::Right);
        paramChipLbls[i]->setVisible(false);
        // Only contextual suggestions live inside the detached card.
        paramSugLbls[i] = makeLabel(cardContent, {}, px(13.0), 480);
        paramSugLbls[i]->setVerticallyCentered(true);
        paramSugLbls[i]->setElide(Label::Elide::Right);
        paramSugLbls[i]->setVisible(false);
    }
    paramActionIcon = makeChild<ThemeIcon>(this, {});
    paramActionIcon->setVisible(false);

    picture = makeChild<ImageView>(cardContent, {});
    picture->setFillMode(ImageView::FillMode::PreserveAspectFit);
    picture->setAutoTransform(true);

    for (int i = 0; i < elegant::Metrics::rowPoolCapacity; ++i) {
        RowWidgets rw;
        rw.section = makeLabel(scrollClip, {}, px(11.5), 600);
        rw.icon = makeChild<ThemeIcon>(scrollClip, {});
        rw.thumbWrap = makeChild<View>(scrollClip, {});
        rw.thumbWrap->setClipsChildren(true);
        rw.thumbWrap->setChildClipRadius(px(6.0));
        rw.thumbWrap->setVisible(false);
        rw.thumb = makeChild<ImageView>(rw.thumbWrap, {});
        rw.thumb->setFillMode(ImageView::FillMode::PreserveAspectFit);
        rw.thumb->setAutoTransform(true);
        rw.ownerWrap = makeChild<CardChromeView>(scrollClip, {});
        rw.ownerWrap->setVisible(false);
        rw.ownerWrap->onPaint = [this, i](Painter& p) {
            if (!rows[i].ownerWrap) return;
            const RectF br = rows[i].ownerWrap->localRect();
            const Color bg = isDarkTheme ? Color::rgb(0x1a1d24).withAlpha(0.92) : Color::rgb(0xffffff).withAlpha(0.94);
            const Color rim = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.24) : Color::rgb(0x000000).withAlpha(0.16);
            p.fillRoundedRect(br, px(4.5), bg);
            p.strokeRoundedRect(br, px(4.5), rim, 1);
        };
        rw.ownerIcon = makeChild<ThemeIcon>(rw.ownerWrap, {});
        rw.title = makeLabel(scrollClip, {}, px(14.0), 500);
        rw.title->setElide(Label::Elide::Right);
        rw.detail = makeLabel(scrollClip, {}, px(11.5), 400);
        rw.detail->setElide(Label::Elide::Right);
        rw.badge = makeLabel(scrollClip, {}, px(9.0), 500);
        rw.badge->setTextAlignment(Label::TextAlignment::Center);
        rows[i] = rw;
    }

    busy = makeLabel(this, {}, 8.0 * unit, 650);
    busy->setColor(Color::rgb(0xffffff));
    busy->setTextAlignment(Label::TextAlignment::Center);
    busy->setVisible(false);
    answerPane = makeChild<CardChromeView>(this, {});
    answerPane->setClipsChildren(true);
    answerPane->setVisible(false);
    answerPane->onPaint = [this](Painter& p) { paintAnswer(p); };
    summary = makeLabel(answerPane, {}, 10 * unit, 500);
    detail = makeLabel(answerPane, {}, 10 * unit, 500);
    detail->setWrap(true);
    for (auto label : {summary, detail}) label->setColor(Color::rgb(0xffffff));
    answerBlur = makeChild<elegant::SoftLayer>(this, {});
    answerBlur->setVisible(false);
    raiseChild(field);

    // Transparent overlay stacked on top of the field for the glowing caret.
    caretOverlay = makeChild<CaretOverlay>(this, {0, 0, m.pillW, m.pillH});
    caretOverlay->pillRectFn = [this] { return pillRect(); };
    caretOverlay->darkFn = [this] { return isDarkTheme; };
    caretOverlay->continuousFn = [this] { return isPillCapsule() ? false : isContinuousCorners; };
    caretOverlay->pillRadiusFn = [this] { return effectivePillRadius(pillRect()); };
    caretOverlay->opacityFn = [this] { return caretOpacity; };
    caretOverlay->activeFn = [this] {
        return visible && !inAssistant() && !closing && (form == Form::None || form == Form::Params)
            && !looking && !field->hasSelection() && field->preedit().empty();
    };
    caretOverlay->caretRectFn = [this] {
        const RectF pr = pillRect();
        const double x = pr.x + caretLogicalX();
        const double ch = (form == Form::Params) ? px(16.5) : m.caretHeight;
        const double y = pr.y + (m.pillH - ch) * 0.5;
        return RectF{x, y, m.caretWidth, ch};
    };

    thumbTimer.setSingleShot(true);
    thumbTimer.onTimeout = [this] {
        if (visible && !closing && !results.empty() && thumbRetries < 5) {
            ++thumbRetries;
            requestThumbs();
        }
    };

    indexingBadge = makeLabel(this, {}, px(10.5), 500);
    indexingBadge->setTextAlignment(Label::TextAlignment::Right);
    indexingBadge->setVisible(false);

    indexPollTimer.setSingleShot(true);
    indexPollTimer.onTimeout = [this] {
        if (visible && !closing && Application::instance()
            && Application::instance()->platform() == Application::Platform::Wayland) {
            sendIpc({{"op", "status"}});
        }
    };

    updateWindowGeometry(0.0, 0.0, false);
    submitOutline();
}

ElegantPanel::~ElegantPanel()
{
    if (std::getenv("GALANTIS_SEARCH_FRAME_TRACE"))
        setFrameDrawnHandler(nullptr);
    host.setPrepareFrameHandler({});
    host.onScreenPositionChanged = {};
    // Destroy child xdg_popup before its parent toplevel surface tears down.
    cardRoot = nullptr;
    cardClip = nullptr;
    outgoing = nullptr;
    cardBlur = nullptr;
    cardContent = nullptr;
    cardChrome = nullptr;
    scrollClip = nullptr;
    status = nullptr;
    previewTitle = nullptr;
    previewBody = nullptr;
    previewHelp = nullptr;
    welcomeHeading = nullptr;
    welcomeTitles.fill(nullptr);
    welcomeDescs.fill(nullptr);
    welcomePrivacy = nullptr;
    welcomePrefsBtn = nullptr;
    welcomeContinueBtn = nullptr;
    paramPrefixLbls.fill(nullptr);
    paramChipLbls.fill(nullptr);
    paramSugLbls.fill(nullptr);
    paramActionIcon = nullptr;
    indexingBadge = nullptr;
    picture = nullptr;
    menuTitles.fill(nullptr);
    menuHints.fill(nullptr);
    chips.fill(nullptr);
    rows.fill({});
    if (cardWin) {
        cardWin->onCloseRequested = {};
        cardWin.reset();
    }
}

void ElegantPanel::resetToScreenCenter()
{
    virtualPillTopLeft = {
        openingScreen.x + (openingScreen.width - m.pillW) * 0.5,
        openingScreen.y + 0.14 * openingScreen.height,
    };
    virtualPosInitialized = true;
}

void ElegantPanel::notifyScreenDragged(PointF newPillTopLeft)
{
    virtualPillTopLeft = newPillTopLeft;
    virtualPosInitialized = true;
}

RectF ElegantPanel::pillScreenRect() const
{
    const auto r = pillRect();
    return {virtualPillTopLeft.x + r.x - pillInset, virtualPillTopLeft.y + r.y, r.width, r.height};
}

PointF ElegantPanel::windowPoint(PointF pt) const
{
    return {pt.x + pillInset, pt.y};
}

RectF ElegantPanel::cardScreenRect() const
{
    if (!cardRoot || !cardRoot->isVisible() || curCardH <= 0.5 || curCardW <= 0.5)
        return {};
    const RectF cr = elegant::alignRectToPixels(cardRoot->geometry());
    return {virtualPillTopLeft.x + cr.x - pillInset,
            virtualPillTopLeft.y + cardWinTop + cr.y,
            cr.width, cr.height};
}

void ElegantPanel::hideCard()
{
    cardRoot->setVisible(false);
    if (cardWin && !cardWinInputTransparent) {
        cardWinInputTransparent = true;
        cardWin->setInputTransparent(true);
    }
}

void ElegantPanel::syncCardOpacity()
{
    const double winAlpha = std::clamp(opacity.x, 0.0, 1.0);
    const double cardAlpha = std::clamp(clarity.x, 0.0, 1.0);
    if (host.backgroundGlassAvailable()) {
        if (cardWin)
            cardWin->setOpacity(winAlpha * cardAlpha);
        if (cardRoot)
            cardRoot->setOpacity(1.0);
    } else {
        if (cardWin)
            cardWin->setOpacity(winAlpha);
        if (cardRoot)
            cardRoot->setOpacity(cardAlpha);
    }
}

void ElegantPanel::retainContent()
{
    if (activeCardKind == CardKind::None || !cardContent->isVisible() || pending)
        return;
    if (!probe::noContent) outgoing->capture(*cardContent, 3.7);
    outgoing->setGeometry(cardContent->geometry());
    outgoing->setVisible(true);
    incoming = motion::Spring(0);
    incoming.aim(1, {29.5, .83});
    cardBlur->mix(*cardContent, 0);
    cardBlur->invalidate();
    frames.start();
}

void ElegantPanel::markCardContentChanged()
{
    if (!cardBlur)
        return;
    if (!outgoing->isVisible() && !cardBlur->isVisible()
        && clarity.x >= 0.999 && incoming.x >= 0.999) {
        if (!pending && cardContent->isVisible())
            cardContent->setOpacity(1.0);
        return;
    }
    const double amount = std::clamp(incoming.x, 0., 1.);
    // Two-stage content handoff so outgoing text/icons clear completely before
    // incoming content appears (fixes Menu -> Grid legible overlap and stale blur).
    constexpr double kOutPhase = 0.35;
    if (outgoing->isVisible()) {
        if (amount >= kOutPhase) {
            outgoing->setOpacity(0.0);
            outgoing->setVisible(false);
            outgoing->invalidate();
        } else {
            outgoing->setOpacity(1.0 - amount / kOutPhase);
        }
    }
    if (!pending && cardContent->isVisible()) {
        // Incoming content fades in cleanly without a synchronous mid-morph
        // cardBlur->grab() (which spiked grid/list transitions to 16-42 ms).
        if (cardBlur->isVisible()) {
            cardBlur->setVisible(false);
            cardBlur->invalidate();
        }
        const double u = (outgoing->isVisible() || amount < kOutPhase)
            ? 0.0
            : std::clamp((amount - kOutPhase) / (1.0 - kOutPhase), 0.0, 1.0);
        cardContent->setOpacity(u);
    }
}

void ElegantPanel::updateCardPlacement(double gapY)
{
    const auto pr = pillRect();
    const double centerX = pr.x + pr.width * 0.5;
    const double localY = pr.bottom() + gapY - cardWinTop;
    const RectF cr = elegant::alignRectToPixels({centerX - curCardW * 0.5, localY, curCardW, curCardH});
    const bool show = cr.width >= 2.0 && cr.height >= 2.0;
    cardRoot->setGeometry(cr);
    cardRoot->setVisible(show);
    if (cardWin && cardWinInputTransparent == show) {
        cardWinInputTransparent = !show;
        cardWin->setInputTransparent(cardWinInputTransparent);
    }
}

double ElegantPanel::effectivePillRadius(const RectF& pr) const
{
    const double maxR = elegant::capsuleRadius(pr);
    // Single-piece capsule states (pill, Suggest, Working, Searching, and the
    // return morph to Idle) always derive radius directly from current height.
    if (phase != Phase::Response)
        return maxR;
    return std::clamp(std::round(body.radius.x), 0.0, maxR);
}

double ElegantPanel::effectiveCardRadius(const RectF& cr) const
{
    const double maxR = elegant::capsuleRadius(cr);
    if (activeCardKind == CardKind::ResultsButton)
        return maxR;
    return std::clamp(std::round(card.radius.x), 0.0, maxR);
}

void ElegantPanel::submitOutline()
{
    syncGlassMaterials();
    const auto pr = pillRect();
    const double pillR = effectivePillRadius(pr);
    const bool pillCapsule = isPillCapsule();
    const bool cardCapsule = isCardCapsule();
    const bool cardShown = cardRoot && cardRoot->isVisible()
        && cardRoot->geometry().width >= 2.0 && cardRoot->geometry().height >= 2.0;
    const auto cr = cardShown ? elegant::alignRectToPixels(cardRoot->geometry()) : RectF{};
    const double cardR = cardShown ? effectiveCardRadius(cr) : 0.0;
    const Contours current{pr, cr, pillR, cardR, pillCapsule, cardCapsule};
    if (current == submitted) return;
    submitted = current;

    // Capsules (pill, Suggest, Working, Searching, ResultsButton) send a true
    // circular path to set_shape + set_body_shape with compositor rim = 0 and
    // draw their own matching circular Skia rim. Non-capsule cards and the
    // expanded Response pane keep the system continuous corners and Dock rim.
    const bool pillContinuous = pillCapsule ? false : isContinuousCorners;
    const Path pillOutline = elegant::roundedRectPath(pr, pillR, pillContinuous);
    host.setBodyShape(pillOutline);
    submittedBodyShapePillRadius = pillR;
    submittedBodyShapeCircular = !pillContinuous;
    if (probe::noGlass) return;
    host.setBackgroundBlur(pr, pillR);
    submittedBlurPillRadius = pillR;
    host.setBackgroundBlurShape(pillCapsule ? pillOutline : Path{});
    submittedPillShapeCircular = pillCapsule;
    if (cardWin) {
        if (cardShown && cardR >= 1.0) {
            cardWin->setBackgroundBlur(cr, cardR);
            submittedBlurCardRadius = cardR;
            cardWin->setBackgroundBlurShape(cardCapsule ? elegant::roundedRectPath(cr, cardR, false) : Path{});
            submittedCardShapeCircular = cardCapsule;
        } else {
            cardWin->setBackgroundBlur({}, 0);
            submittedBlurCardRadius = 0.0;
            cardWin->setBackgroundBlurShape({});
            submittedCardShapeCircular = false;
        }
        cardWin->requestPaint();
    }
}

void ElegantPanel::syncGlassMaterials()
{
    const auto pillMat = elegant::buildGlassMaterial(
        isDarkTheme, glassTint, glass.followDock, glass.blur, isPillCapsule() ? 0.0 : 1.0);
    if (!appliedPillGlass || !(*appliedPillGlass == pillMat)) {
        appliedPillGlass = pillMat;
        if (!probe::noGlass)
            host.setBackgroundGlass(pillMat);
    }
    const auto cardMat = elegant::buildGlassMaterial(
        isDarkTheme, glassTint, glass.followDock, glass.blur, isCardCapsule() ? 0.0 : 1.0);
    if (!appliedCardGlass || !(*appliedCardGlass == cardMat)) {
        appliedCardGlass = cardMat;
        if (!probe::noGlass && cardWin)
            cardWin->setBackgroundGlass(cardMat);
    }
}

void ElegantPanel::applyGlassMaterial()
{
    isDarkTheme = Theme::current().darkMode;
    isContinuousCorners = Theme::current().continuousCorners;
    glass = elegant::readGlassSettings();
    glassTint = glass.tintAmount();
    syncGlassMaterials();
}

RectF ElegantPanel::pillRect() const
{
    return elegant::alignRectToPixels({(surfaceW - body.width.x) / 2, body.y.x, body.width.x, body.height.x});
}

RectF ElegantPanel::cardRect() const
{
    if (curCardH <= 0.5 || curCardW <= 0.5)
        return {};
    return {0.0, 0.0, curCardW, curCardH};
}

double ElegantPanel::caretLogicalX() const
{
    const RectF pr = pillRect();
    const double baseX = (form == Form::Params || !chipPrefix.empty())
        ? (field->geometry().x - pr.x)
        : ((mode > 0 && form == Form::None) ? m.fieldLeftMode : m.fieldLeftEmpty);
    const double caretBaseX = baseX - (form == Form::Params ? 0.0 : m.caretGapToText);
    const std::string& full = field->text();
    if (full.empty())
        return caretBaseX;
    const size_t pos = std::min(field->cursorPosition(), full.size());
    if (pos == 0)
        return caretBaseX;
    measure.setFontSize(form == Form::Params ? px(12.8) : m.fieldFontSize);
    measure.setText(full.substr(0, pos));
    const double adv = measure.sizeHint().width;
    measure.setFontSize(m.fieldFontSize);
    const double maxOffset = field->geometry().width - px(2.0);
    return baseX + std::clamp(adv + 1.0, 0.0, std::max(0.0, maxOffset));
}

void ElegantPanel::syncCaretOverlay()
{
    if (caretOverlay)
        caretOverlay->requestPaint();
}

void ElegantPanel::syncFieldTextMirror()
{
    if (!field || !fieldTextMirror)
        return;
    const Color fieldInk = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.96) : Color::rgb(0x15171a).withAlpha(0.96);
    const bool useNativeText = (form == Form::Params) || field->hasSelection() || !field->preedit().empty();
    if (useNativeText) {
        field->setTextColor(fieldInk);
        fieldTextMirror->setVisible(false);
    } else {
        // Transparent text color hides the TextField's native caret completely
        // while keeping the placeholder visible (setPlaceholderColor is separate).
        field->setTextColor(Color{0, 0, 0, 0});
        fieldTextMirror->setGeometry(field->geometry());
        fieldTextMirror->setColor(fieldInk);
        fieldTextMirror->setText(field->text());
        fieldTextMirror->setVisible(!field->text().empty());
    }
}

void ElegantPanel::resetCaretBlink()
{
    caretOpacity = 1.0;
    if (visible && !closing) {
        caretBlinkAnim.stop();
        caretBlinkAnim.start();
    }
    syncCaretOverlay();
}

bool ElegantPanel::showingPillIcon() const
{
    return form == Form::None && !looking && !inAssistant() && phase == Phase::Idle
        && (!field->text().empty() || !chipPrefix.empty()) && !results.empty();
}

RectF ElegantPanel::activeChipRect() const
{
    if (chipPrefix.empty() || form != Form::None || inAssistant())
        return {};
    const double baseLeft = (mode > 0) ? m.fieldLeftMode : m.fieldLeftEmpty;
    const std::string text = chipLabel + "  ×";
    measure.setFontSize(px(12.5));
    measure.setText(text);
    const double cw = std::clamp(measure.sizeHint().width + px(18.0), px(58.0), px(140.0));
    measure.setFontSize(m.fieldFontSize);
    const double ch = px(28.0);
    return {pillInset + baseLeft, (m.pillH - ch) * 0.5, cw, ch};
}

void ElegantPanel::setChip(const std::string& key, const std::string& label, const std::string& prefix)
{
    chipKey = key;
    chipLabel = label;
    chipPrefix = prefix;
    if (chipPillLabel) {
        chipPillLabel->setText(label + "  ×");
        chipPillLabel->setVisible(!prefix.empty());
    }
    updateWindowGeometry(curCardW, curCardH, curCardH > 0.5);
    requestPaint(pillRect());
}

void ElegantPanel::openHelpOverlay()
{
    showingWelcome = true;
    quickMenu = false;
    looking = false;
    confirming = false;
    pending = false;
    debounce.stop();
    refresh();
}

void ElegantPanel::closeWelcome(bool markSeen)
{
    if (!showingWelcome)
        return;
    showingWelcome = false;
    if (markSeen && !welcomeMarkedSeen) {
        welcomeMarkedSeen = true;
        sendIpc({{"op", "welcome_seen"}});
    }
    if (field->text() == "?")
        field->setText("");
    search();
}

// The pill while the answer is prepared: the ring and the text beside it.
double ElegantPanel::busyWidth(double least) const
{
    return std::clamp(labelWidth(busy->text(), 8.0 * unit) + 30 * unit, least * unit, m.pillW);
}

double ElegantPanel::labelWidth(std::string_view text, double fontSize) const
{
    measure.setFontSize(fontSize);
    measure.setText(std::string(text));
    const double width = measure.sizeHint().width;
    measure.setFontSize(m.fieldFontSize);
    return width;
}

// A compact pill for the quick key of an action, or for the hint to set one.
double ElegantPanel::badgeWidth(const std::string& key) const
{
    if (!key.empty())
        return std::clamp((18.0 + static_cast<double>(key.size()) * 6.0) * m.scale, 38.0 * m.scale, m.badgeMaxW);
    if (hintBadgeWidth <= 0.0)
        hintBadgeWidth = std::clamp(labelWidth(tr("Quick key"), px(9.0)) + px(12.0), 74.0 * m.scale, 130.0 * m.scale);
    return hintBadgeWidth;
}

RectF ElegantPanel::welcomePrefsRect() const
{
    const double width = labelWidth(tr("Search Preferences"), px(12.0)) + px(28.0);
    return {px(20.0), px(286.0), std::clamp(width, px(176.0), px(250.0)), px(32.0)};
}

RectF ElegantPanel::welcomeContinueRect() const
{
    const double width = std::clamp(labelWidth(tr("Continue"), px(12.8)) + px(32.0), px(108.0), px(170.0));
    return {m.listW - px(20.0) - width, px(286.0), width, px(32.0)};
}

void ElegantPanel::clearFilterChip(bool rerunSearch)
{
    if (chipPrefix.empty())
        return;
    chipKey.clear();
    chipLabel.clear();
    chipPrefix.clear();
    if (chipPillLabel)
        chipPillLabel->setVisible(false);
    updateWindowGeometry(curCardW, curCardH, curCardH > 0.5);
    requestPaint(pillRect());
    if (rerunSearch)
        search();
}

bool ElegantPanel::tryConsumeTypedFilter()
{
    if (!chipPrefix.empty() || form != Form::None || mode == 4)
        return false;
    const auto typed = search_core::typed_filter(field->text(), true);
    if (!typed)
        return false;
    setChip(typed->key, typed->label, typed->prefix);
    field->setText(typed->rest);
    return true;
}

void ElegantPanel::updateWindowGeometry(double cardW, double cardH, bool hasCard)
{
    double fieldLeft = (mode > 0 && form == Form::None)
        ? m.fieldLeftMode
        : m.fieldLeftEmpty;
    const RectF chipR = activeChipRect();
    if (chipR.width > 0.0 && chipPillLabel) {
        chipPillLabel->setGeometry(chipR);
        chipPillLabel->setColor(isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.95) : Color::rgb(0x15171a).withAlpha(0.95));
        chipPillLabel->setVisible(true);
        fieldLeft = (chipR.right() - pillInset) + px(8.0);
    } else if (chipPillLabel) {
        chipPillLabel->setVisible(false);
    }
    const bool hasRightIcon = (form == Form::None && !looking && field->text().empty() && chipPrefix.empty() && mode != 3)
        || showingPillIcon();
    const double rightReserve = hasRightIcon ? m.fieldRightReserve + px(10.0) : px(20.0);
    double fieldWidth = m.pillW - fieldLeft - rightReserve;
    if (phase == Phase::Suggest) {
        measure.setText(askSuffix());
        fieldWidth -= measure.sizeHint().width;
    }
    if (!inAssistant()) {
        if (form == Form::Params) {
            layoutActionParamsInPill();
        } else {
            field->setFontSize(m.fieldFontSize);
            field->setGeometry({pillInset + fieldLeft, 0.0, fieldWidth, m.pillH});
            for (size_t i = 0; i < 4; ++i) {
                if (paramPrefixLbls[i]) paramPrefixLbls[i]->setVisible(false);
                if (paramChipLbls[i]) paramChipLbls[i]->setVisible(false);
            }
            if (paramActionIcon) paramActionIcon->setVisible(false);
        }
    }
    if (fieldTextMirror)
        fieldTextMirror->setGeometry(field->geometry());
    caretOverlay->setGeometry({0.0, 0.0, surfaceW, m.pillH});
    if (pillIcon && showingPillIcon()) {
        const RectF pr = pillRect();
        const double iconSz = px(26.0);
        pillIcon->setGeometry({pr.right() - px(34.6) - iconSz * 0.5,
                               pr.y + (m.pillH - iconSz) * 0.5, iconSz, iconSz});
    }
    if (indexingBadge) {
        if (indexingActive && !showingPillIcon() && form == Form::None && !inAssistant()) {
            const RectF pr = pillRect();
            indexingBadge->setGeometry({pr.right() - px(164.0), pr.y + px(8.0), px(112.0), m.pillH - px(16.0)});
            indexingBadge->setColor(isDarkTheme ? Color::rgb(0x8bc2ff) : Color::rgb(0x1f6feb));
            std::string txt = tr("Indexing…");
            if (idxEstimated > 0 && idxProcessed > 0) {
                const int pct = std::clamp<int>(static_cast<int>((idxProcessed * 100) / idxEstimated), 0, 99);
                txt = format(tr("Indexing… {percent}%"), {{"percent", std::to_string(pct)}});
            }
            indexingBadge->setText(txt);
            indexingBadge->setVisible(true);
        } else {
            indexingBadge->setVisible(false);
        }
    }

    if (hasCard) {
        updateCardPlacement(curCardGap);
        const RectF alignedCard = cardRoot->geometry();
        const double w = std::max(1.0, alignedCard.width);
        const double h = std::max(1.0, alignedCard.height);
        const double radius = effectiveCardRadius(alignedCard);
        appliedCardClipRadius = radius;
        if (cardClip) {
            cardClip->setGeometry({0.0, 0.0, w, h});
            cardClip->setChildClipRadius(radius);
            cardClip->setVisible(true);
        }
        // Keep cardContent at its settled target dimensions behind cardClip for
        // grid, menu, and list so spring morphs never reallocate the layered
        // texture or re-layout/re-shape rows every frame.
        const bool tiles = activeCardKind == CardKind::Grid;
        const bool fixedContent = tiles || activeCardKind == CardKind::Menu
                               || activeCardKind == CardKind::List;
        const double fixedW = tiles ? m.gridW : settledCardW;
        const double fixedH = tiles ? m.gridH : settledCardH;
        const double shift = tiles && !gridCategories.empty() ? (m.gridTopOffset - px(6)) * (gridStripReveal - 1) : 0;
        const RectF box = (fixedContent && fixedW > 0.5 && fixedH > 0.5)
            ? RectF{(w - fixedW) / 2, shift, fixedW, fixedH}
            : RectF{0, 0, w, h};
        cardBlur->setGeometry(box);
        cardContent->setGeometry(box);
        cardContent->setChildClipRadius(fixedContent ? 0 : radius);
        cardContent->setVisible(true);
        cardChrome->setGeometry(cardContent->localRect());
        cardChrome->setVisible(true);
        if (outgoing && outgoing->isVisible()) {
            const RectF og = outgoing->geometry();
            outgoing->setGeometry({(w - og.width) * 0.5, 0.0, og.width, og.height});
        }
    } else {
        if (cardClip)
            cardClip->setVisible(false);
        if (cardBlur)
            cardBlur->setVisible(false);
        cardContent->setVisible(false);
        hideCard();
    }
}

void ElegantPanel::animateCardTo(double nextW, double nextH, CardKind nextKind)
{
    const bool hide = nextKind == CardKind::None;
    if (hide && activeCardKind == CardKind::None) {
        updateWindowGeometry(curCardW, curCardH, curCardH > .5);
        return;
    }
    if (!hide) {
        settledCardW = nextW;
        settledCardH = nextH;
    }
    if (nextKind == targetCardKind && (hide || (card.width.target == nextW && card.height.target == nextH))) {
        layoutTransition();
        if (outgoing->isVisible() || cardBlur->isVisible() || clarity.x < 0.999 || incoming.x < 0.999)
            frames.start();
        return;
    }

    const auto was = activeCardKind;
    const bool opening = was == CardKind::None;
    targetCardKind = nextKind;
    if (!hide) activeCardKind = nextKind;
    motion::Tuning horizontal{19, .87};
    motion::Tuning vertical = horizontal;
    if (opening) {
        card = motion::Shape{nextW * .67, nextH * .715, px(3.7), m.cardRadius};
        horizontal = {29.5, .83};
        vertical = {23.5, .69};
        clarity = motion::Spring(.61);
    } else if (hide) {
        horizontal = vertical = {19, .87};
    } else if (nextKind == CardKind::Grid) {
        horizontal = {22, .82};
        vertical = {22, .88};
    } else if (was == CardKind::Grid) {
        horizontal = vertical = {25, .81};
    } else if (mode == 4) {
        horizontal = vertical = {25, .90};
    }
    const bool button = nextKind == CardKind::ResultsButton;
    if (button) horizontal = vertical = {23.5, .82};
    card.aim(nextW, nextH, hide ? 0 : m.gap,
             hide ? 0 : button ? nextH / 2 : m.cardRadius, horizontal, vertical);
    clarity.aim(hide ? 0 : 1, {29.5, .83});
    strip.aim(nextKind == CardKind::Grid ? 1.0 : 0.0, {29.5, .83});
    layoutTransition();
    frames.start();
}

void ElegantPanel::layoutTransition()
{
    curCardW = std::clamp(card.width.x, 0., surfaceW);
    curCardH = std::clamp(card.height.x, 0., surfaceH - m.pillH - m.gap);
    curCardGap = std::max(0., card.y.x);
    gridStripReveal = std::clamp(strip.x, 0., 1.);
    curCardBlur = 3.7 * std::clamp((1 - clarity.x) / (1 - .61), 0., 1.);
    const bool shown = curCardW > .5 && curCardH > .5;
    updateWindowGeometry(curCardW, curCardH, shown);
    if (shown && !pending) {
        if (activeCardKind == CardKind::ResultsButton)
            status->setGeometry({0, 0, curCardW, curCardH});

        markCardContentChanged();
    }
    syncCardOpacity();
    if (!host.backgroundGlassAvailable()) cardRoot->requestPaint();
}

bool ElegantPanel::advance(double dt)
{
    bool moving = opacity.step(dt, .001);
    if (!closing) moving |= advanceAssistant(dt);
    const double idxTarget = indexingActive ? 1.0 : 0.0;
    if (std::abs(idxBarOpacity - idxTarget) > 0.01) {
        const double step = dt * 4.5;
        idxBarOpacity = idxBarOpacity < idxTarget
            ? std::min(idxTarget, idxBarOpacity + step)
            : std::max(idxTarget, idxBarOpacity - step);
        moving = true;
        requestPaint(pillRect());
    }
    if (indexingActive && idxEstimated <= 0 && !closing) {
        idxPhase = std::fmod(idxPhase + dt * 0.9, 1.0);
        moving = true;
        requestPaint(pillRect());
    }
    host.setOpacity(std::clamp(opacity.x, 0., 1.));
    syncCardOpacity();
    if (closing) requestPaint(pillRect());
    if (closing && (closeTime += dt) >= closeDuration) {
        closing = false;
        closePanel();
        return false;
    }
    if (!closing) moving |= advanceScroll(dt);
    if (activeCardKind != CardKind::None) {
        // Snap imperceptible sub-0.25 px spring tails so morphs do not keep
        // invalidating compositor KeptBackdrop and shape masks for ~200 ms.
        bool morphing = card.step(dt, 0.25);
        morphing |= clarity.step(dt, .001);
        if (!pending) {
            morphing |= incoming.step(dt, .001);
            if (targetCardKind != CardKind::None && (outgoing->isVisible() || cardBlur->isVisible()))
                morphing = true;
        }
        morphing |= strip.step(dt, .001);
        if (targetCardKind == CardKind::None && clarity.x < .01) {
            activeCardKind = CardKind::None;
            card = motion::Shape{0, 0, m.gap, m.cardRadius};
            if (cardBlur) {
                cardBlur->setVisible(false);
                cardBlur->invalidate();
            }
            if (outgoing) {
                outgoing->setVisible(false);
                outgoing->invalidate();
            }
            morphing = false;
        }
        layoutTransition();
        moving |= morphing;
    }
    return moving;
}

void ElegantPanel::startFadeIn()
{
    const bool wasClosing = closing;
    closing = false;
    const bool compositorFades = Application::instance() && Application::instance()->hasConnection();
    if (compositorFades && !mappedOnce && !wasClosing) {
        // The official compositor already applies WindowAnimation::Style::Popup
        // (100 ms easeOut fade-in) on initial map because setPlacementAnchor()
        // is set before show(). Avoid multiplying a second client fade on top.
        opacity = motion::Spring(1.0);
        host.setOpacity(1.0);
        syncCardOpacity();
        mappedOnce = true;
        return;
    }
    mappedOnce = true;
    opacity.aim(1, {M_PI / .095, .69});
    host.setOpacity(std::clamp(opacity.x, 0., 1.));
    syncCardOpacity();
    frames.start();
}

void ElegantPanel::dismiss(bool immediate)
{
    if (!visible && !closing)
        return;
    const auto text = field->text();
    if (form == Form::None && mode != 4 && facet != "clipboard" && !text.empty() && text != "/" && recalled < 0) {
        std::erase(history, text);
        history.insert(history.begin(), text);
        if (history.size() > 20)
            history.pop_back();
    }
    visible = false;
    showingWelcome = false;
    inPlacePending = false;
    clearFilterChip(false);
    actionParams.clear();
    paramPillW = 0.0;
    paramChipRects.clear();
    paramFilteredSugs.clear();
    paramSugRects.clear();
    body.width = motion::Spring(m.pillW);
    for (size_t i = 0; i < 4; ++i) {
        if (paramPrefixLbls[i]) paramPrefixLbls[i]->setVisible(false);
        if (paramChipLbls[i]) paramChipLbls[i]->setVisible(false);
    }
    if (paramActionIcon) paramActionIcon->setVisible(false);
    ++generation;
    debounce.stop();
    thumbTimer.stop();
    indexPollTimer.stop();
    caretBlinkAnim.stop();
    if (immediate) {
        frames.stop();
        closing = false;
        host.setOpacity(0);
        if (cardWin)
            cardWin->setOpacity(0);
        closePanel();
        return;
    }
    closing = true;
    closeTime = 0;
    closeDuration = activeCardKind == CardKind::None ? .110 : .167;
    if (outgoing) {
        outgoing->setVisible(false);
        outgoing->invalidate();
    }
    incoming = motion::Spring(1.0);
    opacity.aim(0, {M_PI / closeDuration, .69});
    animateCardTo(0, 0, CardKind::None);
    frames.start();
}

ElegantPanel::CardKind ElegantPanel::currentCardKind() const
{
    if (form == Form::Params)
        return paramFilteredSugs.empty() && paramNote.empty() ? CardKind::None : CardKind::Form;
    if (form != Form::None)
        return CardKind::Form;
    if (showingWelcome)
        return CardKind::Welcome;
    if (looking)
        return CardKind::Preview;
    if (phase == Phase::Suggest) return CardKind::ResultsButton;
    if (inAssistant()) return CardKind::None;
    if (showingMenu())
        return CardKind::Menu;
    if (grid() && !results.empty())
        return CardKind::Grid;
    if (!results.empty())
        return CardKind::List;
    if (!pending && (mode != 0 || !field->text().empty()))
        return CardKind::Status;
    return CardKind::None;
}

double ElegantPanel::currentListMaxH() const
{
    return mode == 4 ? m.clipboardMaxH : m.listMaxH;
}

double ElegantPanel::currentListRowH() const
{
    return mode == 4 ? m.clipboardRowH : m.listRowH;
}

int ElegantPanel::listVisibleCapacity() const
{
    const double usable = currentListMaxH() - listTopInset(filtered(), m) - m.listPadY;
    return std::max(1, static_cast<int>(usable / currentListRowH()));
}

int ElegantPanel::listContentRowCount() const
{
    return static_cast<int>(results.size());
}

double ElegantPanel::viewportTopInset() const
{
    if (grid())
        return gridCategories.empty() ? px(18.0) : m.gridTopOffset;
    return filtered() ? m.filterBarH : 0.0;
}

double ElegantPanel::maxScrollOffset() const
{
    if (grid()) {
        const int cols = elegant::Metrics::gridCols;
        const int totalRows = groupedGrid() ? catalog.lines() : (static_cast<int>(results.size()) + cols - 1) / cols;
        const double contentH = totalRows * m.gridCellH + px(12.0);
        const double viewportH = std::max(0.0, m.gridH - viewportTopInset());
        return std::max(0.0, contentH - viewportH);
    }
    if (listSlots.empty())
        return 0.0;
    return std::max(0.0, listContentH - currentListMaxH());
}

void ElegantPanel::clampScroll()
{
    const double maxOff = maxScrollOffset();
    scrollY = std::clamp(scrollY, 0.0, maxOff);
    scrollTargetY = std::clamp(scrollTargetY, 0.0, maxOff);
}

void ElegantPanel::ensureSelectedVisible()
{
    if (selected < 0 || results.empty())
        return;
    const double maxOff = maxScrollOffset();
    if (maxOff <= 0.5) {
        scrollTargetY = 0.0;
        if (scrollY > 0.5) {
            scrollSmooth = true;
            frames.start();
        }
        return;
    }
    double itemTop = 0.0;
    double itemBottom = 0.0;
    double viewTop = viewportTopInset();
    double viewBottom = 0.0;
    if (grid()) {
        const int cols = elegant::Metrics::gridCols;
        const int row = groupedGrid() ? (catalog.cursorSlot() / cols) : (selected / cols);
        itemTop = row * m.gridCellH;
        itemBottom = itemTop + m.gridCellH;
        viewTop = 0.0;
        viewBottom = std::max(0.0, m.gridH - viewportTopInset());
    } else {
        auto it = std::find_if(listSlots.begin(), listSlots.end(),
                               [this](const CardSlot& s) { return s.resultIndex == selected; });
        if (it == listSlots.end())
            return;
        const double rowH = currentListRowH();
        itemTop = it->hasSectionHeader ? it->y - m.listSectionH : it->y;
        itemBottom = it->y + rowH + m.listPadY;
        viewBottom = currentListMaxH();
    }
    double target = scrollTargetY;
    if (!scrollSmooth && !scrollInertial)
        target = scrollY;
    if (itemTop < target + viewTop)
        target = itemTop - viewTop;
    else if (itemBottom > target + viewBottom)
        target = itemBottom - viewBottom;
    target = std::clamp(target, 0.0, maxOff);
    if (std::abs(target - scrollY) > 0.5) {
        scrollTargetY = target;
        scrollVel = 0.0;
        scrollInertial = false;
        scrollSmooth = true;
        frames.start();
    }
}

void ElegantPanel::applyScrollLayout()
{
    clampScroll();
    const RectF cr = cardContent ? cardContent->localRect() : targetCardSize().width > 0 ? RectF{0, 0, targetCardSize().width, targetCardSize().height} : RectF{};
    if (cr.width <= 0.5 || cr.height <= 0.5)
        return;
    if (activeCardKind == CardKind::Grid) {
        layoutGridCells(cr);
    } else if (activeCardKind == CardKind::List) {
        layoutListRows(cr);
    }
    if (cardChrome)
        cardChrome->requestPaint();
}

bool ElegantPanel::advanceScroll(double dt)
{
    if (dt <= 0.0 || (!scrollInertial && !scrollSmooth))
        return scrollInertial || scrollSmooth;
    const double maxOff = maxScrollOffset();
    if (maxOff <= 0.5) {
        scrollY = scrollTargetY = scrollVel = 0.0;
        scrollInertial = scrollSmooth = false;
        return false;
    }
    if (scrollInertial) {
        const double next = scrollY + scrollVel * dt;
        if (next <= 0.0) {
            scrollY = 0.0;
            scrollVel = 0.0;
            scrollInertial = false;
        } else if (next >= maxOff) {
            scrollY = maxOff;
            scrollVel = 0.0;
            scrollInertial = false;
        } else {
            scrollY = next;
            scrollVel *= std::exp(-5.0 * dt);
            if (std::abs(scrollVel) < 8.0) {
                scrollVel = 0.0;
                scrollInertial = false;
            }
        }
        scrollTargetY = scrollY;
        applyScrollLayout();
        return scrollInertial;
    }
    const double diff = scrollTargetY - scrollY;
    if (std::abs(diff) <= 0.35) {
        scrollY = scrollTargetY;
        scrollSmooth = false;
    } else {
        scrollY += diff * (1.0 - std::exp(-18.0 * dt));
    }
    applyScrollLayout();
    return scrollSmooth;
}

void ElegantPanel::buildListSlots()
{
    listSlots.clear();
    listContentH = 0.0;
    const int count = static_cast<int>(results.size());
    if (count == 0)
        return;
    const bool hasFilters = filtered();
    const double top = listTopInset(hasFilters, m);

    // Reserve clean section headers in Actions browse mode (matches V2 list card).
    const bool showSectionHeader = (mode == 3 && field->text().empty() && !hasFilters);
    double y = top;
    std::string lastSection;
    const double rowH = currentListRowH();
    for (int idx = 0; idx < count; ++idx) {
        std::string sec;
        if (results[idx].contains("section") && results[idx]["section"].isString())
            sec = results[idx]["section"].toString();
        else if (showSectionHeader && idx == 0)
            sec = tr("Suggestions");
        else if (showSectionHeader && idx == 5)
            sec = tr("System actions");

        const bool addHeader = !sec.empty() && sec != lastSection;
        if (addHeader) {
            lastSection = sec;
            y += m.listSectionH;
        }
        listSlots.push_back({idx, y, addHeader, sec});
        y += rowH;
    }
    listContentH = y + m.listPadY;
}

void ElegantPanel::buildGridCategories()
{
    gridCategories.clear();
    for (int i = 0; i < catalog.categories(); ++i)
        gridCategories.push_back(catalog.title(i));
    const int n = int(chips.size());
    firstCategory = std::max(0, catalog.active() - n + 1);
}

SizeF ElegantPanel::targetCardSize() const
{
    switch (currentCardKind()) {
    case CardKind::ResultsButton:
        return {std::max(72 * unit, labelWidth(tr("Show results"), 7 * unit) + 6 * unit), 20 * unit};
    case CardKind::Menu:
        return {m.menuW, m.menuH};
    case CardKind::Grid:
        return {m.gridW, m.gridH};
    case CardKind::List: {
        if (listSlots.empty())
            return {m.listW, px(64.0)};
        const double maxH = currentListMaxH();
        const double h = std::min(maxH, listContentH);
        // Full browse lists fill the canonical heights (361 px Actions, 378 px Clipboard).
        if (mode == 3 && field->text().empty() && results.size() >= 6)
            return {m.listW, m.listMaxH};
        if (mode == 4 && results.size() >= 6)
            return {m.listW, m.clipboardMaxH};
        return {m.listW, h};
    }
    case CardKind::Preview:
        return {m.listW, m.listMaxH};
    case CardKind::Welcome:
        return {m.listW, px(336.0)};
    case CardKind::Status:
        return {m.listW, px(64.0)};
    case CardKind::Form:
        if (form == Form::Params) {
            const size_t nSugs = paramFilteredSugs.size();
            const double cardW = std::max(m.listW, paramPillW > 0.0 ? paramPillW : m.pillW);
            if (!paramNote.empty())
                return {cardW, px(64.0)};
            return {cardW, px(16.0) + static_cast<double>(nSugs) * px(36.0)};
        }
        return {m.listW, px(64.0)};
    case CardKind::None:
        return {0.0, 0.0};
    }
    return {0.0, 0.0};
}

// Preload icons in the background without hiding already-visible icons, so
// scrolling through the grid or list never blinks or blanks rows.
void ElegantPanel::warmIcons(int size)
{
    if (!Application::instance()->hasConnection() || size <= 0)
        return;
    std::vector<std::string> names;
    auto enqueue = [&](const std::string& name) {
        if (name.empty())
            return;
        const std::string key = name + '\n' + std::to_string(size);
        if (warmedIcons.insert(key).second)
            names.push_back(name);
    };
    for (const auto& row : rows) {
        if (row.icon->isVisible())
            enqueue(row.icon->iconName());
    }
    if (!names.empty())
        preloadThemeIcons(std::move(names), size, host.scale());
}

void ElegantPanel::preloadResultIcons()
{
    if (!Application::instance()->hasConnection() || results.empty())
        return;
    const int size = static_cast<int>(grid() ? m.gridIconSize : m.listIconSize);
    if (size <= 0)
        return;
    std::vector<std::string> names;
    for (const auto& r : results) {
        for (const char* fieldName : {"icon", "fallback"}) {
            const std::string name = r[fieldName].toString();
            if (name.empty())
                continue;
            const std::string key = name + '\n' + std::to_string(size);
            if (warmedIcons.insert(key).second)
                names.push_back(name);
        }
    }
    if (!names.empty())
        preloadThemeIcons(std::move(names), size, host.scale());
}

void ElegantPanel::hideAllCardWidgets()
{
    status->setVisible(false);
    previewTitle->setVisible(false);
    previewBody->setVisible(false);
    previewHelp->setVisible(false);
    if (welcomeHeading) welcomeHeading->setVisible(false);
    for (size_t i = 0; i < 3; ++i) {
        if (welcomeTitles[i]) welcomeTitles[i]->setVisible(false);
        if (welcomeDescs[i]) welcomeDescs[i]->setVisible(false);
    }
    if (welcomePrivacy) welcomePrivacy->setVisible(false);
    if (welcomePrefsBtn) welcomePrefsBtn->setVisible(false);
    if (welcomeContinueBtn) welcomeContinueBtn->setVisible(false);
    for (size_t i = 0; i < 4; ++i) {
        if (paramSugLbls[i]) paramSugLbls[i]->setVisible(false);
    }
    picture->setVisible(false);
    for (size_t i = 0; i < menuTitles.size(); ++i) {
        menuTitles[i]->setVisible(false);
        menuHints[i]->setVisible(false);
    }
    for (auto* chip : chips)
        chip->setVisible(false);
    for (auto& rw : rows) {
        rw.section->setVisible(false);
        rw.icon->setVisible(false);
        if (rw.thumbWrap) rw.thumbWrap->setVisible(false);
        if (rw.ownerWrap) rw.ownerWrap->setVisible(false);
        rw.title->setVisible(false);
        rw.detail->setVisible(false);
        rw.badge->setVisible(false);
    }
}

void ElegantPanel::layoutMenuRows(const RectF& cr)
{
    const Color primary = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.95) : Color::rgb(0x15171a).withAlpha(0.95);
    const Color hintColor = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.76) : Color::rgb(0x15171a).withAlpha(0.76);
    for (size_t i = 0; i < menuTitles.size(); ++i) {
        const double y = m.menuPadY + static_cast<double>(i) * m.menuRowH;
        menuTitles[i]->setGeometry({px(52.0), y, cr.width - px(134.0), m.menuRowH});
        menuTitles[i]->setColor(primary);
        menuTitles[i]->setVisible(true);
        menuHints[i]->setGeometry({cr.width - px(82.0), y, px(60.0), m.menuRowH});
        menuHints[i]->setColor(hintColor);
        menuHints[i]->setVisible(true);
    }
}

std::vector<RectF> ElegantPanel::filterChipRects(double cardWidth) const
{
    std::vector<RectF> rects;
    const size_t n = std::min(chips.size(), facets.size());
    if (n == 0)
        return rects;
    rects.reserve(n);
    double x = px(12.0);
    const double gap = px(6.0);
    const double y = px(6.0);
    const double h = px(22.0);
    const double maxRight = cardWidth - px(8.0);
    measure.setFontSize(px(11.5));
    for (size_t i = 0; i < n; ++i) {
        if (x >= maxRight)
            break;
        measure.setText(facets[i]["title"].toString());
        const double w = std::max(px(36.0), measure.sizeHint().width + px(16.0));
        rects.push_back({x, y, w, h});
        x += w + gap;
    }
    measure.setFontSize(m.fieldFontSize);
    return rects;
}

void ElegantPanel::layoutListRows(const RectF& cr)
{
    const Color primary = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.95) : Color::rgb(0x15171a).withAlpha(0.95);
    const Color secondary = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.76) : Color::rgb(0x15171a).withAlpha(0.76);
    const Color sectionColor = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.78) : Color::rgb(0x15171a).withAlpha(0.78);
    const Color badgeTextColor = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.80) : Color::rgb(0x15171a).withAlpha(0.80);

    // Optional left-aligned source filter strip above search results (V3 41 s).
    if (filtered()) {
        const auto rects = filterChipRects(cr.width);
        for (size_t i = 0; i < rects.size(); ++i) {
            const bool active = facets[i]["key"].toString() == facet || (facet.empty() && i == 0);
            chips[i]->setFontSize(px(11.5));
            chips[i]->setTextAlignment(Label::TextAlignment::Center);
            const std::string chipTitle = facets[i]["title"].toString();
            if (chips[i]->text() != chipTitle)
                chips[i]->setText(chipTitle);
            chips[i]->setGeometry(rects[i]);
            chips[i]->setColor(isDarkTheme ? Color::rgb(0xffffff).withAlpha(active ? 0.96 : 0.72)
                                           : Color::rgb(0x15171a).withAlpha(active ? 0.95 : 0.68));
            chips[i]->setVisible(true);
        }
    }

    const double viewTop = filtered() ? m.filterBarH : 0.0;
    const double viewH = std::max(0.0, cr.height - viewTop - m.listPadY);
    if (scrollClip)
        scrollClip->setGeometry({0.0, viewTop, cr.width, viewH});

    const bool isClipboard = (mode == 4);
    const double rowH = currentListRowH();
    const bool hasScrollbar = maxScrollOffset() > 0.5;
    const double rightMargin = isClipboard ? px(46.0) : (hasScrollbar ? px(14.0) : px(12.0));

    int poolIdx = 0;
    for (size_t i = 0; i < listSlots.size() && poolIdx < static_cast<int>(rows.size()); ++i) {
        const auto& slot = listSlots[i];
        const double itemTop = slot.hasSectionHeader ? slot.y - m.listSectionH : slot.y;
        const double localTop = itemTop - viewTop - scrollY;
        const double localBot = slot.y + rowH - viewTop - scrollY;
        if (localBot < -2.0)
            continue;
        if (localTop > viewH + 2.0)
            break;

        const double localY = slot.y - viewTop - scrollY;
        const auto& r = results[slot.resultIndex];
        auto& rw = rows[poolIdx];
        if (slot.hasSectionHeader) {
            rw.section->setText(slot.sectionTitle);
            rw.section->setGeometry({px(16.0), localY - m.listSectionH + px(3.0), cr.width - px(36.0), px(18.0)});
            rw.section->setColor(sectionColor);
            rw.section->setVisible(true);
        } else {
            rw.section->setVisible(false);
        }

        const bool isAction = r["action"].toBool();
        const std::string alias = r["alias"].toString();
        const bool showBadge = isAction && !isClipboard;
        const std::string badgeLabel = alias.empty() ? std::string(tr("Quick key")) : alias;
        const double badgeW = showBadge ? badgeWidth(alias) : 0.0;
        const double textWidth = std::max(px(80.0), cr.width - px(54.0) - rightMargin - (showBadge ? badgeW + px(8.0) : 0.0));

        const double iconX = px(16.0);
        const double iconY = localY + (rowH - m.listIconSize) * 0.5;
        const std::string itemPath = r["path"].toString();
        std::string thumbFile;
        if (!itemPath.empty()) {
            if (const auto it = thumbPaths.find(itemPath); it != thumbPaths.end())
                thumbFile = it->second;
        }
        const bool hasThumb = !thumbFile.empty() && rw.thumbWrap && rw.thumb;
        if (hasThumb) {
            rw.icon->setVisible(false);
            rw.thumbWrap->setGeometry({iconX, iconY, m.listIconSize, m.listIconSize});
            rw.thumb->setGeometry({0.0, 0.0, m.listIconSize, m.listIconSize});
            if (rowThumbKeys[poolIdx] != thumbFile) {
                rowThumbKeys[poolIdx] = thumbFile;
                rw.thumb->setSource(thumbFile);
            }
            rw.thumbWrap->setVisible(true);
            const std::string ownerName = r["owner_icon"].toString();
            if (!ownerName.empty() && rw.ownerWrap && rw.ownerIcon) {
                const double bs = px(15.0);
                rw.ownerWrap->setGeometry({iconX + m.listIconSize - bs + px(3.0),
                                           iconY + m.listIconSize - bs + px(3.0), bs, bs});
                rw.ownerIcon->setGeometry({px(1.5), px(1.5), bs - px(3.0), bs - px(3.0)});
                rw.ownerIcon->setSize(static_cast<int>(bs - px(3.0)));
                if (rowOwnerKeys[poolIdx] != ownerName) {
                    rowOwnerKeys[poolIdx] = ownerName;
                    rw.ownerIcon->setIconName(ownerName);
                }
                const bool hasOwnerIcon = !rw.ownerIcon->path(1).empty();
                rw.ownerIcon->setVisible(hasOwnerIcon);
                rw.ownerWrap->setVisible(hasOwnerIcon);
                if (hasOwnerIcon)
                    rw.ownerWrap->requestPaint();
            } else if (rw.ownerWrap) {
                rw.ownerWrap->setVisible(false);
            }
        } else {
            if (rw.thumbWrap) rw.thumbWrap->setVisible(false);
            if (rw.ownerWrap) rw.ownerWrap->setVisible(false);
            rw.icon->setGeometry({iconX, iconY, m.listIconSize, m.listIconSize});
            rw.icon->setSize(static_cast<int>(m.listIconSize));
            {
                const std::string iconName = r["icon"].toString();
                const std::string fallback = r["fallback"].toString("application-x-executable");
                const std::string iconKey = iconName + '\n' + fallback;
                if (rowIconKeys[poolIdx] != iconKey) {
                    rowIconKeys[poolIdx] = iconKey;
                    rw.icon->setIconName(iconName);
                    if (rw.icon->path(1).empty())
                        rw.icon->setIconName(fallback);
                }
            }
            rw.icon->setVisible(true);
        }

        const bool active = slot.resultIndex == selected;
        auto detailText = r["detail"].toString();
        if (pathHeld && active && r["path"].isString())
            detailText = r["path"].toString();
        if (active && confirming)
            detailText = tr("Press Enter again to confirm");

        const bool hasDetail = !detailText.empty();
        rw.title->setFontSize(px(13.5));
        rw.title->setWeight(500);
        rw.title->setTextAlignment(Label::TextAlignment::Left);
        rw.title->setGeometry({px(52.0), hasDetail ? localY + (isClipboard ? px(6.0) : px(4.0)) : localY,
                               textWidth, hasDetail ? px(18.0) : rowH});
        rw.title->setText(r["title"].toString());
        rw.title->setColor(primary);
        rw.title->setVisible(true);

        rw.detail->setFontSize(px(11.0));
        rw.detail->setGeometry({px(52.0), localY + (isClipboard ? px(24.0) : px(22.0)), textWidth, px(15.0)});
        rw.detail->setText(detailText);
        rw.detail->setColor(secondary);
        rw.detail->setVisible(hasDetail);

        if (showBadge) {
            rw.badge->setText(badgeLabel);
            rw.badge->setGeometry({cr.width - rightMargin - badgeW,
                                   localY + (rowH - m.badgeH) * 0.5,
                                   badgeW, m.badgeH});
            rw.badge->setColor(badgeTextColor);
            rw.badge->setVisible(true);
        } else {
            rw.badge->setVisible(false);
        }
        ++poolIdx;
    }
    for (; poolIdx < static_cast<int>(rows.size()); ++poolIdx) {
        auto& rw = rows[poolIdx];
        rw.section->setVisible(false);
        rw.icon->setVisible(false);
        if (rw.thumbWrap) rw.thumbWrap->setVisible(false);
        if (rw.ownerWrap) rw.ownerWrap->setVisible(false);
        rw.title->setVisible(false);
        rw.detail->setVisible(false);
        rw.badge->setVisible(false);
    }
}

void ElegantPanel::layoutGridCells(const RectF& cr)
{
    const Color primary = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.92) : Color::rgb(0x15171a).withAlpha(0.92);
    const int count = static_cast<int>(results.size());
    const int cols = elegant::Metrics::gridCols;
    // Menu -> grid: keep 7-column cell pitch and 1.00x icon size
    // anchored to the full settled grid width, centered inside the expanding card
    // clip so outer columns emerge symmetrically as the card widens.
    const double fullGridW = m.gridW;
    const double offsetX = (cr.width - fullGridW) * 0.5;
    const double cellW = m.gridCellW;
    const double cellH = m.gridCellH;

    // Plain labels packed together and left-aligned (V2 4.5 s).
    // Keep the active category in view as Tab advances.
    const int n = std::min(int(chips.size()), int(gridCategories.size()) - firstCategory);
    if (n > 0) {
        double x = offsetX + m.gridPadX + px(4.0);
        const double gap = px(20.0);
        const double maxRight = offsetX + fullGridW - m.gridPadX;
        measure.setFontSize(px(12.5));
        for (int i = 0; i < n; ++i) {
            if (x >= maxRight)
                break;
            const int category = firstCategory + i;
            auto* label = chips[i];
            const auto& title = gridCategories[category];
            measure.setText(title);
            const double w = std::min(maxRight - x, std::max(px(20.0), measure.sizeHint().width + px(6.0)));
            label->setText(title);
            label->setFontSize(px(12.5));
            label->setTextAlignment(Label::TextAlignment::Left);
            label->setGeometry({x, px(9), w, px(24)});
            const double alpha = category == catalog.active() ? .94 : .68;
            label->setColor((isDarkTheme ? Color::rgb(0xffffff) : Color::rgb(0x15171a)).withAlpha(alpha));
            label->setVisible(true);
            x += w + gap;
        }
        measure.setFontSize(m.fieldFontSize);
    }

    // When the category strip reveals during Menu -> Grid, row 1 moves smoothly
    // downward by ~38 px (from 6 px -> 44 px, matching V2 u2 -> u13).
    const double topY = gridCategories.empty() ? px(18) : m.gridTopOffset;
    if (scrollClip)
        scrollClip->setGeometry({0.0, topY, cr.width, std::max(0.0, cr.height - topY)});

    const int totalRows = groupedGrid() ? catalog.lines() : (count + cols - 1) / cols;
    const int firstRow = totalRows > 0 ? std::clamp(static_cast<int>(std::floor(scrollY / cellH)), 0, totalRows - 1) : 0;
    first = firstRow * cols;
    const double fracY = scrollY - firstRow * cellH;
    const int capacity = elegant::Metrics::rowPoolCapacity;

    for (int i = 0; i < capacity; ++i) {
        auto& rw = rows[i];
        rw.section->setVisible(false);
        rw.detail->setVisible(false);
        rw.badge->setVisible(false);
        if (rw.thumbWrap) rw.thumbWrap->setVisible(false);
        if (rw.ownerWrap) rw.ownerWrap->setVisible(false);
        const int absSlot = firstRow * cols + i;
        const int idx = groupedGrid() ? catalog.at(absSlot) : absSlot;
        const double y = (i / cols) * cellH - fracY;
        if (idx < 0 || idx >= count || y > std::max(0.0, cr.height - topY) + 2.0) {
            rw.icon->setVisible(false);
            rw.title->setVisible(false);
            continue;
        }
        const auto& r = results[idx];
        const double x = offsetX + m.gridPadX + (i % cols) * cellW;
        const double iconSz = m.gridIconSize;
        rw.icon->setGeometry({x + (cellW - iconSz) * 0.5, y + px(6.0), iconSz, iconSz});
        rw.icon->setSize(static_cast<int>(iconSz));
        {
            const std::string iconName = r["icon"].toString();
            const std::string fallback = r["fallback"].toString("application-x-executable");
            const std::string iconKey = iconName + '\n' + fallback;
            if (rowIconKeys[i] != iconKey) {
                rowIconKeys[i] = iconKey;
                rw.icon->setIconName(iconName);
                if (rw.icon->path(1).empty())
                    rw.icon->setIconName(fallback);
            }
        }
        rw.icon->setVisible(true);

        rw.title->setFontSize(px(12.5));
        rw.title->setWeight(400);
        rw.title->setTextAlignment(Label::TextAlignment::Center);
        rw.title->setGeometry({x + px(2.0), y + px(54.0), cellW - px(4.0), px(18.0)});
        rw.title->setText(r["title"].toString());
        rw.title->setColor(primary);
        rw.title->setVisible(true);
    }
}

void ElegantPanel::refresh()
{
    applyGlassMaterial();
    const Color fieldInk = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.96) : Color::rgb(0x15171a).withAlpha(0.96);
    const Color placeholderInk = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.58) : Color::rgb(0x15171a).withAlpha(0.52);
    field->setPlaceholderColor(placeholderInk);
    field->setSelectionColors(isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.24) : Color::rgb(0x087df6).withAlpha(0.22),
                              fieldInk);
    syncFieldTextMirror();

    if (currentCardKind() != activeCardKind && !outgoing->isVisible() && !inPlacePending)
        retainContent();
    hideAllCardWidgets();
    status->setFontSize(px(14.5));

    if (form == Form::None) {
        if (groupedGrid())
            buildGridCategories();
        else if (!grid())
            buildListSlots();
    }

    if (form == Form::Params) {
        updateActionParamSuggestions();
        layoutActionParamsInPill();
    }

    const CardKind kind = currentCardKind();
    const SizeF targetSz = targetCardSize();
    const RectF targetCr = {0.0, 0.0, targetSz.width, targetSz.height};

    switch (kind) {
    case CardKind::ResultsButton:
        status->setGeometry(targetCr);
        status->setFontSize(7 * unit);
        status->setColor(fieldInk);
        status->setText(tr("Show results"));
        status->setVisible(true);
        break;
    case CardKind::Menu:
        layoutMenuRows(targetCr);
        break;
    case CardKind::Grid:
        layoutGridCells(targetCr);
        warmIcons(static_cast<int>(m.gridIconSize));
        break;
    case CardKind::List:
        layoutListRows(targetCr);
        warmIcons(static_cast<int>(m.listIconSize));
        break;
    case CardKind::Preview:
        if (selected < 0 || selected >= static_cast<int>(results.size()))
            break;
        previewTitle->setGeometry({px(20.0), px(16.0), targetSz.width - px(40.0), px(28.0)});
        previewTitle->setColor(fieldInk);
        previewTitle->setText(results[selected]["title"].toString());
        previewTitle->setVisible(true);
        previewBody->setGeometry({px(20.0), px(52.0), targetSz.width - px(40.0), targetSz.height - px(96.0)});
        previewBody->setColor(fieldInk.withAlpha(0.84));
        previewBody->setText(tr("Loading…"));
        previewBody->setVisible(true);
        previewHelp->setGeometry({px(20.0), targetSz.height - px(34.0), targetSz.width - px(40.0), px(22.0)});
        previewHelp->setColor(placeholderInk);
        previewHelp->setVisible(true);
        picture->setGeometry({px(20.0), px(50.0), targetSz.width - px(40.0), px(190.0)});
        picture->setSourceSize({targetSz.width - px(40.0), px(190.0)});
        picture->setSource("");
        sendIpc({{"op", "preview"}, {"id", generation}, {"index", selected},
                 {"width", std::ceil((targetSz.width - px(40.0)) * host.scale())},
                 {"height", std::ceil(px(190.0) * host.scale())}});
        break;
    case CardKind::Welcome: {
        const Color subInk = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.70) : Color::rgb(0x15171a).withAlpha(0.68);
        welcomeHeading->setGeometry({px(22.0), px(18.0), targetSz.width - px(44.0), px(26.0)});
        welcomeHeading->setColor(fieldInk);
        welcomeHeading->setVisible(true);
        for (size_t i = 0; i < 3; ++i) {
            const double ry = px(56.0) + static_cast<double>(i) * px(58.0);
            welcomeTitles[i]->setGeometry({px(62.0), ry, targetSz.width - px(84.0), px(19.0)});
            welcomeTitles[i]->setColor(fieldInk);
            welcomeTitles[i]->setVisible(true);
            // Two lines; a longer translation takes three smaller ones.
            welcomeDescs[i]->setFontSize(px(11.8));
            if (welcomeDescs[i]->heightForWidth(targetSz.width - px(84.0)) > px(36.0))
                welcomeDescs[i]->setFontSize(px(9.8));
            welcomeDescs[i]->setGeometry({px(62.0), ry + px(20.0), targetSz.width - px(84.0), px(34.0)});
            welcomeDescs[i]->setColor(subInk);
            welcomeDescs[i]->setVisible(true);
        }
        welcomePrivacy->setGeometry({px(22.0), px(240.0), targetSz.width - px(44.0), px(36.0)});
        welcomePrivacy->setColor(placeholderInk);
        welcomePrivacy->setVisible(true);
        welcomePrefsBtn->setGeometry(welcomePrefsRect());
        welcomePrefsBtn->setColor(isDarkTheme ? Color::rgb(0x82b8ff) : Color::rgb(0x1f6feb));
        welcomePrefsBtn->setVisible(true);
        welcomeContinueBtn->setGeometry(welcomeContinueRect());
        welcomeContinueBtn->setColor(Color::rgb(0xffffff));
        welcomeContinueBtn->setVisible(true);
        break;
    }
    case CardKind::Status:
        status->setGeometry({px(20.0), px(8.0), targetSz.width - px(40.0), px(48.0)});
        status->setColor(placeholderInk);
        status->setText(mode == 4 && field->text().empty() ? tr("Open the Cutefish history ↵") : tr("No results"));
        status->setVisible(true);
        break;
    case CardKind::Form:
        if (form == Form::Params && paramNote.empty()) {
            layoutActionParamSuggestions(targetSz.width);
        } else {
            if (form == Form::Params)
                status->setText(paramNote);
            status->setGeometry({px(20.0), px(8.0), targetSz.width - px(40.0), px(48.0)});
            status->setColor(fieldInk.withAlpha(0.85));
            status->setVisible(true);
        }
        break;
    case CardKind::None:
        break;
    }

    // Inline completion keeps Tab/Right behavior intact; while typing, show the
    // best match as plain gray "— Title" text with its app icon (V3 41 s).
    const int activeIdx = selected >= 0 ? selected : 0;
    completion = (!results.empty() && activeIdx < static_cast<int>(results.size()) && form == Form::None && !looking)
        ? results[activeIdx]["suffix"].toString() : "";
    std::string displaySuffix = completion;
    bool separatedSuffix = false;
    const bool showIconRight = showingPillIcon();
    if (phase == Phase::Suggest) {
        completion = askSuffix();
        displaySuffix = completion;
    } else if (showIconRight && activeIdx < static_cast<int>(results.size())) {
        const std::string bestTitle = results[activeIdx]["title"].toString();
        const std::string typed = field->text();
        const auto lowerAscii = [](std::string s) {
            for (char& ch : s) if (ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
            return s;
        };
        if (!bestTitle.empty() && lowerAscii(bestTitle) != lowerAscii(typed)) {
            displaySuffix = "— " + bestTitle;
            separatedSuffix = true;
        }
    }
    const RectF pr = pillRect();
    double fieldLeft = (mode > 0 && form == Form::None)
        ? m.fieldLeftMode
        : m.fieldLeftEmpty;
    const RectF chipR = activeChipRect();
    if (chipR.width > 0.0)
        fieldLeft = (chipR.right() - pillInset) + px(8.0);
    measure.setFontSize(m.fieldFontSize);
    measure.setText(field->text());
    double offset = measure.sizeHint().width;
    if (phase == Phase::Suggest) {
        measure.setText(displaySuffix);
        offset = std::min(offset, m.pillW - fieldLeft - px(20) - measure.sizeHint().width);
    }
    const bool hasRightIcon = (form == Form::None && !looking && field->text().empty() && mode != 3)
        || showIconRight;
    const double rightReserve = hasRightIcon ? m.fieldRightReserve + px(10.0) : px(20.0);
    const double gapBefore = separatedSuffix ? px(7.0) : 0.0;
    const double maxGhostW = m.pillW - fieldLeft - rightReserve - offset - gapBefore;
    ghost->setElide(Label::Elide::Right);
    measure.setText(displaySuffix);
    const double textW = std::min(std::max(0.0, maxGhostW), measure.sizeHint().width);
    const double ghostX = pr.x + fieldLeft + offset + gapBefore;
    ghost->setGeometry({ghostX, 0.0, textW, m.pillH});
    if (ghost->text() != displaySuffix)
        ghost->setText(displaySuffix);
    ghost->setColor(placeholderInk.withAlpha(0.75));
    const bool showGhost = !looking && !displaySuffix.empty() && maxGhostW > px(4.0);
    ghost->setVisible(showGhost);
    if (pillIcon) {
        if (showIconRight && activeIdx < static_cast<int>(results.size())) {
            const double iconSz = px(26.0);
            const auto& topRow = results[activeIdx];
            const std::string iconName = topRow["icon"].toString();
            pillIcon->setGeometry({pr.right() - px(34.6) - iconSz * 0.5,
                                   pr.y + (m.pillH - iconSz) * 0.5, iconSz, iconSz});
            pillIcon->setSize(static_cast<int>(iconSz));
            if (pillIcon->iconName() != iconName) {
                pillIcon->setIconName(iconName);
                if (pillIcon->path(1).empty())
                    pillIcon->setIconName(topRow["fallback"].toString("application-x-executable"));
            }
            pillIcon->setVisible(true);
        } else {
            pillIcon->setVisible(false);
        }
    }

    if (!pending || kind == CardKind::Menu)
        animateCardTo(targetSz.width, targetSz.height, kind);
    markCardContentChanged();
    if (cardChrome)
        cardChrome->requestPaint();
    if (cardRoot)
        cardRoot->requestPaint();
    syncCaretOverlay();
    requestPaint();
}

void ElegantPanel::search(bool modeTransition)
{
    if (!mode && form == Form::None && field->text() == "?") {
        showingWelcome = true;
        quickMenu = false;
        looking = false;
        pending = false;
        debounce.stop();
        refresh();
        return;
    }
    if (showingWelcome && !modeTransition && field->text() != "?")
        showingWelcome = false;
    tryConsumeTypedFilter();
    const bool hasQuery = !field->text().empty() || !chipPrefix.empty();
    const bool suggesting = simulate && !mode && form == Form::None && facet.empty() && chipPrefix.empty()
                           && assistant::question(field->text());
    const bool keepInPlace = !modeTransition && !suggesting
        && phase == Phase::Idle && form == Form::None && !looking && !quickMenu
        && !grid() && hasQuery
        && (activeCardKind == CardKind::List || activeCardKind == CardKind::Status);
    phase = suggesting ? Phase::Suggest : Phase::Idle;
    ++generation;
    debounce.stop();
    confirming = false;
    looking = false;
    answer = false;
    if (keepInPlace) {
        // Live typing inside the same mode updates results in place: never blur,
        // empty, or crossfade the card while waiting for the next response.
        inPlacePending = true;
        pending = true;
        quickMenu = false;
        field->setPlaceholder(tr(kModeHints[mode]));
        debounce.start(24ms);
        refresh();
        return;
    }
    inPlacePending = false;
    if (!outgoing->isVisible() && !(suggesting && phase == Phase::Suggest)) retainContent();
    hasKeyboardSelection = false;
    selected = -1;
    hoverRow = -1;
    first = 0;
    scrollY = scrollTargetY = scrollVel = 0.0;
    scrollSmooth = scrollInertial = false;
    lastPreciseScrollNs = 0;
    catalog = FlowGrid{elegant::Metrics::gridCols, elegant::Metrics::gridRows};
    if (field->text().empty() && chipPrefix.empty()) {
        facet.clear();
        facets.clear();
    }
    results.clear();
    listSlots.clear();
    listContentH = 0.0;
    gridCategories.clear();
    pending = !suggesting && (mode != 0 || hasQuery);
    field->setPlaceholder(chipPrefix.empty() ? tr(kModeHints[mode]) : tr("Filter by name…"));
    if (pending) {
        quickMenu = false;
        debounce.start(!hasQuery ? 1ms : 24ms);
    }
    refresh();
}

void ElegantPanel::switchMode(int nextMode)
{
    facet.clear();
    clearFilterChip(false);
    showingWelcome = false;
    quickMenu = false;
    mode = (nextMode == mode) ? 0 : nextMode;
    field->setFocus();
    search(true);
}

void ElegantPanel::toggleLayout()
{
    listApps = !listApps;
    if (groupedGrid() && selected >= 0)
        catalog.focus(selected);
    first = 0;
    scrollY = scrollTargetY = scrollVel = 0.0;
    scrollSmooth = scrollInertial = false;
    hoverRow = -1;
    if (Application::instance() && Application::instance()->platform() == Application::Platform::Wayland)
        sendIpc({{"op", "set_apps_view_mode"}, {"mode", listApps ? "list" : "grid"}});
    refresh();
}

void ElegantPanel::setQuickMenuVisible(bool show)
{
    quickMenu = show;
    hoveredMenu = -1;
    hasKeyboardSelection = false;
    refresh();
}

void ElegantPanel::select(int index)
{
    if (results.empty())
        return;
    hasKeyboardSelection = true;
    hoverRow = -1;
    selected = std::clamp(index, 0, static_cast<int>(results.size()) - 1);
    confirming = false;
    refresh();
    ensureSelectedVisible();
}

void ElegantPanel::moveBy(int rowsDelta, int colsDelta)
{
    if (results.empty())
        return;
    if (selected < 0) {
        if (groupedGrid())
            select(catalog.current());
        else
            select(0);
        return;
    }
    if (groupedGrid()) {
        catalog.move(rowsDelta, colsDelta);
        select(catalog.current());
    } else {
        select(selected + rowsDelta * (grid() ? elegant::Metrics::gridCols : 1) + colsDelta);
    }
}

void ElegantPanel::editAlias(const std::string& value)
{
    if (form == Form::None)
        original = field->text();
    form = Form::Alias;
    looking = confirming = quickMenu = false;
    field->setText(value);
    field->selectAll();
    field->setPlaceholder(tr("Quick key"));
    status->setText(format(tr("{name}  ·  Enter saves, empty removes"),
                           {{"name", results[selected]["title"].toString()}}));
    refresh();
}

void ElegantPanel::focusActionParam(int idx)
{
    if (actionParams.empty())
        return;
    const int n = static_cast<int>(actionParams.size());
    activeParam = ((idx % n) + n) % n;
    confirming = false;
    paramNote.clear();
    const auto& p = actionParams[activeParam];
    field->setFontSize(px(12.8));
    field->setText(p.value);
    field->setPlaceholder(p.label);
    const Color accentText = isDarkTheme ? Color::rgb(0x82b8ff) : Color::rgb(0x1f6feb);
    field->setPlaceholderColor(accentText);
    refresh();
    requestPaint(pillRect());
}

double ElegantPanel::computeActionParamsPillWidth() const
{
    if (actionParams.empty())
        return m.pillW;
    double w = px(54.0); // left action icon chip + gap
    const size_t n = std::min<size_t>(actionParams.size(), paramChipLbls.size());
    for (size_t i = 0; i < n; ++i) {
        const auto& param = actionParams[i];
        if (!param.prefix.empty()) {
            measure.setFontSize(px(13.0));
            measure.setText(param.prefix);
            w += measure.sizeHint().width + px(8.0);
        }
        const std::string chipText = param.value.empty() ? param.label : param.value;
        measure.setFontSize(px(12.8));
        measure.setText(chipText);
        const double minChip = px(66.0);
        const double maxChip = (static_cast<int>(i) == activeParam) ? px(210.0) : px(155.0);
        w += std::clamp(measure.sizeHint().width + px(22.0), minChip, maxChip);
        w += px(8.0);
    }
    w += px(14.0);
    measure.setFontSize(m.fieldFontSize);
    return std::clamp(w, m.pillW, surfaceW - px(16.0));
}

void ElegantPanel::layoutActionParamsInPill()
{
    paramChipRects.clear();
    if (actionParams.empty())
        return;

    const double targetW = computeActionParamsPillWidth();
    paramPillW = targetW;
    if (std::abs(body.width.x - targetW) > 0.5) {
        body.width = motion::Spring(targetW);
        submitOutline();
    }

    const RectF pr = pillRect();
    const Color ink = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.95) : Color::rgb(0x15171a).withAlpha(0.95);
    const Color accentText = isDarkTheme ? Color::rgb(0x82b8ff) : Color::rgb(0x1f6feb);

    if (paramActionIcon) {
        const double isz = px(26.0);
        paramActionIcon->setGeometry({pr.x + px(16.0), pr.y + (m.pillH - isz) * 0.5, isz, isz});
        paramActionIcon->setSize(static_cast<int>(isz));
        const std::string ico = (selected >= 0 && selected < static_cast<int>(results.size()))
            ? results[selected]["icon"].toString("mail-message-new")
            : "mail-message-new";
        paramActionIcon->setIconName(ico);
        if (paramActionIcon->path(1).empty())
            paramActionIcon->setIconName("mail-message-new");
        paramActionIcon->setVisible(!paramActionIcon->path(1).empty());
    }

    const double chipH = px(28.0);
    const double chipY = pr.y + (m.pillH - chipH) * 0.5;
    double x = pr.x + px(52.0);
    const double maxRight = pr.right() - px(16.0);

    const size_t n = std::min<size_t>(actionParams.size(), paramChipLbls.size());
    for (size_t i = 0; i < n; ++i) {
        const auto& param = actionParams[i];
        if (!param.prefix.empty()) {
            measure.setFontSize(px(13.0));
            measure.setText(param.prefix);
            const double preW = measure.sizeHint().width + px(4.0);
            paramPrefixLbls[i]->setText(param.prefix);
            paramPrefixLbls[i]->setGeometry({x, chipY, preW, chipH});
            paramPrefixLbls[i]->setColor(ink.withAlpha(0.84));
            paramPrefixLbls[i]->setVisible(true);
            x += preW + px(5.0);
        } else {
            paramPrefixLbls[i]->setVisible(false);
        }

        const bool isActive = static_cast<int>(i) == activeParam;
        const std::string chipText = param.value.empty() ? param.label : param.value;
        measure.setFontSize(px(12.8));
        measure.setText(chipText);
        const double maxChip = std::max(px(62.0), std::min(isActive ? px(210.0) : px(155.0), maxRight - x));
        const double chipW = std::clamp(measure.sizeHint().width + px(22.0), px(62.0), maxChip);
        const RectF cr{x, chipY, chipW, chipH};
        paramChipRects.push_back(cr);

        if (isActive) {
            paramChipLbls[i]->setVisible(false);
            field->setFontSize(px(12.8));
            field->setTextColor(ink);
            field->setPlaceholder(param.label);
            field->setPlaceholderColor(accentText);
            field->setGeometry({cr.x + px(9.0), cr.y, std::max(px(24.0), cr.width - px(18.0)), cr.height});
            if (fieldTextMirror)
                fieldTextMirror->setVisible(false);
        } else {
            paramChipLbls[i]->setText(chipText);
            paramChipLbls[i]->setGeometry({cr.x + px(6.0), cr.y, std::max(px(16.0), cr.width - px(12.0)), cr.height});
            paramChipLbls[i]->setColor(param.value.empty() ? accentText : ink);
            paramChipLbls[i]->setVisible(true);
        }
        x += chipW + px(8.0);
    }
    measure.setFontSize(m.fieldFontSize);
    for (size_t i = n; i < 4; ++i) {
        if (paramPrefixLbls[i]) paramPrefixLbls[i]->setVisible(false);
        if (paramChipLbls[i]) paramChipLbls[i]->setVisible(false);
    }
}

void ElegantPanel::updateActionParamSuggestions()
{
    paramFilteredSugs.clear();
    paramSugRects.clear();
    if (!paramNote.empty())
        return;
    if (activeParam >= 0 && activeParam < static_cast<int>(actionParams.size())) {
        const auto& cur = actionParams[activeParam];
        std::string needle = cur.value;
        for (char& ch : needle) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        for (const std::string& sug : cur.suggestions) {
            std::string hay = sug;
            for (char& ch : hay) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (needle.empty() || hay.find(needle) != std::string::npos) {
                paramFilteredSugs.push_back(sug);
                if (paramFilteredSugs.size() >= 3)
                    break;
            }
        }
    }
}

void ElegantPanel::layoutActionParamSuggestions(double cardW)
{
    paramSugRects.clear();
    const Color ink = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.95) : Color::rgb(0x15171a).withAlpha(0.95);
    double sy = px(8.0);
    for (size_t i = 0; i < paramFilteredSugs.size() && i < paramSugLbls.size(); ++i) {
        const RectF sr{px(10.0), sy, cardW - px(20.0), px(30.0)};
        paramSugRects.push_back(sr);
        paramSugLbls[i]->setText(paramFilteredSugs[i]);
        paramSugLbls[i]->setGeometry({sr.x + px(12.0), sr.y, sr.width - px(24.0), sr.height});
        paramSugLbls[i]->setColor(ink.withAlpha(0.92));
        paramSugLbls[i]->setVisible(true);
        sy += px(36.0);
    }
}

void ElegantPanel::finishForm()
{
    form = Form::None;
    submitting = confirming = false;
    paramNote.clear();
    actionParams.clear();
    activeParam = 0;
    paramPillW = 0.0;
    paramChipRects.clear();
    paramFilteredSugs.clear();
    paramSugRects.clear();
    body.width = motion::Spring(m.pillW);
    field->setFontSize(m.fieldFontSize);
    for (size_t i = 0; i < 4; ++i) {
        if (paramPrefixLbls[i]) paramPrefixLbls[i]->setVisible(false);
        if (paramChipLbls[i]) paramChipLbls[i]->setVisible(false);
        if (paramSugLbls[i]) paramSugLbls[i]->setVisible(false);
    }
    if (paramActionIcon) paramActionIcon->setVisible(false);
    field->setText(original);
    submitOutline();
    search(true);
}

void ElegantPanel::ask()
{
    if (!simulate || (phase != Phase::Suggest && phase != Phase::Response)) return;
    ++generation;
    debounce.stop();
    pending = false;
    elapsed = 0;
    expanded = false;
    phase = Phase::Working;
    field->setReadOnly(true);
    field->setPlaceholder("");
    field->setOpacity(0);
    fieldTextMirror->setVisible(false);
    ghost->setVisible(false);
    if (pillIcon) pillIcon->setVisible(false);
    caretBlinkAnim.stop();
    syncCaretOverlay();
    answerPane->setVisible(false);
    answerBlur->setVisible(false);
    busy->setText(tr("Working"));
    busy->setVisible(true);
    busy->setOpacity(0);
    animateCardTo(0, 0, CardKind::None);
    body.aim(busyWidth(82), 26 * unit, 0, 13 * unit, {24, .95}, {24, .95});
    frames.start();
}

void ElegantPanel::backToSearch()
{
    phase = Phase::Idle;
    field->setReadOnly(false);
    field->setOpacity(1);
    field->setFontSize(m.fieldFontSize);
    field->setText("");
    busy->setVisible(false);
    answerPane->setVisible(false);
    answerBlur->setVisible(false);
    answerBlur->mix(*answerPane, 0);
    const RectF pr = pillRect();
    body.radius.x = elegant::capsuleRadius(pr);
    body.radius.v = 0.0;
    body.aim(m.pillW, m.pillH, 0,
             m.pillRadius, {24, .95}, {24, .95});
    search(true);
    resetCaretBlink();
    frames.start();
}

void ElegantPanel::setReply(const assistant::Reply& reply)
{
    if (phase == reply.phase) return;
    phase = reply.phase;
    if (phase == Phase::Searching) {
        busy->setText(tr("Searching"));
        body.width.aim(busyWidth(80), {24, .99});
    } else if (phase == Phase::Response) {
        busy->setVisible(false);
        body.radius.x = elegant::capsuleRadius(pillRect());
        body.radius.v = 0.0;
        body.width.aim(206 * unit, {7, .66});
        body.radius.aim(18 * unit, {7, .66});
        summary->setText(std::string(reply.summary));
        detail->setText(std::string(reply.detail));
        field->setText("");
        field->setPlaceholder(tr("Ask"));
        field->setFontSize(10 * unit);
        field->setTextColor(Color::rgb(0xffffff));
        field->setPlaceholderColor(Color::rgb(0xffffff).withAlpha(.62));
    }
}

namespace {
double reveal(double time, double start, double end)
{
    const double u = std::clamp((time - start) / (end - start), 0., 1.);
    return .5 - .5 * std::cos(M_PI * u);
}
}

bool ElegantPanel::advanceAssistant(double dt)
{
    // Split long frames at provider events to apply each force only for
    // the time it was active. All timings are relative to V3 54.557.
    bool moving = false;
    if (inAssistant()) {
        const double until = elapsed + dt;
        for (double event : {assistant::Demo::searching, assistant::Demo::response,
                             assistant::Demo::response + .241}) {
            if (elapsed < event && until >= event) {
                body.step(event - elapsed);
                elapsed = event;
                setReply(provider.at(event));
                if (event > assistant::Demo::response)
                    body.height.aim(184 * unit, {12, .89});
            }
        }
        dt = until - elapsed;
        elapsed = until;
    }
    moving = body.step(dt);
    const auto pr = pillRect();
    if (inAssistant()) {
        const double t = elapsed - assistant::Demo::response;
        if (phase != Phase::Response) {
            busy->setGeometry({pr.x + 22*unit, pr.y, std::max(0., pr.width - 24*unit), pr.height});
            const double change = elapsed - assistant::Demo::searching;
            busy->setOpacity(phase == Phase::Working
                ? reveal(elapsed, .225, .566) * (1 - reveal(change, -.75, -.05))
                : reveal(change, .15, .274));
            moving = true;
        } else {
            const double controls = reveal(t, .425, .633);
            const double text = reveal(t, .766, .932);
            const double content = reveal(t, .857, 1.165);
            const double w = pr.width, h = pr.height;
            answerPane->setGeometry(pr);
            answerPane->setVisible(controls > 0);
            answerPane->setChildClipRadius(effectivePillRadius(pr));
            summary->setGeometry({15*unit, 33*unit, w-30*unit, 17*unit});
            summary->setOpacity(text);
            detail->setGeometry({15*unit, 56*unit, w-30*unit, 55*unit});
            detail->setOpacity(content);
            field->setGeometry({pr.x + 38*unit, pr.bottom()-25*unit, w-76*unit, 16*unit});
            field->setOpacity(controls);
            field->setReadOnly(controls < 1);
            answerBlur->setGeometry(pr);
            if (controls > 0) {
                // A single soft copy for each arriving layer.
                if (!probe::noContent && elapsed - dt <= assistant::Demo::response + .857 && content > 0) {
                    detail->setOpacity(1);
                    answerBlur->capture(*answerPane, 3.7);
                    detail->setOpacity(content);
                }
                const double blur = probe::noContent ? 0 : content > 0 ? content * (1-content) * 4 : 1-controls;
                answerBlur->mix(*answerPane, blur);
                answerBlur->setOpacity(blur * controls);
                answerPane->setOpacity(controls * (1 - blur));
                answerPane->requestPaint();
            }
            moving |= t < 1.165;
        }
    }
    if (moving || bodyMoving) {
        const RectF current = pillRect();
        if (current == submitted.pill && (phase == Phase::Working || phase == Phase::Searching)) {
            // Only the orbital dots and their glow need repainting once settled.
            requestPaint({current.x, current.y, 28 * unit, current.height});
        } else {
            if (current != submitted.pill) requestPaint(submitted.pill);
            requestPaint(current);
        }
    }
    bodyMoving = moving;
    return moving;
}

void ElegantPanel::paintAnswer(Painter& p)
{
    const auto r = answerPane->localRect();
    const auto ink = Color::rgb(0xffffff).withAlpha(.92);
    const auto dark = Color::rgb(0).withAlpha(.24);
    const double y = r.height - 17*unit, right = r.width - 17*unit;
    p.drawLine({14*unit, 13*unit}, {20*unit, 19*unit}, ink, 1.5);
    p.drawLine({20*unit, 13*unit}, {14*unit, 19*unit}, ink, 1.5);
    p.drawLine({right-4*unit, 20*unit}, {right+4*unit, 12*unit}, ink, 1.5);
    for (int sign : {-1, 1}) {
        PointF tip{right + sign*4*unit, (16-sign*4)*unit};
        p.drawLine(tip, {tip.x-sign*3*unit, tip.y}, ink, 1.5);
        p.drawLine(tip, {tip.x, tip.y+sign*3*unit}, ink, 1.5);
    }
    p.fillRoundedRect({31*unit, y-8*unit, r.width-62*unit, 16*unit}, 8*unit, dark);
    for (double x : {17*unit, right})
        p.fillEllipse({x-9*unit, y-8*unit, 18*unit, 16*unit}, dark);
    p.drawLine({14*unit,y}, {20*unit,y}, ink, 1.5);
    p.drawLine({17*unit,y-3*unit}, {17*unit,y+3*unit}, ink, 1.5);
    elegant::drawMicrophoneIcon(p, {right,y}, ink, m.scale);
    const RectF box{8*unit, 56*unit, r.width-16*unit, 55*unit};
    p.multiplyOpacity(reveal(elapsed-assistant::Demo::response, .857, 1.165));
    p.fillRoundedRect(box, 14*unit, LinearGradient::vertical(box, Color::rgb(0x365670), Color::rgb(0x10324f)));
}

void ElegantPanel::activate(bool secondary)
{
    if (pending)
        return;
    if (results.empty()) {
        if (mode == 4 && field->text().empty()) {
            dismiss(true);
            sendIpc({{"op", "history"}});
        }
        return;
    }
    const int targetIdx = selected >= 0 ? selected : (!field->text().empty() ? 0 : -1);
    if (targetIdx < 0 || targetIdx >= static_cast<int>(results.size()))
        return;
    selected = targetIdx;
    auto& result = results[selected];
    if (result["params"].isArray() && !result["params"].toArray().empty()) {
        original = field->text();
        actionParams.clear();
        const std::string arg = result["argument"].toString();
        for (const auto& pv : result["params"].toArray()) {
            if (!pv.isObject())
                continue;
            ActionParamState st;
            st.id = pv["id"].toString();
            st.label = pv["label"].toString();
            st.prefix = pv["prefix"].toString();
            st.required = !pv.contains("required") || pv["required"].toBool();
            if (pv["suggestions"].isArray()) {
                for (const auto& sv : pv["suggestions"].toArray()) {
                    if (sv.isString())
                        st.suggestions.push_back(sv.toString());
                }
            }
            actionParams.push_back(std::move(st));
        }
        if (!actionParams.empty()) {
            // What was typed after the quick key goes to the first required field.
            const auto target = std::find_if(actionParams.begin(), actionParams.end(),
                                             [](const ActionParamState& p) { return p.required; });
            (target == actionParams.end() ? actionParams.front() : *target).value = arg;
            form = Form::Params;
            looking = confirming = quickMenu = false;
            int startIdx = 0;
            if (!arg.empty() && actionParams.size() > 1) {
                for (size_t i = 0; i < actionParams.size(); ++i) {
                    if (actionParams[i].value.empty()) {
                        startIdx = static_cast<int>(i);
                        break;
                    }
                }
            }
            focusActionParam(startIdx);
            return;
        }
    }
    if (result["open_help"].toBool()) {
        field->setText("");
        openHelpOverlay();
        return;
    }
    if (result["prefix"].isString()) {
        const std::string fKey = result["filter_key"].toString();
        const std::string fLabel = result["filter_label"].toString();
        const std::string fPrefix = result["prefix"].toString();
        if (!fKey.empty() && !fLabel.empty()) {
            setChip(fKey, fLabel, fPrefix);
            field->setText("");
        } else {
            field->setText(fPrefix);
        }
        search();
        return;
    }
    if (!confirming && result["confirm"].toBool()) {
        looking = false;
        confirming = true;
        refresh();
        return;
    }
    if (result["copy"].isString())
        Clipboard::setText(result["copy"].toString());
    else
        sendIpc({{"op", "activate"}, {"id", generation}, {"index", selected}, {"secondary", secondary}});
    dismiss(true);
}

void ElegantPanel::selectGridCategory(size_t index)
{
    if (!groupedGrid() || index >= gridCategories.size())
        return;
    if (int(index) == catalog.active()) catalog.back();
    else catalog.open(int(index));
    scrollY = scrollTargetY = scrollVel = 0.0;
    scrollSmooth = scrollInertial = false;
    hoverRow = -1;
    select(catalog.current());
}

bool ElegantPanel::keyDown(const KeyEvent& e)
{
    if (showingWelcome) {
        if (e.key == key::Escape || e.key == key::Return || e.key == key::KeypadEnter) {
            if (!e.repeat)
                closeWelcome(true);
            return true;
        }
        return false;
    }
    if (inAssistant()) {
        if (e.key == key::Escape) backToSearch();
        else if ((e.key == key::Return || e.key == key::KeypadEnter) && !e.repeat) {
            if (phase == Phase::Response && !field->text().empty()) ask();
        } else return phase != Phase::Response;
        return true;
    }
    if (phase == Phase::Suggest) {
        if (e.key == key::Return || e.key == key::KeypadEnter) {
            if (!e.repeat) ask();
            return true;
        }
        if (e.key == key::Escape) {
            field->setText("");
            search();
            return true;
        }
        if (e.key == key::Tab || e.key == key::Right) return false;
    }
    const bool ctrl = e.modifiers & (ControlModifier | SuperModifier);
    if (InputField::pathKey(e.key))
        field->showPath(true);

    if (form != Form::None) {
        if (submitting) {
            if (e.key == key::Escape && form == Form::Params)
                sendIpc({{"op", "cancel_action"}});
            return true;
        }
        if (e.key == key::Escape) {
            finishForm();
            return true;
        }
        if (e.key != key::Return && e.key != key::KeypadEnter && e.key != key::Tab)
            return false;
        if (e.repeat)
            return true;
        if (form == Form::Params) {
            if (activeParam >= 0 && activeParam < static_cast<int>(actionParams.size()))
                actionParams[activeParam].value = field->text();
            if (e.key == key::Tab) {
                const int dir = (e.modifiers & ShiftModifier) ? -1 : 1;
                focusActionParam(activeParam + dir);
                return true;
            }
            // Enter advances to first missing required token, or runs the action.
            for (size_t i = 0; i < actionParams.size(); ++i) {
                if (actionParams[i].required && actionParams[i].value.empty()) {
                    focusActionParam(static_cast<int>(i));
                    return true;
                }
            }
            if (!confirming && results[selected]["confirm"].toBool()) {
                confirming = true;
                paramNote = tr("Press Enter again to confirm  ·  Esc goes back");
                refresh();
                return true;
            }
            confirming = false;
            paramNote.clear();
            Json::Object vals;
            for (const auto& p : actionParams)
                vals.emplace_back(p.id, Json(p.value));
            submitting = true;
            sendIpc({{"op", "run_action"}, {"id", generation}, {"index", selected}, {"values", Json::object(std::move(vals))}});
            return true;
        }
        submitting = true;
        sendIpc({{"op", "assign"}, {"id", generation}, {"index", selected}, {"alias", field->text()}});
        return true;
    }

    if (ctrl && e.key >= '0' && e.key <= '4') {
        switchMode(e.key - '0');
        return true;
    }
    if (ctrl && e.key == 'l' && browsingApps() && !looking) {
        toggleLayout();
        return true;
    }
    if (ctrl && e.key == key::Down && groupedGrid() && catalog.overview() && !looking) {
        catalog.expandCurrent();
        select(catalog.current());
        return true;
    }
    if (ctrl && e.key == 'v' && mode == 4) {
        dismiss(true);
        sendIpc({{"op", "history"}});
        return true;
    }
    if (ctrl && !results.empty()) {
        const int actionIdx = selected >= 0 ? selected : (!field->text().empty() ? 0 : -1);
        if (actionIdx >= 0 && actionIdx < static_cast<int>(results.size())) {
            const auto& r = results[actionIdx];
            if (e.key == 'k' && r["action"].toBool()) {
                selected = actionIdx;
                editAlias(r["alias"].toString());
                return true;
            }
            if (e.key == 'r' && r["path"].isString()) {
                selected = actionIdx;
                activate(true);
                return true;
            }
            if (e.key == 'c' && !field->hasSelection()) {
                if (r["uri"].isString()) {
                    MimeData data;
                    data.setText(r["path"].toString());
                    data.setUrls({r["uri"].toString()});
                    Clipboard::setMimeData(data);
                } else {
                    Clipboard::setText(r["copy"].toString(r["url"].toString(r["title"].toString())));
                }
                return true;
            }
        }
    }
    if (ctrl && e.key == 'y') {
        const int peekIdx = selected >= 0 ? selected : (!results.empty() ? 0 : -1);
        if (peekIdx >= 0 && peekIdx < static_cast<int>(results.size()) && !results[peekIdx]["prefix"].isString()) {
            if (!e.repeat) {
                selected = peekIdx;
                looking = !looking;
                confirming = false;
                refresh();
            }
            return true;
        }
    }
    if (!mode && !looking && !history.empty() &&
        ((e.key == key::Up && (field->text().empty() || recalled >= 0)) ||
         (e.key == key::Down && recalled >= 0))) {
        clearFilterChip(false);
        recalled = std::clamp(recalled + (e.key == key::Up ? 1 : -1), -1, static_cast<int>(history.size()) - 1);
        field->setText(recalled < 0 ? "" : history[recalled]);
        search();
        return true;
    }

    if (showingMenu() && (e.key == key::Up || e.key == key::Down || e.key == key::Tab)) {
        const bool reverse = e.key == key::Up || (e.key == key::Tab && (e.modifiers & ShiftModifier));
        hoveredMenu = (hoveredMenu < 0 ? (reverse ? 3 : 0) : (hoveredMenu + (reverse ? 3 : 1)) % 4);
        hasKeyboardSelection = true;
        cardChrome->requestPaint();
        return true;
    }
    if (e.key == key::Tab && !looking && groupedGrid() && catalog.categories()) {
        const int next = catalog.active() + ((e.modifiers & ShiftModifier) ? -1 : 1);
        const int n = catalog.categories();
        catalog.open(next == n ? -1 : next < -1 ? n - 1 : next);
        scrollY = scrollTargetY = scrollVel = 0.0;
        scrollSmooth = scrollInertial = false;
        select(catalog.current());
        return true;
    }
    switch (e.key) {
    case key::Escape:
        if (looking) {
            looking = confirming = false;
            refresh();
        } else if (groupedGrid() && !catalog.overview()) {
            catalog.back();
            select(catalog.current());
        } else if (!facet.empty()) {
            facet.clear();
            search();
        } else if (!chipPrefix.empty()) {
            clearFilterChip(true);
        } else if (!field->text().empty()) {
            field->setText("");
            recalled = -1;
            search();
        } else if (mode) {
            switchMode(0);
        } else if (quickMenu) {
            quickMenu = false;
            refresh();
        } else {
            dismiss();
        }
        return true;
    case key::BackSpace:
        if (!chipPrefix.empty() && !field->hasSelection() && field->cursorPosition() == 0) {
            clearFilterChip(true);
            return true;
        }
        if (!mode || !field->text().empty())
            return false;
        switchMode(0);
        return true;
    case key::PageDown:
        moveBy(grid() ? elegant::Metrics::gridRows : 7);
        return true;
    case key::PageUp:
        moveBy(-(grid() ? elegant::Metrics::gridRows : 7));
        return true;
    case key::Down:
        moveBy(1);
        return true;
    case key::Up:
        moveBy(-1);
        return true;
    case key::Left:
        if (!grid())
            return false;
        moveBy(0, -1);
        return true;
    case key::Return:
    case key::KeypadEnter:
        if (!e.repeat) {
            if (showingMenu()) switchMode(std::max(0, hoveredMenu) + 1);
            else activate(ctrl);
        }
        return true;
    case key::Tab:
    case key::Right:
        if (grid()) {
            moveBy(0, 1);
            return true;
        }
        if (completion.empty() || field->hasSelection() || field->cursorPosition() != field->text().size())
            return false;
        field->setText(field->text() + completion);
        search();
        return true;
    default:
        return false;
    }
}

void ElegantPanel::pointerPress(const PointerEvent& e)
{
    if (e.button != MouseButton::Left)
        return;
    const auto [x, y] = e.position;
    const RectF pr = pillRect();
    if (form == Form::Params) {
        if (pr.contains({x, y})) {
            for (size_t i = 0; i < paramChipRects.size(); ++i) {
                if (paramChipRects[i].contains({x, y})) {
                    if (activeParam >= 0 && activeParam < static_cast<int>(actionParams.size()))
                        actionParams[activeParam].value = field->text();
                    focusActionParam(static_cast<int>(i));
                    field->setFocus();
                    return;
                }
            }
            field->setFocus();
            host.startMove();
        } else {
            finishForm();
        }
        return;
    }
    if (form != Form::None)
        return;

    if (inAssistant() && pr.contains({x,y})) {
        if (phase == Phase::Response && y < 32 * unit) {
            if (x < pr.x + 32 * unit) backToSearch();
            else if (x > pr.right() - 32 * unit) {
                expanded = !expanded;
                body.aim(expanded ? m.pillW : 206 * unit,
                         expanded ? m.gridH : 184 * unit,
                         0, 18 * unit, {7,.66}, {12,.89});
                frames.start();
            } else host.startMove();
        } else field->setFocus();
        return;
    }

    // Pill interactions: drag area, mode return icon, filter chip, and ellipsis layout toggle.
    if (pr.contains({x, y})) {
        const RectF chipR = activeChipRect();
        if (chipR.width > 0.0 && chipR.contains({x, y})) {
            clearFilterChip(true);
            field->setFocus();
            return;
        }
        if (browsingApps() && !looking && x >= pr.right() - px(56.0)) {
            toggleLayout();
            return;
        }
        if (mode != 0 && x <= pr.x + px(48.0)) {
            switchMode(0);
            return;
        }
        field->setFocus();
        host.startMove();
    } else {
        dismiss();
    }
}

Json::Object ElegantPanel::navigationState() const
{
    return {{"mode",mode}, {"text",field->text()}, {"chip",chipKey}, {"welcome",showingWelcome}, {"indexing",indexingActive}, {"selected",selected},
            {"hover",hoverRow}, {"keyboard_selected",hasKeyboardSelection},
            {"scroll_y",scrollY}, {"scroll_target_y",scrollTargetY},
            {"scroll_vel",scrollVel}, {"scroll_inertial",scrollInertial},
            {"blur_strength",glass.blur}, {"glass_tint",glassTint},
            {"glass_tint_alpha",appliedPillGlass ? appliedPillGlass->tintAlpha : 0.0},
            {"blur_sigma",appliedPillGlass ? appliedPillGlass->blurSigma : 0.0},
            {"pill_capsule",isPillCapsule()},
            {"pill_rim_compositor",appliedPillGlass ? appliedPillGlass->rim : 0.0},
            {"pill_shape_circular",submittedPillShapeCircular},
            {"pill_body_shape_circular",submittedBodyShapeCircular},
            {"card_capsule",isCardCapsule()},
            {"card_rim_compositor",appliedCardGlass ? appliedCardGlass->rim : 0.0},
            {"card_shape_circular",submittedCardShapeCircular},
            {"rows",static_cast<int64_t>(results.size())},
            {"note",paramNote},
            {"pending",pending},
            {"in_place",inPlacePending},
            {"outgoing_visible",outgoing && outgoing->isVisible()},
            {"blur_visible",cardBlur && cardBlur->isVisible()},
            {"clarity",clarity.x},
            {"incoming",incoming.x},
            {"ghost",ghost ? ghost->text() : std::string()},
            {"ghost_visible",ghost && ghost->isVisible()},
            {"filters_count",static_cast<int64_t>(facets.size())},
            {"first",first}, {"category",catalog.active()}, {"slot",catalog.cursorSlot()},
            {"menu",hoveredMenu}, {"visible",visible}, {"preview",looking},
            {"pill_h",pillRect().height},
            {"pill_radius",effectivePillRadius(pillRect())},
            {"pill_radius_skia",paintedPillRadius},
            {"pill_radius_blur",submittedBlurPillRadius},
            {"pill_radius_body_shape",submittedBodyShapePillRadius},
            {"card_h",cardRoot && cardRoot->isVisible() ? elegant::alignRectToPixels(cardRoot->geometry()).height : 0.0},
            {"card_radius",cardRoot && cardRoot->isVisible() ? effectiveCardRadius(elegant::alignRectToPixels(cardRoot->geometry())) : 0.0},
            {"card_radius_skia",paintedCardRadius},
            {"card_radius_blur",submittedBlurCardRadius},
            {"card_radius_chrome",paintedCardChromeRadius},
            {"card_clip_radius",appliedCardClipRadius},
            {"continuous_corners",isContinuousCorners}};
}

int ElegantPanel::gridSlotAt(PointF point) const
{
    const double left = (curCardW - m.gridW) / 2 + m.gridPadX;
    const double top = gridCategories.empty() ? px(18) : px(6) + (m.gridTopOffset - px(6))*gridStripReveal;
    if (point.x < left || point.y < top) return -1;
    const int col = int((point.x - left) / m.gridCellW);
    const int row = int((point.y - top + scrollY) / m.gridCellH);
    if (col < 0 || col >= m.gridCols || row < 0) return -1;
    const int absSlot = row * m.gridCols + col;
    if (groupedGrid())
        return catalog.at(absSlot) >= 0 ? absSlot : -1;
    return absSlot < static_cast<int>(results.size()) ? absSlot : -1;
}

void ElegantPanel::cardPointerPress(const PointerEvent& e)
{
    if (e.button != MouseButton::Left || pending)
        return;
    const RectF cr = cardRect();
    if (!cr.contains(e.position))
        return;
    if (form == Form::Params) {
        const double pxLocal = e.position.x - cr.x;
        const double pyLocal = e.position.y - cr.y;
        for (size_t i = 0; i < paramSugRects.size() && i < paramFilteredSugs.size(); ++i) {
            if (paramSugRects[i].contains({pxLocal, pyLocal})) {
                if (activeParam >= 0 && activeParam < static_cast<int>(actionParams.size())) {
                    actionParams[activeParam].value = paramFilteredSugs[i];
                    field->setText(paramFilteredSugs[i]);
                    refresh();
                }
                field->setFocus();
                return;
            }
        }
        return;
    }
    if (form != Form::None)
        return;
    if (phase == Phase::Suggest) {
        ++generation;
        phase = Phase::Idle;
        retainContent();
        pending = true;
        debounce.start(1ms);
        refresh();
        field->setFocus();
        return;
    }
    if (inAssistant()) return;
    const double cx = e.position.x - cr.x;
    const double cy = e.position.y - cr.y;

    if (showingWelcome) {
        if (welcomeContinueRect().contains({cx, cy})) {
            closeWelcome(true);
            field->setFocus();
            return;
        }
        if (welcomePrefsRect().contains({cx, cy})) {
            if (!welcomeMarkedSeen) {
                welcomeMarkedSeen = true;
                sendIpc({{"op", "welcome_seen"}});
            }
            sendIpc({{"op", "open_settings"}});
            dismiss(true);
            return;
        }
        return;
    }

    if (looking) {
        looking = confirming = false;
        refresh();
        return;
    }

    if (showingMenu()) {
        const int idx = static_cast<int>((cy - m.menuPadY) / m.menuRowH);
        if (cy >= m.menuPadY && idx >= 0 && idx < 4)
            switchMode(idx + 1);
        return;
    }

    if (grid()) {
        // Check top category chip strip first.
        if (!gridCategories.empty() && cy < m.gridChipStripH) {
            for (size_t i = 0; i < chips.size(); ++i) {
                if (chips[i]->isVisible() && chips[i]->geometry().contains({cx-cardContent->geometry().x,cy-cardContent->geometry().y})) {
                    selectGridCategory(firstCategory + i);
                    break;
                }
            }
            field->setFocus();
            return;
        }
        const int absSlot = gridSlotAt({cx,cy});
        if (absSlot >= 0) {
            const int idx = groupedGrid() ? catalog.at(absSlot) : absSlot;
            if (groupedGrid())
                catalog.focus(idx);
            if (idx >= 0) {
                selected = idx;
                activate(false);
            }
        }
        return;
    }

    // Contextual source filter chips above search results.
    if (filtered() && cy < m.filterBarH) {
        const auto rects = filterChipRects(cr.width);
        for (size_t i = 0; i < rects.size(); ++i) {
            if (rects[i].contains({cx, cy})) {
                const auto next = facets[i]["key"].toString();
                facet = (next == "all" || next == facet) ? "" : next;
                mode = 0;
                search();
                break;
            }
        }
        field->setFocus();
        return;
    }

    const double rowH = currentListRowH();
    const double contentY = cy + scrollY;
    for (const auto& slot : listSlots) {
        if (contentY >= slot.y && contentY < slot.y + rowH) {
            if (mode == 4 && slot.resultIndex >= 0 && slot.resultIndex < static_cast<int>(results.size())) {
                const double bx = cr.width - m.copyBtnRightInset;
                const double by = slot.y + rowH * 0.5;
                const double dx = cx - bx;
                const double dy = contentY - by;
                if (dx * dx + dy * dy <= px(14.0) * px(14.0)) {
                    const auto& r = results[slot.resultIndex];
                    Clipboard::setText(r["copy"].toString(r["url"].toString(r["title"].toString())));
                    return;
                }
            }
            selected = slot.resultIndex;
            activate(false);
            return;
        }
    }
    if (results.empty())
        activate(false);
}

bool ElegantPanel::scroll(const ScrollEvent& e)
{
    return cardScroll(e);
}

bool ElegantPanel::cardScroll(const ScrollEvent& e)
{
    if (form != Form::None)
        return true;
    if (inAssistant() || phase == Phase::Suggest || pending)
        return true;
    if (activeCardKind != CardKind::List && activeCardKind != CardKind::Grid)
        return true;

    // Scrolling hides keyboard selection and never changes `selected`.
    if (hasKeyboardSelection) {
        hasKeyboardSelection = false;
        if (cardChrome)
            cardChrome->requestPaint();
    }

    const double maxOff = maxScrollOffset();
    if (maxOff <= 0.5)
        return true;

    if (e.precise) {
        const uint64_t nowNs = e.time ? uint64_t(e.time) * 1'000'000ULL : monotonicNs();
        if (e.stop) {
            const bool recent = lastPreciseScrollNs && nowNs >= lastPreciseScrollNs
                && (nowNs - lastPreciseScrollNs) <= 80'000'000ULL;
            lastPreciseScrollNs = 0;
            if (recent && std::abs(scrollVel) > 40.0) {
                scrollInertial = true;
                scrollSmooth = false;
                frames.start();
            } else {
                scrollVel = 0.0;
                scrollInertial = false;
            }
            return true;
        }
        double dt = 1.0 / 120.0;
        if (lastPreciseScrollNs && nowNs > lastPreciseScrollNs)
            dt = std::clamp((nowNs - lastPreciseScrollNs) * 1e-9, 1.0 / 240.0, 0.1);
        lastPreciseScrollNs = nowNs;
        scrollInertial = false;
        scrollSmooth = false;
        const double instVel = std::clamp(e.deltaY / dt, -4000.0, 4000.0);
        if (instVel * scrollVel < 0.0)
            scrollVel = instVel;
        else
            scrollVel = 0.65 * instVel + 0.35 * scrollVel;
        scrollY = std::clamp(scrollY + e.deltaY, 0.0, maxOff);
        scrollTargetY = scrollY;
        applyScrollLayout();
        return true;
    }

    // Discrete mouse wheel: smooth exponential scroll without moving selection.
    const double step = grid() ? m.gridCellH : currentListRowH();
    const double delta = e.value120Y ? (e.value120Y / 120.0) * step : e.deltaY;
    if (std::abs(delta) < 0.01)
        return true;
    const double base = scrollSmooth ? scrollTargetY : scrollY;
    scrollTargetY = std::clamp(base + delta, 0.0, maxOff);
    scrollVel = 0.0;
    scrollInertial = false;
    scrollSmooth = true;
    frames.start();
    return true;
}

void ElegantPanel::motion(bool moved)
{
    if (!visible || closing || inAssistant())
        return;
    const PointF pt = host.pointerPosition();
    const RectF pr = pillRect();

    // Moving the pointer over the empty pill reveals the detached 4-row quick menu.
    if (moved && !mode && field->text().empty() && form == Form::None && pr.contains(pt) && !quickMenu) {
        quickMenu = true;
        refresh();
        return;
    }
    if (!host.pointerInside() && (!cardWin || !cardWin->pointerInside()))
        cardPointerMoved({-1, -1});
}

void ElegantPanel::popupMotion(bool moved)
{
    if (!visible || closing || inAssistant() || !cardWin || !cardRoot)
        return;
    const PointF pt = cardWin->pointerPosition();
    const auto& r = cardRoot->geometry();
    if (moved || !cardWin->pointerInside())
        cardPointerMoved(cardWin->pointerInside() ? PointF{pt.x - r.x, pt.y - r.y} : PointF{-1, -1});
}

void ElegantPanel::cardPointerMoved(PointF pt)
{
    if (!visible || closing || inAssistant())
        return;
    const RectF cr = cardRect();
    bool chromeDirty = false;
    // Moving the pointer clears keyboard selection without changing `selected`.
    if (hasKeyboardSelection) {
        hasKeyboardSelection = false;
        chromeDirty = true;
    }

    int nextHover = -1;
    if (cr.contains(pt) && !looking && !pending && !confirming && form == Form::None && phase == Phase::Idle) {
        if (grid()) {
            const int absSlot = gridSlotAt(pt);
            if (absSlot >= 0)
                nextHover = groupedGrid() ? catalog.at(absSlot) : absSlot;
        } else if (activeCardKind == CardKind::List) {
            const double viewTop = filtered() ? m.filterBarH : 0.0;
            if (pt.y >= viewTop) {
                const double contentY = pt.y + scrollY;
                for (const auto& item : listSlots) {
                    if (contentY >= item.y && contentY < item.y + currentListRowH()) {
                        nextHover = item.resultIndex;
                        break;
                    }
                }
            }
        }
    }
    if (nextHover != hoverRow) {
        hoverRow = nextHover;
        chromeDirty = true;
    }

    if (showingMenu() && cr.contains(pt)) {
        const double cy = pt.y - cr.y - m.menuPadY;
        const int idx = (cy >= 0.0) ? static_cast<int>(cy / m.menuRowH) : -1;
        const int clamped = (idx >= 0 && idx < 4) ? idx : -1;
        if (clamped != hoveredMenu) {
            hoveredMenu = clamped;
            chromeDirty = true;
        }
    } else if (hoveredMenu != -1) {
        hoveredMenu = -1;
        chromeDirty = true;
    }

    if (chromeDirty) {
        if (cardChrome)
            cardChrome->requestPaint();
        markCardContentChanged();
        if (cardRoot)
            cardRoot->requestPaint();
    }
}

void ElegantPanel::requestThumbs()
{
    if (!visible || closing || results.empty())
        return;
    Json::Array paths;
    for (const auto& r : results) {
        const std::string p = r["path"].toString();
        if (p.empty() || !isThumbCandidatePath(p) || thumbPaths.contains(p))
            continue;
        paths.push_back(p);
        if (paths.size() >= 30)
            break;
    }
    if (paths.empty())
        return;
    sendIpc({{"op", "thumb"}, {"id", generation}, {"paths", std::move(paths)}});
}

void ElegantPanel::receive(const Json& msg)
{
    const auto op = msg["op"].toString();
    if (op == "ask" && simulate && phase == Phase::Suggest) {
        ask();
    } else if (op == "index_status") {
        const bool running = msg["indexing"].toBool();
        idxProcessed = msg["processed"].toInt(0);
        idxEstimated = std::max<int64_t>(msg["estimated_total"].toInt(0), msg["total_files"].toInt(0));
        indexingActive = running;
        updateWindowGeometry(curCardW, curCardH, curCardH > 0.5);
        requestPaint(pillRect());
        if (running) {
            frames.start();
            if (visible && !closing && Application::instance()
                && Application::instance()->platform() == Application::Platform::Wayland) {
                indexPollTimer.start(320ms);
            }
        } else {
            indexPollTimer.stop();
            frames.start(); // fade out smoothly
        }
    } else if (op == "thumbs") {
        if (!visible || msg["id"].toInt() != generation)
            return;
        bool added = false;
        if (msg["items"].isObject()) {
            for (const auto& [src, dst] : msg["items"].toObject()) {
                if (!dst.isString() || dst.toString().empty())
                    continue;
                if (thumbPaths.size() > 256)
                    thumbPaths.clear();
                if (thumbPaths.emplace(src, dst.toString()).second)
                    added = true;
            }
        }
        if (added) {
            markCardContentChanged();
            applyScrollLayout();
            if (cardChrome) cardChrome->requestPaint();
        }
        if (msg["pending"].toInt(0) > 0 && thumbRetries < 5)
            thumbTimer.start(300ms);
    } else if (op == "form") {
        if (!submitting || msg["id"].toInt() != generation)
            return;
        submitting = false;
        const auto error = msg["error"].toString();
        if (!error.empty()) {
            if (form == Form::Params) {
                paramNote = error;
                refresh();
            } else {
                status->setText(error);
            }
        } else if (form == Form::Alias) {
            finishForm();
        } else {
            dismiss(true);
        }
    } else if (op == "form_progress") {
        if (!submitting || form != Form::Params || msg["id"].toInt() != generation)
            return;
        const auto text = msg["message"].toString();
        paramNote = format(tr("{message}  ·  Esc cancels"),
                           {{"message", text.empty() ? std::string(tr("Running…")) : text}});
        refresh();
    } else if (op == "preview") {
        if (!looking || msg["id"].toInt() != generation || msg["index"].toInt() != selected)
            return;
        const bool image = msg["image"].toBool();
        picture->setVisible(image);
        const double h = targetCardSize().height;
        previewBody->setGeometry(image ? RectF{px(20.0), px(248.0), m.listW - px(40.0), px(68.0)}
                                       : RectF{px(20.0), px(52.0), m.listW - px(40.0), h - px(96.0)});
        previewBody->setMaximumLineCount(image ? 3 : 13);
        previewBody->setText(msg["body"].toString());
    } else if (op == "preview_pixels") {
        const std::string file = msg["file"].toString();
        if (!looking || msg["id"].toInt() != generation || msg["index"].toInt() != selected)
            discardPreviewPixels(file);
        else
            showPreviewPixels(*picture, file, host.scale());
    } else if (op == "results") {
        if (!visible || msg["id"].toInt() != generation)
            return;
        const bool wasInPlace = inPlacePending;
        inPlacePending = false;
        pending = false;
        if (!wasInPlace && cardBlur)
            cardBlur->invalidate();
        if (wasInPlace && outgoing && !outgoing->isVisible() && cardBlur && !cardBlur->isVisible()) {
            // Keep crisp in-place content during typing (do not restart blur handoff).
            incoming = motion::Spring(1.0);
        }
        results = msg["rows"].toArray();
        if (msg["filters"].isArray()) {
            Json::Array nextFacets = msg["filters"].toArray();
            if (nextFacets.size() > chips.size())
                nextFacets.resize(chips.size());
            bool same = nextFacets.size() == facets.size();
            for (size_t i = 0; same && i < nextFacets.size(); ++i) {
                same = nextFacets[i]["key"].toString() == facets[i]["key"].toString()
                    && nextFacets[i]["title"].toString() == facets[i]["title"].toString();
            }
            if (!same)
                facets = std::move(nextFacets);
        }
        answer = msg["answer"].toBool();
        if (browsingApps())
            catalog.load(msg["sections"], static_cast<int>(results.size()));
        preloadResultIcons();
        thumbRetries = 0;
        thumbTimer.stop();
        selected = -1;
        hasKeyboardSelection = false;
        hoverRow = -1;
        scrollY = scrollTargetY = scrollVel = 0.0;
        scrollSmooth = scrollInertial = false;
        refresh();
        requestThumbs();
    } else if (op == "clear_history") {
        history.clear();
        recalled = -1;
    } else if (op == "reload_config") {
        if (msg.contains("apps_view_mode") && msg["apps_view_mode"].isString())
            listApps = msg["apps_view_mode"].toString() == "list";
        if (msg.contains("simulate_answers"))
            simulate = msg["simulate_answers"].toBool();
        if (msg["history"].isArray()) {
            history.clear();
            for (const auto& entry : msg["history"].toArray()) {
                if (entry.isString()) history.push_back(entry.toString());
            }
        }
        isDarkTheme = Theme::current().darkMode;
        glass = elegant::readGlassSettings();
        glass.update(msg);
        glassTint = glass.tintAmount();
        syncGlassMaterials();
        refresh();
    } else if (op == "close") {
        dismiss();
    } else if (op == "preview_params" && msg["params"].isArray()) {
        original = field->text();
        actionParams.clear();
        for (const auto& pv : msg["params"].toArray()) {
            if (!pv.isObject()) continue;
            ActionParamState st;
            st.id = pv["id"].toString();
            st.label = pv["label"].toString();
            st.prefix = pv["prefix"].toString();
            st.value = pv["value"].toString();
            st.required = !pv.contains("required") || pv["required"].toBool();
            if (pv["suggestions"].isArray()) {
                for (const auto& sv : pv["suggestions"].toArray()) {
                    if (sv.isString()) st.suggestions.push_back(sv.toString());
                }
            }
            actionParams.push_back(std::move(st));
        }
        if (!actionParams.empty()) {
            form = Form::Params;
            looking = confirming = quickMenu = false;
            focusActionParam(std::clamp<int>(msg["active"].toInt(0), 0, static_cast<int>(actionParams.size()) - 1));
        }
    } else if (op == "show" || op == "toggle") {
        if (visible && !closing && op == "toggle") {
            dismiss();
            return;
        }
        if (inAssistant()) backToSearch();
        simulate = msg["simulate_answers"].toBool();
        if (msg.contains("apps_view_mode") && msg["apps_view_mode"].isString())
            listApps = msg["apps_view_mode"].toString() == "list";
        if (msg["history"].isArray()) {
            history.clear();
            for (const auto& entry : msg["history"].toArray()) {
                if (entry.isString()) history.push_back(entry.toString());
            }
        }
        isDarkTheme = Theme::current().darkMode;
        glass = elegant::readGlassSettings();
        glass.update(msg);
        glassTint = glass.tintAmount();
        syncGlassMaterials();
        visible = true;
        closing = false;
        showingWelcome = false;
        clearFilterChip(false);
        form = Form::None;
        submitting = false;
        quickMenu = false;
        hoveredMenu = -1;
        recalled = -1;
        const int prevMode = mode;
        const bool wasVisible = visible && !closing;
        field->setText(msg["text"].toString());
        const int targetMode = std::clamp<int>(msg["mode"].toInt(), 0, 4);
        if (wasVisible && targetMode == prevMode && form == Form::None && !looking && !quickMenu) {
            search(false);
        } else {
            mode = 0;
            switchMode(targetMode);
        }
        if (msg.contains("welcome_seen")) {
            welcomeMarkedSeen = msg["welcome_seen"].toBool();
            if (!welcomeMarkedSeen && field->text().empty())
                showingWelcome = true;
        }
        if (showingWelcome) {
            pending = false;
            debounce.stop();
            refresh();
        }
        resetToScreenCenter();
        startFadeIn();
        host.show();
        if (cardWin && !cardWinShown) {
            cardWin->show();
            cardWinShown = true;
        }
        field->setFocus();
        resetCaretBlink();
        if (Application::instance() && Application::instance()->platform() == Application::Platform::Wayland)
            sendIpc({{"op", "status"}});
    }
}

void ElegantPanel::lostFocus()
{
    dismiss();
}

void ElegantPanel::paint(Painter& p)
{
    const bool nativeGlass = host.backgroundGlassAvailable();
    const RectF pr = pillRect();
    const Color iconInk = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.62) : Color::rgb(0x15171a).withAlpha(0.58);

    // The body and the compositor share the exact same aligned geometry and corner curve.
    const bool pillCapsule = isPillCapsule();
    const double pillR = effectivePillRadius(pr);
    paintedPillRadius = pillR;
    elegant::paintPillSurface(p, pr, inAssistant() || isDarkTheme, nativeGlass, pillR,
                                  pillCapsule ? false : isContinuousCorners);
    if (pillCapsule)
        elegant::paintCapsuleRim(p, pr, pillR, inAssistant() || isDarkTheme);
    if (inAssistant()) {
        const auto t = elapsed - assistant::Demo::response;
        if (t < .350) {
            const double fade = reveal(elapsed, .225, .566) * (1 - reveal(t, .050, .350));
            // Larger iridescent 6-dot ring matching V3 55-58 s (cool blue ->
            // lavender -> pink glow behind crisp luminous white cores).
            constexpr std::array<uint32_t, 6> kDotColors = {
                0x7fbfff, 0xb298ff, 0xe894ff, 0xff92c4, 0xffb8d4, 0x8fd6ff
            };
            const double cx = pr.x + 13.0 * unit;
            const double cy = pr.y + 13.0 * unit;
            const double orbitR = 6.2 * unit;
            Canvas2D c(p);
            c.save();
            c.setComposite(Canvas2D::Composite::Screen);
            for (int i = 0; i < 6; ++i) {
                const double a = i * M_PI / 3 + .73 * elapsed;
                const double x = cx + orbitR * std::cos(a);
                const double y = cy + orbitR * std::sin(a);
                const double glow = (0.72 + 0.28 * ((i + 1) / 6.0)) * fade;
                const Color tint = Color::rgb(kDotColors[i]);
                Path dot;
                dot.addEllipse({x - 2.0 * unit, y - 2.0 * unit, 4.0 * unit, 4.0 * unit});
                c.setFillColor({tint.r / 255.0, tint.g / 255.0, tint.b / 255.0, 0.55 * glow});
                c.setShadow({0.0, 0.0}, 3.6 * unit,
                            {tint.r / 255.0, tint.g / 255.0, tint.b / 255.0, 0.90 * glow});
                c.fillPath(dot);
                c.setShadow({0.0, 0.0}, 1.4 * unit, {1.0, 1.0, 1.0, 0.72 * glow});
                c.setFillColor({1.0, 1.0, 1.0, (0.80 + 0.20 * ((i + 1) / 6.0)) * fade});
                c.fillPath(dot);
            }
            c.restore();
        }
        return;
    }

    // Left mode icon (hidden in mode 0 to keep the pill clean).
    if (form == Form::Params) {
        if (!paramActionIcon || !paramActionIcon->isVisible()) {
            // Original minimal envelope glyph when the theme has no mail icon.
            const double cx = pr.x + px(29.0);
            const double cy = pr.y + m.pillH * 0.5;
            const RectF env{cx - px(9.5), cy - px(6.8), px(19.0), px(13.6)};
            p.strokeRoundedRect(env, px(2.5), iconInk.withAlpha(0.86), 2);
            Path flap;
            flap.moveTo(env.x + px(1.5), env.y + px(1.8));
            flap.lineTo(cx, cy + px(1.2));
            flap.lineTo(env.right() - px(1.5), env.y + px(1.8));
            p.strokePath(flap, iconInk.withAlpha(0.86), 1.5, LineCap::Round, LineJoin::Round);
        }
        const Color chipFill = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.14) : Color::rgb(0xffffff).withAlpha(0.78);
        const Color idleEdge = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.22) : Color::rgb(0x000000).withAlpha(0.14);
        const Color accent = Color::rgb(0x287dff);
        for (size_t i = 0; i < paramChipRects.size(); ++i) {
            const bool active = static_cast<int>(i) == activeParam;
            p.fillRoundedRect(paramChipRects[i], px(8.0), chipFill);
            p.strokeRoundedRect(paramChipRects[i], px(8.0), active ? accent : idleEdge, active ? 2 : 1);
        }
        return;
    }
    if (mode > 0 && form == Form::None)
        elegant::drawModeIcon(p, mode - 1, {pr.x + px(28.0), pr.y + m.pillH * 0.5},
                                  iconInk.withAlpha(0.76), px(19.0));

    // Active filter chip inside the pill (e.g. [Imagem ×] iDB).
    const RectF chipR = activeChipRect();
    if (chipR.width > 0.0) {
        const Color chipBg = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.18) : Color::rgb(0x15171a).withAlpha(0.10);
        const Color chipEdge = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.24) : Color::rgb(0x15171a).withAlpha(0.16);
        p.fillRoundedRect(chipR, px(9.5), chipBg);
        p.strokeRoundedRect(chipR, px(9.5), chipEdge, 1);
    }

    // Subtle indexing progress line along the inner bottom edge of the pill (0 px layout shift).
    if (idxBarOpacity > 0.01) {
        p.save();
        p.clipRoundedRect(pr, pillR, pillCapsule ? Corners::Circular : (isContinuousCorners ? Corners::Continuous : Corners::Circular));
        p.multiplyOpacity(idxBarOpacity);
        const double bh = px(3.0);
        const double by = pr.bottom() - bh;
        p.fillRect({pr.x, by, pr.width, bh},
                   (isDarkTheme ? Color::rgb(0xffffff) : Color::rgb(0x15171a)).withAlpha(0.12));
        const Color accent = isDarkTheme ? Color::rgb(0x4a96ff) : Color::rgb(0x2574ea);
        if (idxEstimated > 0 && idxProcessed > 0) {
            const double frac = std::clamp(static_cast<double>(idxProcessed) / static_cast<double>(idxEstimated), 0.04, 1.0);
            p.fillRoundedRect({pr.x, by, pr.width * frac, bh}, bh * 0.5, accent);
        } else {
            const double segW = pr.width * 0.28;
            const double segX = pr.x + (pr.width + segW) * idxPhase - segW;
            p.fillRoundedRect({segX, by, segW, bh}, bh * 0.5, accent);
        }
        p.restore();
    }

    // Right pill icon rules:
    // - Microphone: ONLY in mode 0 empty (no form, not looking).
    // - Ellipsis (…): modes 1 (Apps), 2 (Files), 4 (Clipboard) when empty & not looking.
    // - Nothing: mode 3 (Actions) or while typing.
    if (form == Form::None && !looking && field->text().empty()) {
        const PointF rightCenter{pr.right() - px(34.6), pr.y + m.pillH * 0.5};
        if (mode == 0)
            elegant::drawMicrophoneIcon(p, rightCenter, iconInk, m.scale);
        else if (mode == 1 || mode == 2 || mode == 4)
            elegant::drawEllipsisIcon(p, rightCenter, iconInk, m.scale);
    }
}

void ElegantPanel::paintCard(Painter& p)
{
    const bool nativeGlass = host.backgroundGlassAvailable();
    const RectF cr = cardRect();
    if (cr.width <= 1.0 || cr.height <= 1.0)
        return;
    const bool cardCapsule = isCardCapsule();
    const double cardR = effectiveCardRadius(cr);
    paintedCardRadius = cardR;
    elegant::paintCardSurface(p, cr, isDarkTheme, nativeGlass, cardR,
                                  cardCapsule ? false : isContinuousCorners);
    if (cardCapsule)
        elegant::paintCapsuleRim(p, cr, cardR, isDarkTheme);
}

void ElegantPanel::paintCardChrome(Painter& p)
{
    const RectF cr = cardChrome->localRect();
    if (cr.width <= 1.0 || cr.height <= 1.0)
        return;

    const double radius = effectiveCardRadius(cr);
    paintedCardChromeRadius = radius;
    p.save();
    p.clipRoundedRect(cr, radius, (!isCardCapsule() && isContinuousCorners) ? Corners::Continuous : Corners::Circular);

    const CardKind kind = activeCardKind;
    if (kind == CardKind::Welcome) {
        const Color iconInk = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.90) : Color::rgb(0x15171a).withAlpha(0.86);
        const Color chipBg = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.11) : Color::rgb(0x15171a).withAlpha(0.07);
        for (int i = 0; i < 3; ++i) {
            const double ry = cr.y + px(56.0) + i * px(58.0);
            const RectF box{cr.x + px(22.0), ry + px(4.0), px(30.0), px(30.0)};
            p.fillRoundedRect(box, px(8.0), chipBg);
            const PointF ic{box.x + box.width * 0.5, box.y + box.height * 0.5};
            if (i == 0) {
                elegant::drawModeIcon(p, 0, ic, iconInk, px(16.0));
            } else if (i == 1) {
                elegant::drawModeIcon(p, 2, ic, iconInk, px(16.0));
            } else {
                Path lens;
                const double s = px(15.0) / 24.0;
                lens.addEllipse({4.5 * s, 4.5 * s, 12 * s, 12 * s});
                lens.moveTo(15.2 * s, 15.2 * s);
                lens.lineTo(20.0 * s, 20.0 * s);
                lens.translate(ic.x - 12 * s, ic.y - 12 * s);
                p.strokePath(lens, iconInk, 1.5, LineCap::Round, LineJoin::Round);
            }
        }
        p.drawHorizontalLine(cr.x + px(22.0), cr.y + px(230.0), cr.width - px(44.0),
                             (isDarkTheme ? Color::rgb(0xffffff) : Color::rgb(0x15171a)).withAlpha(0.13));
        const RectF prBtn = welcomePrefsRect();
        p.fillRoundedRect({cr.x + prBtn.x, cr.y + prBtn.y, prBtn.width, prBtn.height},
                          prBtn.height * 0.5,
                          Color::rgb(0x287dff).withAlpha(0.14));
        const RectF ctBtn = welcomeContinueRect();
        const RectF ctAbs{cr.x + ctBtn.x, cr.y + ctBtn.y, ctBtn.width, ctBtn.height};
        p.fillRoundedRect(ctAbs, ctAbs.height * 0.5, Color::rgb(0x287dff));
        elegant::paintCapsuleRim(p, ctAbs, ctAbs.height * 0.5, true);
    } else if (kind == CardKind::Form && form == Form::Params) {
        if (!paramSugRects.empty()) {
            const Color sugFill = isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.10) : Color::rgb(0x000000).withAlpha(0.06);
            for (const RectF& sr : paramSugRects) {
                p.fillRoundedRect({cr.x + sr.x, cr.y + sr.y, sr.width, sr.height}, px(8.0), sugFill);
            }
        }
    } else if (kind == CardKind::Menu) {
        for (int i = 0; i < 4; ++i) {
            const double rowY = cr.y + m.menuPadY + i * m.menuRowH;
            if (hoveredMenu == i) {
                const Color fill = hasKeyboardSelection ? selectionHighlightColor(isDarkTheme)
                                                        : hoverHighlightColor(isDarkTheme);
                p.fillRoundedRect({cr.x + px(10.0), rowY + px(2.0), cr.width - px(20.0), m.menuRowH - px(4.0)},
                                  px(10.0), fill);
            }
            elegant::drawModeIcon(p, i, {cr.x + px(30.0), rowY + m.menuRowH * 0.5},
                                      isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.84) : Color::rgb(0x15171a).withAlpha(0.80),
                                      px(18.0));
        }
    } else if (kind == CardKind::List && !results.empty()) {
        // Contextual left-aligned source filter chips background pills (V3 41 s).
        const bool hasFilters = filtered();
        if (hasFilters) {
            const auto rects = filterChipRects(cr.width);
            for (size_t i = 0; i < rects.size(); ++i) {
                const bool active = facets[i]["key"].toString() == facet || (facet.empty() && i == 0);
                if (active) {
                    const RectF r{cr.x + rects[i].x, cr.y + rects[i].y, rects[i].width, rects[i].height};
                    p.fillRoundedRect(r, r.height * 0.5, chipFillColor(true, isDarkTheme));
                    p.strokeRoundedRect(r, r.height * 0.5,
                                        Color::rgb(0xffffff).withAlpha(isDarkTheme ? 0.14 : 0.10), 1);
                }
            }
        }

        const bool isClipboard = (mode == 4);
        const double rowH = currentListRowH();
        const double maxOff = maxScrollOffset();
        const bool hasScrollbar = maxOff > 0.5;
        const double rightMargin = isClipboard ? px(46.0) : (hasScrollbar ? px(14.0) : px(12.0));
        const double viewTop = hasFilters ? m.filterBarH : 0.0;

        p.save();
        p.clipRoundedRect({cr.x, cr.y + viewTop, cr.width, std::max(0.0, cr.height - viewTop - m.listPadY)}, 0.0);
        for (size_t i = 0; i < listSlots.size(); ++i) {
            const auto& slot = listSlots[i];
            const double rowY = cr.y + slot.y - scrollY;
            if (rowY + rowH < cr.y + viewTop - 2.0)
                continue;
            if ((slot.hasSectionHeader ? rowY - m.listSectionH : rowY) > cr.bottom() + 2.0)
                break;
            const auto& r = results[slot.resultIndex];
            if (slot.hasSectionHeader && i > 0) {
                p.drawHorizontalLine(cr.x + px(16.0), rowY - m.listSectionH - 1.0,
                                     cr.width - px(32.0),
                                     isDarkTheme ? Color::rgb(0xffffff).withAlpha(0.11)
                                                 : Color::rgb(0x15171a).withAlpha(0.10));
            }
            if (hasKeyboardSelection && slot.resultIndex == selected) {
                p.fillRoundedRect({cr.x + px(8.0), rowY + px(2.0), cr.width - px(16.0), rowH - px(4.0)},
                                  px(11.0), selectionHighlightColor(isDarkTheme));
            } else if (hoverRow == slot.resultIndex) {
                p.fillRoundedRect({cr.x + px(8.0), rowY + px(2.0), cr.width - px(16.0), rowH - px(4.0)},
                                  px(11.0), hoverHighlightColor(isDarkTheme));
            }
            if (isClipboard) {
                drawCopyButton(p, {cr.right() - m.copyBtnRightInset, rowY + rowH * 0.5},
                               m.copyBtnDiameter, isDarkTheme);
            } else if (r["action"].toBool()) {
                const std::string alias = r["alias"].toString();
                const std::string badgeLabel = alias.empty() ? std::string(tr("Quick key")) : alias;
                const double badgeW = badgeWidth(alias);
                const RectF br{cr.right() - rightMargin - badgeW,
                               rowY + (rowH - m.badgeH) * 0.5,
                               badgeW, m.badgeH};
                p.fillRoundedRect(br, m.badgeH * 0.5,
                                  isDarkTheme ? Color::rgb(0xffffff).withAlpha(alias.empty() ? 0.16 : 0.24)
                                              : Color::rgb(0x15171a).withAlpha(alias.empty() ? 0.10 : 0.16));
            }
        }
        p.restore();
        drawScrollbar(p, m, cr, px(14.0), px(14.0), scrollY, currentListMaxH(), listContentH, isDarkTheme);
    } else if (kind == CardKind::Grid) {
        const double fullGridW = m.gridW;
        const double offsetX = (cr.width - fullGridW) * 0.5;
        const int cols = elegant::Metrics::gridCols;
        const double cellW = m.gridCellW;
        const double topY = gridCategories.empty() ? px(18) : m.gridTopOffset;
        const double viewH = std::max(0.0, cr.height - topY);

        p.save();
        p.clipRoundedRect({cr.x, cr.y + topY, cr.width, viewH}, 0.0);
        // Subtle horizontal divider below row 1 of the grid (~126 px from card top at H=64, V2).
        if (groupedGrid() && catalog.hasSuggestions()) {
            const double divY = cr.y + topY + m.gridCellH + 1.0 - scrollY;
            if (divY >= cr.y + topY - 1.0 && divY <= cr.bottom() + 1.0) {
                p.drawHorizontalLine(cr.x + m.gridPadX, divY,
                                     cr.width - m.gridPadX * 2.0,
                                     (isDarkTheme ? Color::rgb(0xffffff) : Color::rgb(0x15171a))
                                         .withAlpha(isDarkTheme ? 0.11 : 0.10));
            }
        }
        auto drawCellHighlight = [&](int absSlot, Color fill) {
            if (absSlot < 0)
                return;
            const double sx = cr.x + offsetX + m.gridPadX + (absSlot % cols) * cellW;
            const double sy = cr.y + topY + (absSlot / cols) * m.gridCellH - scrollY;
            if (sy + m.gridCellH < cr.y + topY - 2.0 || sy > cr.bottom() + 2.0)
                return;
            p.fillRoundedRect({sx + px(4.0), sy, cellW - px(8.0), m.gridCellH - px(4.0)},
                              px(12.0), fill);
        };
        if (hasKeyboardSelection && selected >= 0 && !results.empty()) {
            const int absSlot = groupedGrid() ? catalog.cursorSlot() : selected;
            drawCellHighlight(absSlot, selectionHighlightColor(isDarkTheme));
        } else if (hoverRow >= 0 && !results.empty()) {
            const int totalCells = groupedGrid() ? catalog.cellCount() : static_cast<int>(results.size());
            for (int absSlot = 0; absSlot < totalCells; ++absSlot) {
                const int idx = groupedGrid() ? catalog.at(absSlot) : absSlot;
                if (idx == hoverRow) {
                    drawCellHighlight(absSlot, hoverHighlightColor(isDarkTheme));
                    break;
                }
            }
        }
        p.restore();

        const int totalRows = groupedGrid() ? catalog.lines() : (static_cast<int>(results.size()) + cols - 1) / cols;
        const double totalH = totalRows * m.gridCellH + px(12.0);
        drawScrollbar(p, m, cr, px(44.0), px(18.0), scrollY, std::max(0.0, m.gridH - topY), totalH, isDarkTheme);
    }

    p.restore();
}

Image ElegantPanel::grabComposite(uint64_t frameTimeNs)
{
    const auto pillFrame = host.grab(frameTimeNs);
    const auto pr = pillRect();
    const bool cardShown = cardWin && cardRoot && cardRoot->isVisible()
        && cardRoot->geometry().width > 0.5 && cardRoot->geometry().height > 0.5;
    const auto cr = cardShown ? elegant::alignRectToPixels(cardRoot->geometry()) : RectF{};
    const double scale = host.scale();
    const int left = std::max(0L, std::lround(scale * (cardShown ? std::min(pr.x, cr.x) : pr.x)));
    const int right = std::lround(scale * (cardShown ? std::max(pr.right(), cr.right()) : pr.right()));
    const int width = std::max(1, right - left);
    const int height = std::max(1, static_cast<int>(std::lround(scale * (cardShown ? cardWinTop + cr.bottom() : pr.bottom()))));
    Image out(width, height);
    const int pillRows = std::min(height, static_cast<int>(std::lround(scale * cardWinTop)));
    for (int y = 0; y < std::min(pillRows, pillFrame.height()); ++y)
        std::copy_n(pillFrame.bits() + y * pillFrame.width() + left,
                    std::min(width, pillFrame.width() - left),
                    out.bits() + y * width);
    if (cardShown) {
        const auto cardFrame = cardWin->grab(frameTimeNs);
        const int cardY0 = std::lround(scale * cardWinTop);
        for (int y = 0; y < cardFrame.height() && cardY0 + y < height; ++y) {
            const int dstY = cardY0 + y;
            std::copy_n(cardFrame.bits() + y * cardFrame.width() + left,
                        std::min(width, cardFrame.width() - left),
                        out.bits() + dstY * width);
        }
    }
    return out;
}
