#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ui/bitmap.h>
#include <ui/painter.h>
#include <ui/raster_image.h>
#include <ui/view.h>

namespace elegant {

// Rasterize the soft copy at reduced resolution once per transition.
// Bilinear reconstruction softens the edges. Only the mix changes
// on subsequent frames. The sharp tree remains live for input and IME.
class SoftLayer final : public cutefish::ui::View {
public:
    void capture(cutefish::ui::View& source, double radius) {
        using namespace cutefish::ui;
        source.setOpacity(1);
        auto bitmap = source.grab(1.0 / radius);
        if (bitmap.isNull()) {
            image = {};
            return;
        }
        const auto reduced = bitmap.converted(Bitmap::Format::Argb32Premultiplied);
        std::vector<uint32_t> pixels(reduced.width() * reduced.height());
        for (int y = 0; y < reduced.height(); ++y)
            std::memcpy(pixels.data() + y * reduced.width(), reduced.constScanLine(y), reduced.width() * 4);
        image = RasterImage(reduced.width(), reduced.height(), std::move(pixels), true);
        requestPaint();
    }

    void invalidate() {
        image = {};
    }

    void mix(cutefish::ui::View& source, double fraction) {
        fraction = std::clamp(fraction, 0.0, 1.0);
        if (fraction > 0 && image.isNull())
            capture(source, 3.7);
        setVisible(fraction > 0 && !image.isNull());
        setOpacity(fraction);
        source.setOpacity(isVisible() ? 1 - fraction : 1);
        if (!isVisible())
            image = {};
    }

    void paint(cutefish::ui::Painter& p) override {
        if (!image.isNull())
            p.drawImage(image.skImage(), localRect());
    }
private:
    cutefish::ui::RasterImage image;
};
}
