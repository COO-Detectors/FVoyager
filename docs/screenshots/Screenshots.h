#pragma once
// Lets a script work the window as a user would and take pictures of it, for
// the manual (docs/screenshots/make.py). Not part of FVoyager's packages.

#include "fv/ui/plugin/Plugin.h"

#include <QObject>

class ScreenshotsPlugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "screenshots.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;
};
