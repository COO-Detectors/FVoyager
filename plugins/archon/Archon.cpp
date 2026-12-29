#include "Archon.h"

#include "fv/core/Error.h"
#include "fv/core/Frame.h"
#include "fv/core/Geometry.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Metadata.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <optional>
#include <stdexcept>

namespace fv::plugins::archon {

namespace {

using fv::remote::RemoteError;

const char* frameModeName(FrameMode mode) {
    switch (mode) {
    case FrameMode::Top: return "top";
    case FrameMode::Bottom: return "bottom";
    case FrameMode::Split: return "split";
    }
    return "";
}

/// 16 or 32 for unsigned 16- and 32-bit images (what the Archon GUI
/// writes), else 0.
int archonBits(const dip::DataType& type) {
    if (type == dip::DT_UINT16) return 16;
    if (type == dip::DT_UINT32) return 32;
    return 0;
}

} // namespace

Panel::Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings settings, fv::ui::PluginMemory memory, QWidget* parent)
    : QWidget(parent), host_(host), store_(std::move(settings)), splitter_(host, std::move(memory), kOwner) {
    auto* open = new QPushButton(tr("Open .acf…"));
    open->setToolTip(tr("Read the Archon configuration the frame was taken with"));
    auto* paste = new QPushButton(tr("Paste…"));
    paste->setToolTip(tr("Paste configuration text: a whole .acf, or its [CONFIG] lines"));
    originLabel_ = new QLabel;
    originLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    summary_ = new QLabel;
    summary_->setWordWrap(true);

    table_ = new QTableWidget(0, 5);
    table_->setHorizontalHeaderLabels({tr("Tap"), tr("Reads"), tr("Gain"), tr("Offset"), tr("In the frame")});
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->verticalHeader()->setDefaultSectionSize(table_->fontMetrics().height() + 4);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->setToolTip(tr("The taps in TAPLINE order: which way each line is read, the digital gain and offset the "
                          "Archon applied, and the tap's block in the frame (FITS section)"));

    readoutOrderBox_ = new QCheckBox(tr("Flip taps to readout order"));
    readoutOrderBox_->setToolTip(
        tr("Off: every tap is shown where it is in the frame, so the detectors look as recorded.\n"
           "On: every tap is flipped so the first pixel read is at the lower left of its block\n"
           "(upper left with Archon GUI orientation).\n"
           "Either way each tap's own pixels start with the first pixel read: in CCD Regions,\n"
           "use the readout corner Bottom left for all of them."));
    archonOrientationBox_ = new QCheckBox(tr("Archon GUI orientation"));
    archonOrientationBox_->setToolTip(
        tr("Off: the split result is shown like the frame in ds9 or ginga: FITS row 1, the first line\n"
           "of the Archon's buffer, at the bottom.\n"
           "On: it is turned upside down to look as the Archon GUI shows it: the buffer's first line\n"
           "at the top. Only the view changes: each tap's pixels and header stay the same."));
    hdrBox_ = new QCheckBox(tr("Rescale HDR to 16-bit units (float32)"));
    hdrBox_->setToolTip(tr("SAMPLEMODE = 1: each 32-bit pixel holds a 16-bit value and a 16-bit fraction;\n"
                           "dividing by 65536 gives the value in 16-bit units with its fraction"));
    regionsBox_ = new QCheckBox(tr("Show taps as regions"));
    regionsBox_->setToolTip(tr("Outline every tap: on the split result each layer, on an unsplit frame the\n"
                               "configuration fits each tap's block (Regions dock: \"Show Only\" a tap)"));
    autoSplitBox_ = new QCheckBox(tr("Split again"));
    autoSplitBox_->setToolTip(tr("When a file is opened again, split each frame that was split before, with the\n"
                                 "configuration and options used then (remembered with the file)"));
    splitButton_ = new QPushButton(tr("Split Image"));
    splitButton_->setToolTip(tr("Make the target \"archon\" with one layer per tap from the image shown"));
    info_ = new QLabel;
    info_->setWordWrap(true);
    info_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* top = new QHBoxLayout;
    top->addWidget(open);
    top->addWidget(paste);
    top->addWidget(originLabel_, 1);
    auto* options = new QHBoxLayout;
    options->addWidget(readoutOrderBox_);
    options->addWidget(archonOrientationBox_);
    options->addWidget(hdrBox_);
    options->addWidget(regionsBox_);
    options->addWidget(autoSplitBox_);
    options->addStretch(1);
    options->addWidget(splitButton_);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(top);
    layout->addWidget(summary_);
    layout->addWidget(table_, 1);
    layout->addLayout(options);
    layout->addWidget(info_);

    load();
    updateControls();

    connect(open, &QPushButton::clicked, this, &Panel::chooseFile);
    connect(paste, &QPushButton::clicked, this, &Panel::pasteConfig);
    connect(splitButton_, &QPushButton::clicked, this, &Panel::splitClicked);
    connect(readoutOrderBox_, &QCheckBox::toggled, this, &Panel::optionsChanged);
    connect(archonOrientationBox_, &QCheckBox::toggled, this, &Panel::optionsChanged);
    connect(hdrBox_, &QCheckBox::toggled, this, &Panel::optionsChanged);
    connect(regionsBox_, &QCheckBox::toggled, this, [this](bool on) {
        regions_ = on;
        save();
        splitter_.setOutlines(on);
    });
    connect(autoSplitBox_, &QCheckBox::toggled, this, [this](bool on) {
        autoSplit_ = on;
        splitter_.setSplitAgain(on);
        save();
    });
    connect(&splitter_, &fv::ui::ImageSplitter::again, this, &Panel::splitAgain);
    splitter_.setSplitAgain(autoSplit_);
    splitter_.setOutputs(
        [this](const fv::Layer& layer) -> std::vector<fv::SplitOutput> {
            if (!config_) return {};
            FrameLayout l = frameLayout(*config_);
            const bool fits = layer.width() == static_cast<std::size_t>(l.width) &&
                              layer.height() == static_cast<std::size_t>(l.height);
            return fits ? std::move(l.blocks) : std::vector<fv::SplitOutput>{};
        },
        "TAPBLOCK");
    splitter_.setOutlines(regions_);
}

QJsonObject Panel::splitJson() const {
    return {{"config", configText_},
            {"origin", origin_},
            {"readoutOrder", readoutOrder_},
            {"archonOrientation", archonOrientation_},
            {"hdr", hdr_}};
}

void Panel::splitAgain(const QJsonObject& last) {
    try {
        const QString text = last.value(QStringLiteral("config")).toString();
        if (text != configText_) setConfigText(text, last.value(QStringLiteral("origin")).toString());
        readoutOrder_ = last.value(QStringLiteral("readoutOrder")).toBool(readoutOrder_);
        archonOrientation_ = last.value(QStringLiteral("archonOrientation")).toBool(archonOrientation_);
        hdr_ = last.value(QStringLiteral("hdr")).toBool(hdr_);
        save();
        split();
        status_ = tr("Split again, as when this frame was last shown. ") + status_;
    } catch (const std::exception& e) {
        status_ = tr("Not split again: %1").arg(QString::fromStdString(e.what()));
    }
    updateControls();
}

void Panel::loadFile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw fv::Failure(file.errorString().toStdString());
    setConfigText(QString::fromUtf8(file.readAll()), QFileInfo(path).absoluteFilePath());
}

void Panel::setConfigText(const QString& text, const QString& origin) {
    ArchonConfig config = readConfig(parseAcf(text.toStdString()));   // throws: nothing changes
    configText_ = text;
    origin_ = origin;
    config_ = std::move(config);
    status_.clear();
    save();
    updateControls();
    splitter_.updateOutlines();
}

void Panel::chooseFile() {
    const QString dir = QFileInfo(store_.value(QStringLiteral("lastDir")).toString()).absolutePath();
    const QString path = QFileDialog::getOpenFileName(this, tr("Open Archon Configuration"), dir,
                                                      tr("Archon configurations (*.acf);;All files (*)"));
    if (path.isEmpty()) return;
    store_.setValue(QStringLiteral("lastDir"), path);
    try {
        loadFile(path);
    } catch (const std::exception& e) {
        QMessageBox::warning(this, tr("Archon configuration"),
                             tr("Could not use %1:\n%2").arg(QFileInfo(path).fileName(), QString::fromStdString(e.what())));
    }
}

void Panel::pasteConfig() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Paste Archon Configuration"));
    auto* edit = new QPlainTextEdit(&dialog);
    edit->setPlaceholderText(tr("A whole .acf file, or the [CONFIG] lines with TAPLINES, TAPLINEn, PIXELCOUNT, "
                                "LINECOUNT, FRAMEMODE and SAMPLEMODE"));
    edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(edit);
    layout->addWidget(buttons);
    dialog.resize(600, 400);
    while (dialog.exec() == QDialog::Accepted) {
        try {
            setConfigText(edit->toPlainText(), tr("pasted"));
            return;
        } catch (const std::exception& e) {
            QMessageBox::warning(this, tr("Archon configuration"), QString::fromStdString(e.what()));
        }
    }
}

void Panel::split(bool resetView) {
    if (!config_) throw fv::Failure("no Archon configuration: open an .acf or paste one");

    fv::ui::ImageSplitter::Source source = splitter_.source();
    if (source.layers.size() != 1) throw fv::Failure("show the Archon frame on its own (one image, not a mosaic)");
    const std::shared_ptr<fv::ImageDocument> frame = source.layers.front().document;
    const fv::PlaneView view = fv::planeView(*frame, source.plane);
    const FrameLayout layout = frameLayout(*config_);
    const std::vector<std::string> problems =
        checkFrame(*config_, layout, static_cast<long long>(view.width), static_cast<long long>(view.height), archonBits(view.type));
    if (view.width != static_cast<std::size_t>(layout.width) || view.height != static_cast<std::size_t>(layout.height))
        throw fv::Failure(problems.front() + "; is this the configuration the frame was taken with?");
    const bool hdr = hdr_ && config_->hdr && view.type == dip::DT_UINT32;

    // The Archon GUI's view: the frame upside down, its first line (FITS
    // row 1) at the top, where FITS viewers draw row 1 at the bottom.
    const fv::Affine2D turned = archonOrientation_
                                    ? fv::Affine2D{1.0, 0.0, 0.0, -1.0, 0.0, static_cast<double>(layout.height - 1)}
                                    : fv::Affine2D{};
    std::vector<fv::remote::LayerData> layers;
    for (std::size_t i = 0; i < layout.blocks.size(); ++i) {
        const fv::SplitOutput& block = layout.blocks[i];
        const Tap& tap = config_->taps[i];
        fv::remote::LayerData layer;
        layer.name = block.name;
        layer.image = fv::cutOutput(*frame, block, source.plane, hdr ? std::optional(kHdrScale) : std::nullopt);
        layer.toFrame = turned * fv::outputPlacement(block, readoutOrder_);
        layer.scan = fv::ScanOrder{};   // cutOutput: the first pixel read is (0, 0), lines along x
        fv::Metadata& m = layer.metadata;
        m.append({"ARCHTAP", tap.name, "Archon tap (TAPLINE" + std::to_string(i) + ")"});
        m.append({"TAPINDEX", std::to_string(i), "index in the configuration's tap list"});
        m.append({"TAPGAIN", QString::number(tap.gain, 'g', 10).toStdString(), "digital gain applied by the Archon"});
        m.append({"TAPOFFS", std::to_string(tap.offset), "digital offset added by the Archon"});
        m.append({"TAPBLOCK", block.section(), "the tap's pixels in the frame (FITS section)"});
        m.append({"TAPFLIPX", block.flipX ? "T" : "F", "lines run right to left in the frame"});
        m.append({"TAPFLIPY", block.flipY ? "T" : "F", "the first line is the block's last FITS row"});
        m.append({"ARCHHDR", hdr ? "T" : "F", "HDR words rescaled to 16-bit units"});
        m.append({"ARCHSRC", frame->displayName(), "the frame the tap was split from"});
        layers.push_back(std::move(layer));
    }
    splitter_.show(std::move(source), std::move(layers), splitJson(), resetView);

    sourceName_ = QString::fromStdString(frame->displayName());
    status_ = tr("Split %1 into %2 taps%3%4%5.")
                  .arg(sourceName_, QString::number(layout.blocks.size()),
                       hdr ? tr(", HDR rescaled to 16-bit units") : QString(),
                       readoutOrder_ ? tr(", flipped to readout order") : QString(),
                       archonOrientation_ ? tr(", shown as in the Archon GUI") : QString());
    for (const std::string& p : problems) status_ += tr(" Note: %1.").arg(QString::fromStdString(p));
    if (config_->hdr && hdr_ && !hdr) status_ += tr(" Not rescaled: the frame is not 32-bit unsigned.");
    updateControls();
}

void Panel::splitClicked() {
    try {
        split();
    } catch (const std::exception& e) {
        status_ = tr("Not split: %1").arg(QString::fromStdString(e.what()));
        updateControls();
    }
}

void Panel::optionsChanged() {
    readoutOrder_ = readoutOrderBox_->isChecked();
    archonOrientation_ = archonOrientationBox_->isChecked();
    hdr_ = hdrBox_->isChecked();
    save();
    followOptions();
    updateControls();
}

void Panel::followOptions() {
    if (host_.displayName() != kOwner || !splitter_.splitIsOpen()) return;   // another image is not to be split
    try {
        split(/*resetView=*/false);
    } catch (const std::exception& e) {
        status_ = tr("Not split: %1").arg(QString::fromStdString(e.what()));
    }
}

void Panel::updateControls() {
    {
        const QSignalBlocker b1(readoutOrderBox_), b2(hdrBox_), b3(regionsBox_), b4(archonOrientationBox_);
        readoutOrderBox_->setChecked(readoutOrder_);
        archonOrientationBox_->setChecked(archonOrientation_);
        hdrBox_->setChecked(hdr_);
        regionsBox_->setChecked(regions_);
        const QSignalBlocker b5(autoSplitBox_);
        autoSplitBox_->setChecked(autoSplit_);
    }
    hdrBox_->setEnabled(config_ && config_->hdr);
    splitButton_->setEnabled(config_.has_value());
    originLabel_->setText(config_ ? origin_ : tr("No configuration"));
    originLabel_->setToolTip(origin_);

    table_->setRowCount(0);
    if (!config_) {
        summary_->setText(tr("Open the .acf the frame was taken with, or paste its [CONFIG] section."));
        info_->setText(status_);
        return;
    }
    const FrameLayout layout = frameLayout(*config_);
    summary_->setText(tr("%1 taps of %2 × %3 pixels, %4 mode, %5 → frames of %6 × %7.")
                          .arg(config_->taps.size())
                          .arg(config_->pixelCount)
                          .arg(config_->lineCount)
                          .arg(QString::fromLatin1(frameModeName(config_->frameMode)))
                          .arg(config_->hdr ? tr("HDR (32-bit)") : tr("16-bit"))
                          .arg(layout.width)
                          .arg(layout.height));
    table_->setRowCount(static_cast<int>(layout.blocks.size()));
    for (std::size_t i = 0; i < layout.blocks.size(); ++i) {
        const fv::SplitOutput& b = layout.blocks[i];
        const Tap& tap = config_->taps[i];
        const int row = static_cast<int>(i);
        table_->setItem(row, 0, new QTableWidgetItem(QString::fromStdString(tap.name)));
        table_->setItem(row, 1, new QTableWidgetItem(tap.rightToLeft ? tr("right to left") : tr("left to right")));
        table_->setItem(row, 2, new QTableWidgetItem(QString::number(tap.gain, 'g', 6)));
        table_->setItem(row, 3, new QTableWidgetItem(QString::number(tap.offset)));
        table_->setItem(row, 4, new QTableWidgetItem(QString::fromStdString(b.section()) + (b.flipY ? tr(", from the last row") : QString())));
    }
    table_->resizeColumnsToContents();
    info_->setText(status_);
}

void Panel::save() const {
    const fv::ui::PluginSettings& s = store_;
    s.setValue("config", configText_);
    s.setValue("origin", origin_);
    s.setValue("readoutOrder", readoutOrder_);
    s.setValue("archonOrientation", archonOrientation_);
    s.setValue("hdr", hdr_);
    s.setValue("regions", regions_);
    s.setValue("autoSplit", autoSplit_);
}

void Panel::load() {
    const fv::ui::PluginSettings& s = store_;
    readoutOrder_ = s.value("readoutOrder", false).toBool();
    archonOrientation_ = s.value("archonOrientation", false).toBool();
    hdr_ = s.value("hdr", true).toBool();
    regions_ = s.value("regions", false).toBool();
    autoSplit_ = s.value("autoSplit", true).toBool();
    const QString text = s.value("config").toString();
    if (text.isEmpty()) return;
    try {
        config_ = readConfig(parseAcf(text.toStdString()));
        configText_ = text;
        origin_ = s.value("origin").toString();
    } catch (const std::exception&) {
        // A configuration that no longer parses is forgotten.
    }
}

void Panel::applyJson(const QJsonObject& p) {
    const auto bad = [](const QString& why) { throw RemoteError(RemoteError::Code::BadRequest, ("archon: " + why).toStdString()); };
    if (p.contains("acf") && p.contains("config")) bad(tr("give 'acf' (a path) or 'config' (text), not both"));
    for (auto it = p.begin(); it != p.end(); ++it) {
        const QString& key = it.key();
        const bool flag = key == "readout_order" || key == "archon_orientation" || key == "hdr" || key == "regions";
        if (key != "acf" && key != "config" && !flag) bad(tr("unknown setting '%1'").arg(key));
        if ((key == "acf" || key == "config") && !it.value().isString()) bad(tr("'%1' must be a string").arg(key));
        if (flag && !it.value().isBool()) bad(tr("'%1' must be true or false").arg(key));
    }
    try {
        if (p.contains("acf")) loadFile(p["acf"].toString());
        if (p.contains("config")) setConfigText(p["config"].toString(), tr("from Python"));
    } catch (const std::exception& e) {
        bad(QString::fromStdString(e.what()));
    }
    if (p.contains("readout_order")) readoutOrder_ = p["readout_order"].toBool();
    if (p.contains("archon_orientation")) archonOrientation_ = p["archon_orientation"].toBool();
    if (p.contains("hdr")) hdr_ = p["hdr"].toBool();
    if (p.contains("regions")) regions_ = p["regions"].toBool();
    save();
    if (p.contains("readout_order") || p.contains("archon_orientation") || p.contains("hdr")) followOptions();
    updateControls();
    splitter_.setOutlines(regions_);
}

QJsonObject Panel::stateJson() const {
    QJsonObject out{{"origin", origin_}, {"readout_order", readoutOrder_},
                    {"archon_orientation", archonOrientation_}, {"hdr", hdr_}, {"regions", regions_},
                    {"status", status_},
                    {"source", sourceName_}, {"target", kTarget}};
    if (!config_) return out;
    const FrameLayout layout = frameLayout(*config_);
    QJsonArray taps;
    for (std::size_t i = 0; i < layout.blocks.size(); ++i) {
        const fv::SplitOutput& b = layout.blocks[i];
        const Tap& tap = config_->taps[i];
        taps.append(QJsonObject{{"name", QString::fromStdString(tap.name)},
                                {"adm", tap.adm},
                                {"channel", tap.channel},
                                {"right_to_left", tap.rightToLeft},
                                {"gain", tap.gain},
                                {"offset", tap.offset},
                                {"x0", b.x0},
                                {"y0", b.y0},
                                {"width", b.width},
                                {"height", b.height},
                                {"flip_x", b.flipX},
                                {"flip_y", b.flipY},
                                {"section", QString::fromStdString(b.section())}});
    }
    out["config"] = QJsonObject{{"pixel_count", config_->pixelCount},
                                {"line_count", config_->lineCount},
                                {"frame_mode", QString::fromLatin1(frameModeName(config_->frameMode))},
                                {"sample_mode", config_->hdr ? 1 : 0},
                                {"frame_width", layout.width},
                                {"frame_height", layout.height}};
    out["taps"] = taps;
    return out;
}

void Plugin::initialize(fv::ui::PluginHost& host) {
    panel_ = new Panel(host, host.settings(*this), host.memory(*this));
    QDockWidget* dock = host.addDock(panel_, tr("Archon"), QStringLiteral("archonDock"), ui::PanelGroup::Devices);
    QAction* action = dock->toggleViewAction();
    action->setText(tr("&Archon Taps"));
    action->setToolTip(tr("Split an Archon frame into one layer per tap, from the controller's configuration"));
    host.addToolAction(action);

    const auto reply = [this] {
        fv::remote::PluginResult out;
        out.json = QJsonDocument(panel_->stateJson()).toJson(QJsonDocument::Compact).toStdString();
        return out;
    };
    // Python: viewer.archon() -> the configuration, its taps and the options.
    host.addRemoteMethod(kOwner, "get", [reply](const QJsonObject&) { return reply(); });
    // Python: viewer.archon(acf=path | config=text, readout_order=..., archon_orientation=..., hdr=...,
    // regions=...).
    host.addRemoteMethod(kOwner, "set", [this, reply](const QJsonObject& params) {
        panel_->applyJson(params);
        return reply();
    });
    // Python: viewer.archon_split() -> splits the image shown into the target "archon".
    host.addRemoteMethod(kOwner, "split", [this, reply](const QJsonObject& params) {
        if (!params.isEmpty()) throw RemoteError(RemoteError::Code::BadRequest, "archon: split takes no parameters");
        try {
            panel_->split();
        } catch (const RemoteError&) {
            throw;
        } catch (const std::exception& e) {
            throw RemoteError(RemoteError::Code::BadRequest, std::string("archon: ") + e.what());
        }
        return reply();
    });
}

} // namespace fv::plugins::archon
