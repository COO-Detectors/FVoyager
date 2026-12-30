// The canvas and tiles that come as a quick sample first (images read in
// parts): the exact tile takes the sample's place. Offscreen.

#include "testing.h"

#include "fv/core/TileSource.h"
#include "fv/ui/CanvasView.h"

#include <QApplication>
#include <QImage>
#include <QPainter>

#include <memory>
#include <utility>
#include <vector>

using namespace fv;

namespace {

/// One 64 x 64 tile: nothing, then a dark sample, then the bright tile,
/// one step per request that names it.
class SampledSource final : public TileSource {
public:
    std::size_t levelCount() const override { return 1; }
    std::size_t width(std::size_t) const override { return 64; }
    std::size_t height(std::size_t) const override { return 64; }
    bool settled(const TileIndex&) const override { return step_ == 2; }
    PlaneView readyTile(const TileIndex&, std::shared_ptr<const void>& keep) const override {
        keep.reset();
        if (step_ == 0) return {};
        PlaneView v;
        v.data = (step_ == 1 ? dark_ : bright_).data();
        v.type = dip::DT_SFLOAT;
        v.width = v.height = 64;
        v.strideX = 1;
        v.strideY = 64;
        return v;
    }
    void request(std::vector<TileIndex> tiles, std::function<void()> onReady) const override {
        if (tiles.empty() || step_ == 2) return;
        ++step_;
        onReady();
    }
    int step() const { return step_; }

private:
    mutable int step_ = 0;
    std::vector<float> dark_ = std::vector<float>(64 * 64, 0.0f), bright_ = std::vector<float>(64 * 64, 1.0f);
};

void testSampleReplaced() {
    ui::CanvasView canvas;
    const auto source = std::make_shared<const SampledSource>();
    ui::CanvasLayer layer;
    layer.source = source;
    layer.settings.levels = Levels{0.0, 1.0};
    canvas.setLayers({layer}, true);
    QImage image(64, 64, QImage::Format_ARGB32);
    image.fill(Qt::red);
    QPainter painter(&image);
    ui::CanvasView::ExportOptions options;
    options.area = QRectF(-0.5, -0.5, 64, 64);
    FV_CHECK(canvas.renderExport(painter, QRectF(0, 0, 64, 64), options, [](int, int) { return true; }));
    painter.end();
    FV_CHECK(source->step() == 2);
    FV_CHECK(qGray(image.pixel(32, 32)) > 200);   // not the sample
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    fv::test::run("a sample gives way to the exact tile", testSampleReplaced);
    return fv::test::report();
}
