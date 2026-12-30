#include "glass.h"

#include "identity.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/stat.h>

using cutefish::ui::GlassMaterial;
using cutefish::ui::Path;
using cutefish::ui::PointF;
using cutefish::ui::RectF;
using Json = cutefish::base::json::Value;

namespace elegant {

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

} // namespace elegant
