#pragma once
// A small file format: binary portable graymaps (.pgm, "P5"), 8 or 16 bits.

#include <fv/core/io/FormatPlugin.h>

#include <QObject>

class PgmFormat : public QObject, public fv::io::FormatPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_FORMAT_PLUGIN_IID FILE "pgm.json")
    Q_INTERFACES(fv::io::FormatPlugin)

public:
    fv::io::Match match(const fv::io::Probe& probe) const override;
    std::unique_ptr<fv::io::DataSource> open(const std::string& path) const override;
};
