#pragma once
// The pixels' values written on the image when it is zoomed in far enough,
// and thin lines between the pixels (View ▸ Pixel Values; docs/DESIGN.md
// §12, "Pixel values on the image").

#include "fv/ui/export.h"

#include <QString>
#include <qwt_plot_item.h>

#include <optional>
#include <vector>

namespace fv::ui {

class ImageLayerItem;

/// A pixel's value as written on it: whole numbers in full, others with
/// `digits` significant digits but never fewer than their whole part has (so
/// 12345.6 with 3 digits is "12346", not "12300"), and with an exponent when
/// very large or small. "–" for none (blank, NaN or infinite).
FV_UI_EXPORT QString pixelValueText(std::optional<double> value, int digits);

/// Draws over the canvas's layers, under regions and tools. Lines appear
/// once pixels are kMinCell wide on screen, numbers once every one in view
/// fits its pixel: cut ones could be misread.
class FV_UI_EXPORT PixelValuesItem : public QwtPlotItem {
public:
    static constexpr double kMinCell = 20.0;   ///< logical pixels

    /// `layers`: the canvas's, in drawing order; kept by reference.
    explicit PixelValuesItem(const std::vector<ImageLayerItem*>& layers);

    void draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
              const QRectF& canvasRect) const override;

private:
    const std::vector<ImageLayerItem*>& layers_;
};

} // namespace fv::ui
