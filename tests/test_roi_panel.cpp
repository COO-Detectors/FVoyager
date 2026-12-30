// The ROIs panel: what its cells say of an ROI's statistics. Offscreen.

#include "testing.h"

#include "fv/core/Roi.h"
#include "fv/ui/RoiPanel.h"

#include <QApplication>
#include <QTableWidget>

using namespace fv;

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    fv::test::run("cells by their headings", [] {
        ui::RoiPanel panel;
        const auto* table = panel.findChild<QTableWidget*>();
        const auto cell = [&](int row, const QString& heading) {
            for (int c = 0; c < table->columnCount(); ++c)
                if (table->horizontalHeaderItem(c)->text() == heading) return table->item(row, c)->text();
            return QStringLiteral("no such column");
        };
        RoiStats s;
        s.pixels = 12;
        s.count = 10;
        s.sum = 45;
        s.max = 9.25;
        // Widths 5 and 3 at 90 degrees.
        s.moments = {100, 2, 7, 450, 12.345, 6.7, 9, 25, 0};
        panel.setRois({Region::pixelRect("a", 1, 4, 2, 4), Region::pixelRect("b", 0, 1, 0, 1)}, {s, RoiStats{}});
        FV_CHECK(cell(0, "ROI") == "a" && cell(0, "N") == "10 / 12");
        FV_CHECK(cell(0, "Sum") == "45" && cell(0, "Max") == "9.25");
        FV_CHECK(cell(0, "Centroid") == "12.35, 6.70" || cell(0, "Centroid") == "12.34, 6.70");
        FV_CHECK(cell(0, "σ a × b") == "5.00 × 3.00");
        FV_CHECK(cell(0, "Angle") == "90.0°" && cell(0, "Ellipticity") == "0.400");
        for (const char* heading : {"Mean", "Centroid", "σ a × b", "Angle", "Ellipticity"})
            FV_CHECK(cell(1, QString::fromUtf8(heading)) == "—");
    });

    return fv::test::report();
}
