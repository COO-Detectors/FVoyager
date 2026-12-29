#include "fv/ui/PixelValuesItem.h"

#include "fv/core/ImagePlane.h"
#include "fv/core/TileSource.h"
#include "fv/ui/ImageLayerItem.h"

#include <QFont>
#include <QFontMetricsF>
#include <QLineF>
#include <QPainter>
#include <QPen>
#include <QTransform>
#include <qwt_plot.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <utility>

namespace fv::ui {

namespace {

// Significant digits, and sizes of the text in pixels: the most that fit.
constexpr int kMaxDigits = 7, kGoodDigits = 5, kMinDigits = 3;
constexpr int kMaxText = 13, kMinText = 8;
constexpr double kMargin = 3.0;   // between a number and its pixel's edge

struct Cell {
    QPointF centre;               // on screen
    std::optional<double> value;
    bool dark = false;            // the pixel's colour: light ink on it
};

struct Fit {
    int textSize = 0;
    int digits = 0;
};

/// The text size and digits with which every number fits in `room`: small
/// text before few digits. Nothing if none does.
std::optional<Fit> fitText(const std::vector<Cell>& cells, QSizeF room, QFont font) {
    std::map<int, qsizetype> longest;   // by digits
    const auto characters = [&](int digits) {
        const auto [it, added] = longest.try_emplace(digits, 0);
        if (added)
            for (const Cell& c : cells) it->second = std::max(it->second, pixelValueText(c.value, digits).size());
        return static_cast<double>(it->second);
    };
    for (const int fewest : {kGoodDigits, kMinDigits})
        for (int size = kMaxText; size >= kMinText; --size) {
            font.setPixelSize(size);
            const QFontMetricsF metrics(font);
            if (metrics.height() > room.height()) continue;
            const double digit = metrics.horizontalAdvance(QLatin1Char('0'));
            for (int digits = kMaxDigits; digits >= fewest; --digits)
                if (characters(digits) * digit <= room.width() - 2 * kMargin) return Fit{size, digits};
        }
    return std::nullopt;
}

bool isDark(QRgb colour) {
    return 0.299 * qRed(colour) + 0.587 * qGreen(colour) + 0.114 * qBlue(colour) < 128.0;
}

} // namespace

QString pixelValueText(std::optional<double> value, int digits) {
    if (!value || !std::isfinite(*value)) return QStringLiteral("–");
    const double v = *value, size = std::abs(v);
    if (v == 0.0) return QStringLiteral("0");
    if (v == std::trunc(v) && size < 1e15) return QString::number(v, 'f', 0);
    if (size >= 1e7 || size < 1e-3) {
        const QString text = QString::number(v, 'e', digits - 1);   // "1.23e-05"
        const qsizetype e = text.indexOf(QLatin1Char('e'));
        return text.left(e + 1) + QString::number(text.mid(e + 1).toInt());
    }
    return QString::number(v, 'f', std::max(0, digits - 1 - static_cast<int>(std::floor(std::log10(size)))));
}

PixelValuesItem::PixelValuesItem(const std::vector<ImageLayerItem*>& layers) : layers_(layers) {
    setZ(5.0);   // over the layers, under regions (10) and tools (20)
}

void PixelValuesItem::draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
                           const QRectF& canvasRect) const {
    if (xMap.s1() == xMap.s2() || yMap.s1() == yMap.s2()) return;
    const QTransform frameToScreen = ImageLayerItem::frameToScreen(xMap, yMap);
    const bool darkBackground = !plot() || isDark(plot()->canvasBackground().color().rgb());

    // The layers drawn, and the way back from the screen to each.
    struct Shown {
        const ImageLayerItem* item;
        QTransform toScreen, fromScreen;
        QRectF clip;
    };
    std::vector<Shown> shown;
    for (const ImageLayerItem* item : layers_) {
        if (!item->isVisible() || !item->hasImage()) continue;
        const QTransform toScreen = item->toFrame_ * frameToScreen;
        bool invertible = false;
        const QTransform fromScreen = toScreen.inverted(&invertible);
        if (invertible) shown.push_back({item, toScreen, fromScreen, item->clipRect()});
    }

    for (std::size_t n = 0; n < shown.size(); ++n) {
        const auto& [item, toScreen, fromScreen, clip] = shown[n];
        const auto covered = [&](QPointF p) {   // by a layer drawn later
            return std::any_of(shown.begin() + static_cast<std::ptrdiff_t>(n) + 1, shown.end(),
                               [&](const Shown& s) { return s.clip.contains(s.fromScreen.map(p)); });
        };
        // A pixel's upright room for text on screen: all of it if the layer
        // is turned by right angles, else a square that fits at any angle.
        const QPointF right(toScreen.m11(), toScreen.m12()), up(toScreen.m21(), toScreen.m22());
        const double a = std::hypot(right.x(), right.y()), b = std::hypot(up.x(), up.y());
        if (std::min(a, b) < kMinCell) continue;
        QSizeF room(std::min(a, b) / std::sqrt(2.0), std::min(a, b) / std::sqrt(2.0));
        const double none = 1e-6 * std::min(a, b);
        if (std::abs(right.y()) < none && std::abs(up.x()) < none) room = {a, b};
        else if (std::abs(right.x()) < none && std::abs(up.y()) < none) room = {b, a};

        const QRectF visible = fromScreen.mapRect(canvasRect).intersected(clip);
        if (visible.isEmpty()) continue;
        const fv::TileSource& source = *item->source_;
        const auto range = [](double low, double high, int origin, std::size_t size) {
            const auto last = static_cast<double>(size);
            return std::pair{static_cast<std::size_t>(std::clamp(std::floor(low - origin + 0.5), 0.0, last)),
                             static_cast<std::size_t>(std::clamp(std::ceil(high - origin + 0.5), 0.0, last))};
        };
        const auto [x0, x1] = range(visible.left(), visible.right(), item->origin_.x(), source.width(0));
        const auto [y0, y1] = range(visible.top(), visible.bottom(), item->origin_.y(), source.height(0));

        constexpr std::size_t T = fv::TileSource::kTileSize;
        std::vector<Cell> cells;
        QList<QLineF> onDark, onLight;
        for (std::size_t ty = y0 / T; ty * T < y1; ++ty)
            for (std::size_t tx = x0 / T; tx * T < x1; ++tx) {
                const fv::TileIndex index{0, tx, ty};
                std::shared_ptr<const void> keep;
                const fv::PlaneView tile = source.readyTile(index, keep);
                const std::optional<QImage> colours = item->tileImage(index);
                if (!tile.valid() || !colours) continue;   // drawn again when it arrives
                for (std::size_t y = std::max(y0, ty * T); y < std::min(y1, (ty + 1) * T); ++y)
                    for (std::size_t x = std::max(x0, tx * T); x < std::min(x1, (tx + 1) * T); ++x) {
                        const QPointF at(item->origin_.x() + static_cast<double>(x),
                                         item->origin_.y() + static_cast<double>(y));
                        const QPointF centre = toScreen.map(at);
                        if (!clip.contains(at) || covered(centre)) continue;
                        const QRgb colour = colours->pixel(static_cast<int>(x - tx * T), static_cast<int>(y - ty * T));
                        const bool dark = qAlpha(colour) < 128 ? darkBackground : isDark(colour);
                        cells.push_back({centre, fv::sampleAt(tile, x - tx * T, y - ty * T), dark});
                        // Its left and lower edge: the others are its neighbours'.
                        const QPointF corner = toScreen.map(at - QPointF(0.5, 0.5));
                        (dark ? onDark : onLight) << QLineF(corner, corner + right) << QLineF(corner, corner + up);
                    }
            }

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, false);
        painter->setPen(QPen(QColor(255, 255, 255, 70), 0));
        painter->drawLines(onDark);
        painter->setPen(QPen(QColor(0, 0, 0, 70), 0));
        painter->drawLines(onLight);
        QFont font = painter->font();
        if (const auto fit = fitText(cells, room, font)) {
            font.setPixelSize(fit->textSize);
            painter->setFont(font);
            for (const bool dark : {true, false}) {
                painter->setPen(dark ? Qt::white : Qt::black);
                for (const Cell& c : cells)
                    if (c.dark == dark)
                        painter->drawText(QRectF(c.centre - QPointF(room.width(), room.height()) / 2.0, room),
                                          Qt::AlignCenter | Qt::TextDontClip, pixelValueText(c.value, fit->digits));
            }
        }
        painter->restore();
    }
}

} // namespace fv::ui
