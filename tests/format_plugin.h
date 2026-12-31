#pragma once
// A format plugin for test_format_plugins.cpp: reads files that start with
// "LAB1", by name also .lab files, and folders with a file "lab.txt". Throws
// when it looks at "BAD!".

#include "fv/core/io/FormatPlugin.h"

#include <QObject>

class LabFormat : public QObject, public fv::io::FormatPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_FORMAT_PLUGIN_IID FILE "format_plugin.json")
    Q_INTERFACES(fv::io::FormatPlugin)

public:
    fv::io::Match match(const fv::io::Probe& probe) const override;
    std::unique_ptr<fv::io::DataSource> open(const std::string& path) const override;
};
