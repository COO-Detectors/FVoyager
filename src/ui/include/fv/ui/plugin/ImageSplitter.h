#pragma once
// What plugins that split an image into its outputs share (docs/DESIGN.md
// §12): what to split, showing the result as a target, outlining the
// outputs, and splitting a file's image again when it is next opened.

#include "fv/core/Frame.h"
#include "fv/core/ImageSplit.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/export.h"
#include "fv/ui/plugin/PluginSettings.h"

#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>

#include <cstddef>
#include <functional>
#include <vector>

namespace fv::ui {

class PluginHost;

class FV_UI_EXPORT ImageSplitter : public QObject {
    Q_OBJECT

public:
    struct Source {
        std::vector<fv::Layer> layers;   ///< each with its document
        std::size_t plane = 0;
        QString name;
    };
    /// The outputs in an image shown, for outlining them; empty: none fit.
    using Outputs = std::function<std::vector<fv::SplitOutput>(const fv::Layer&)>;

    /// `id` is the plugin's, and the name of the target it makes.
    ImageSplitter(PluginHost& host, PluginMemory memory, QString id, QObject* parent = nullptr);

    /// The image shown; while the result is shown, the one split last.
    /// Throws fv::Failure if its pixels are not here to be split.
    Source source() const;
    /// Shows `layers`, made from `source`, as the target, and remembers
    /// `options` with the file's entry. Throws remote::RemoteError.
    void show(Source source, std::vector<remote::LayerData> layers, const QJsonObject& options, bool resetView);
    /// The last result is still open, so new options can be applied to it.
    bool splitIsOpen() const;

    /// Outlines every output: each layer of the result, or where they are in
    /// another image shown. `blockKey` is the header keyword that holds each
    /// layer's block, for its description.
    void setOutlines(bool on);
    /// Also outlines them while this is on, in an image that is not split yet.
    void setPreview(bool on);
    void setOutputs(Outputs outputs, std::string blockKey);
    void updateOutlines();
    /// Emit again() for images that were split before.
    void setSplitAgain(bool on) { splitAgain_ = on; }

signals:
    /// An image split before is shown for the first time since its file was
    /// opened: split it with these options.
    void again(const QJsonObject& options);

private:
    void recall();

    PluginHost& host_;
    PluginMemory memory_;   ///< per file: {"splits": {"<entry>": options}}
    QString id_;
    bool splitAgain_ = true;
    QSet<QString> recalled_;   ///< entries of the open file already looked at
    Source source_;            ///< split last
    bool outlines_ = false;
    bool preview_ = false;
    Outputs outputs_;
    std::string blockKey_;
    std::vector<fv::Region> sent_;   ///< to skip repeats
};

} // namespace fv::ui
