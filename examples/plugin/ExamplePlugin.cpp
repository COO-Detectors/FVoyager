#include "ExamplePlugin.h"

#include <fv/core/Analysis.h>
#include <fv/core/Error.h>
#include <fv/core/Table.h>
#include <fv/ui/plugin/PluginHost.h>

#include <QDockWidget>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>

#include <cstdint>
#include <memory>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

namespace {

double mean(const std::vector<double>& values) {
    return std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
}

std::shared_ptr<fv::MemoryTable> layerTable(const fv::Frame& frame) {
    std::vector<std::string> names;
    std::vector<std::int64_t> widths, heights;
    for (const fv::Layer& layer : frame.layers()) {
        names.push_back(layer.name);
        widths.push_back(static_cast<std::int64_t>(layer.width()));
        heights.push_back(static_cast<std::int64_t>(layer.height()));
    }
    auto table = std::make_shared<fv::MemoryTable>("Layers of the image");
    table->addColumn("name", std::move(names));
    table->addColumn("width", std::move(widths), "px");
    table->addColumn("height", std::move(heights), "px");
    return table;
}

} // namespace

void ExamplePlugin::initialize(fv::ui::PluginHost& host) {
    // A panel, listed in View > Panels. The viewer owns it.
    auto* label = new QLabel(tr("No image"));
    label->setAlignment(Qt::AlignCenter);
    QDockWidget* dock = host.addDock(label, tr("Example"), "exampleDock");

    // Kept up to date while it can be seen.
    const auto update = [&host, label, dock] {
        if (!dock->isVisible()) return;
        const std::vector<double> values = fv::frameValues(host.frame(), host.plane());
        label->setText(values.empty() ? tr("No image")
                                      : tr("%1 pixels, mean %2").arg(values.size()).arg(mean(values)));
    };
    connect(&host, &fv::ui::PluginHost::dataChanged, label, update);
    connect(dock, &QDockWidget::visibilityChanged, label, update);

    // A table, in the Table panel and for Python: viewer.table(source="example:layers").
    const auto offer = [&host] { host.addTable("example:layers", tr("Example"), layerTable(host.frame())); };
    connect(&host, &fv::ui::PluginHost::dataChanged, this, offer);
    offer();

    // Python: viewer.call_plugin("example", "mean")
    host.addRemoteMethod("example", "mean", [&host](const QJsonObject&) {
        const std::vector<double> values = fv::frameValues(host.frame(), host.plane());
        if (values.empty()) throw fv::InvalidInput("no image is shown");
        fv::remote::PluginResult result;
        result.json = QJsonDocument(QJsonObject{{"mean", mean(values)}}).toJson(QJsonDocument::Compact).toStdString();
        return result;
    });
}
