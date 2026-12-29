#include "ExamplePlugin.h"

#include <fv/core/Analysis.h>
#include <fv/core/Error.h>
#include <fv/ui/plugin/PluginHost.h>

#include <QDockWidget>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>

#include <numeric>
#include <vector>

namespace {

double mean(const std::vector<double>& values) {
    return std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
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

    // Python: viewer.call_plugin("example", "mean")
    host.addRemoteMethod("example", "mean", [&host](const QJsonObject&) {
        const std::vector<double> values = fv::frameValues(host.frame(), host.plane());
        if (values.empty()) throw fv::InvalidInput("no image is shown");
        fv::remote::PluginResult result;
        result.json = QJsonDocument(QJsonObject{{"mean", mean(values)}}).toJson(QJsonDocument::Compact).toStdString();
        return result;
    });
}
