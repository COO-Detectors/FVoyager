#pragma once
// A small plugin with a panel that follows the image, a table of the image's
// layers, and a method for Python: viewer.call_plugin("example", "mean").

#include <fv/ui/plugin/Plugin.h>

#include <QObject>

class ExamplePlugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "example.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;
};
