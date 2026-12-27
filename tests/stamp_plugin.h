#pragma once
// A plugin that only counts how often a copy of it was loaded
// (test_plugin_stamp.cpp).

#include "fv/ui/plugin/Plugin.h"

#include <QObject>

class StampPlugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "stamp_plugin.json")
    Q_INTERFACES(fv::ui::Plugin)
public:
    void initialize(fv::ui::PluginHost& host) override;
};
