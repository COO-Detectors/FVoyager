#pragma once
// Split Image plugin: splits an image that holds several outputs of a
// detector side by side (CCD amplifiers, the channels of a CMOS or infrared
// detector) into one layer per output, by an even grid, so that what works
// per layer works per output. Every layer's own pixels start with the first
// one read; the layers are placed where the outputs were, or unflipped in
// readout order. All images of a mosaic are split alike.
// The splitting itself is shared with the Archon plugin (fv/core/ImageSplit.h,
// ImageSplitter.h). The result is the target "split".
// Python: viewer.split_image(...).

#include "fv/core/ImageSplit.h"
#include "fv/ui/plugin/ImageSplitter.h"
#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginSettings.h"

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QWidget>

#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace fv::ui {
class PluginHost;
}

namespace fv::plugins::split {

inline const QString kOwner = QStringLiteral("split");

struct Options {
    fv::SplitGrid grid{2, 1};
    bool readoutOrder = false;   ///< shown unflipped, in the same places

    QJsonObject toJson() const;
    /// Changes what `o` gives; throws fv::InvalidInput for a bad value.
    void apply(const QJsonObject& o);
};

class Panel : public QWidget {
    Q_OBJECT

public:
    /// `settings` and `memory`: the plugin's (PluginHost::settings, memory).
    Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings settings, fv::ui::PluginMemory memory,
          QWidget* parent = nullptr);

    /// Splits the image shown (or the one split last, while the result is
    /// shown) into the target; throws std::runtime_error saying why not.
    void split(bool resetView = true);

    /// Splits with options given as JSON (remote API); throws RemoteError.
    /// Nothing changes on failure.
    void splitWith(const QJsonObject& params);
    QJsonObject stateJson() const;
    /// The panel can be seen: outline where an image would be split.
    void setOnScreen(bool on) { splitter_.setPreview(on); }

private:
    void splitClicked();
    void optionsChanged();
    void splitAgain(const QJsonObject& last);
    void updateControls();
    void updateInfo();
    void save() const;
    /// The outputs in a layer; empty if the grid does not divide it.
    std::vector<fv::SplitOutput> outputs(const fv::Layer& layer) const;

    fv::ui::PluginHost& host_;
    fv::ui::PluginSettings store_;   // preferences, QSettings plugins/<id>/
    fv::ui::ImageSplitter splitter_;
    Options options_;
    bool regions_ = false;
    bool splitAgain_ = true;
    QString status_;   ///< the last split's outcome

    QSpinBox* columns_ = nullptr;
    QSpinBox* rows_ = nullptr;
    QComboBox* xOrder_ = nullptr;
    QComboBox* yOrder_ = nullptr;
    QComboBox* fastAxis_ = nullptr;
    QLineEdit* names_ = nullptr;
    QCheckBox* readoutOrderBox_ = nullptr;
    QCheckBox* regionsBox_ = nullptr;
    QCheckBox* splitAgainBox_ = nullptr;
    QPushButton* splitButton_ = nullptr;
    QLabel* info_ = nullptr;
    QLabel* statusLabel_ = nullptr;
};

class Plugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "split.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;

private:
    Panel* panel_ = nullptr;
};

} // namespace fv::plugins::split
