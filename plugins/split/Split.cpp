#include "Split.h"

#include "fv/core/Error.h"
#include "fv/core/Frame.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/Metadata.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDockWidget>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

#include <set>
#include <string>
#include <utility>

namespace fv::plugins::split {

namespace {

using fv::ReadDirection;
using fv::remote::RemoteError;

constexpr int kMaxOutputs = 1024;   ///< along each axis; layers are slow beyond that

void fill(QComboBox* box, const QString& forward, const QString& backward) {
    const auto add = [box](const QString& text, ReadDirection d) { box->addItem(text, static_cast<int>(d)); };
    add(Panel::tr("Not known"), ReadDirection::Unknown);
    add(Panel::tr("From the %1").arg(forward), ReadDirection::Forward);
    add(Panel::tr("From the %1").arg(backward), ReadDirection::Backward);
    add(Panel::tr("Alternating, first from the %1").arg(forward), ReadDirection::Alternate);
    add(Panel::tr("Alternating, first from the %1").arg(backward), ReadDirection::AlternateBackward);
}

QString sizeText(const std::vector<fv::SplitOutput>& outputs) {
    return Panel::tr("%1 outputs of %2 × %3 pixels")
        .arg(outputs.size())
        .arg(outputs.front().width)
        .arg(outputs.front().height);
}

} // namespace

QJsonObject Options::toJson() const {
    return {{"columns", static_cast<qint64>(grid.columns)},
            {"rows", static_cast<qint64>(grid.rows)},
            {"x_order", QString::fromLatin1(fv::readDirectionName(grid.x))},
            {"y_order", QString::fromLatin1(fv::readDirectionName(grid.y))},
            {"fast_axis", grid.fastAlongY ? QStringLiteral("y") : QStringLiteral("x")},
            {"names", QString::fromStdString(grid.names)},
            {"readout_order", readoutOrder}};
}

void Options::apply(const QJsonObject& o) {
    Options next = *this;
    const auto bad = [](const QString& why) { throw fv::InvalidInput(why.toStdString()); };
    const auto count = [&](const QString& key, long long& to) {
        if (!o.contains(key)) return;
        const double v = o[key].toDouble(0.0);
        if (!(v >= 1.0 && v <= kMaxOutputs) || v != static_cast<int>(v))
            bad(Panel::tr("'%1' must be a whole number from 1 to %2").arg(key).arg(kMaxOutputs));
        to = static_cast<long long>(v);
    };
    const auto direction = [&](const QString& key, ReadDirection& to) {
        if (!o.contains(key)) return;
        const auto d = fv::readDirectionFromName(o[key].toString().toStdString());
        if (!d) bad(Panel::tr("'%1' must be unknown, forward, backward, alternate or alternate_backward").arg(key));
        to = d.value_or(to);
    };
    count(QStringLiteral("columns"), next.grid.columns);
    count(QStringLiteral("rows"), next.grid.rows);
    direction(QStringLiteral("x_order"), next.grid.x);
    direction(QStringLiteral("y_order"), next.grid.y);
    if (o.contains("fast_axis")) {
        const QString axis = o["fast_axis"].toString();
        if (axis != "x" && axis != "y") bad(Panel::tr("'fast_axis' must be x or y"));
        next.grid.fastAlongY = axis == "y";
    }
    if (o.contains("names")) {
        if (o["names"].toString().trimmed().isEmpty()) bad(Panel::tr("'names' must be a text such as out{n}"));
        next.grid.names = o["names"].toString().trimmed().toStdString();
    }
    if (o.contains("readout_order")) {
        if (!o["readout_order"].isBool()) bad(Panel::tr("'readout_order' must be true or false"));
        next.readoutOrder = o["readout_order"].toBool();
    }
    *this = next;
}

Panel::Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings settings, fv::ui::PluginMemory memory, QWidget* parent)
    : QWidget(parent), host_(host), store_(std::move(settings)), splitter_(host, std::move(memory), kOwner) {
    const auto spin = [](const char* name, const QString& tip) {
        auto* box = new QSpinBox;
        box->setObjectName(QLatin1String(name));
        box->setRange(1, kMaxOutputs);
        box->setToolTip(tip);
        return box;
    };
    columns_ = spin("columns", tr("Outputs side by side, across the image"));
    rows_ = spin("rows", tr("Outputs above each other"));
    xOrder_ = new QComboBox;
    xOrder_->setObjectName(QStringLiteral("xOrder"));
    fill(xOrder_, tr("left"), tr("right"));
    xOrder_->setToolTip(tr("Which side of its block each output is read from. Alternating: every other column of\n"
                           "outputs is mirrored."));
    yOrder_ = new QComboBox;
    yOrder_->setObjectName(QStringLiteral("yOrder"));
    fill(yOrder_, tr("bottom"), tr("top"));
    yOrder_->setToolTip(tr("Whether each output's first line is at the bottom or the top of its block. Alternating:\n"
                           "every other row of outputs is mirrored."));
    fastAxis_ = new QComboBox;
    fastAxis_->setObjectName(QStringLiteral("fastAxis"));
    fastAxis_->addItem(tr("Along x"));
    fastAxis_->addItem(tr("Along y"));
    fastAxis_->setToolTip(tr("The fast direction: the one the pixels of a line are read along"));
    names_ = new QLineEdit;
    names_->setObjectName(QStringLiteral("names"));
    names_->setToolTip(tr("The layers' names. {n} is the output's number, counted along the rows from the bottom\n"
                          "left; {column} and {row} are where it is. All count from 1."));
    readoutOrderBox_ = new QCheckBox(tr("Flip to readout order"));
    readoutOrderBox_->setToolTip(
        tr("Off: every output is shown where it is in the image, so the detector looks as recorded.\n"
           "On: every output is flipped so the first pixel read is at the lower left of its block.\n"
           "Either way each output's own pixels start with the first pixel read."));
    regionsBox_ = new QCheckBox(tr("Show outputs as regions"));
    regionsBox_->setToolTip(tr("Outline every output, on the split result too. While this panel can be seen, an image\n"
                               "that is not split yet always shows where it would be."));
    splitAgainBox_ = new QCheckBox(tr("Split again"));
    splitAgainBox_->setToolTip(tr("When a file is opened again, split each image that was split before, with the\n"
                                  "options used then (remembered with the file)"));
    splitButton_ = new QPushButton(tr("Split Image"));
    splitButton_->setObjectName(QStringLiteral("split"));
    splitButton_->setToolTip(tr("Make the target \"split\" with one layer per output from the image shown"));
    info_ = new QLabel;
    info_->setObjectName(QStringLiteral("info"));
    info_->setWordWrap(true);
    statusLabel_ = new QLabel;
    statusLabel_->setWordWrap(true);
    statusLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* grid = new QHBoxLayout;
    grid->addWidget(columns_);
    grid->addWidget(new QLabel(tr("across ×")));
    grid->addWidget(rows_);
    grid->addWidget(new QLabel(tr("up")));
    grid->addStretch(1);
    auto* left = new QFormLayout;
    left->addRow(tr("Outputs:"), grid);
    left->addRow(tr("Names:"), names_);
    auto* right = new QFormLayout;
    right->addRow(tr("Read in x:"), xOrder_);
    right->addRow(tr("Read in y:"), yOrder_);
    right->addRow(tr("Lines run:"), fastAxis_);
    auto* top = new QHBoxLayout;
    top->addLayout(left, 1);
    top->addSpacing(12);
    top->addLayout(right, 1);
    auto* boxes = new QHBoxLayout;
    boxes->addWidget(readoutOrderBox_);
    boxes->addWidget(regionsBox_);
    boxes->addWidget(splitAgainBox_);
    boxes->addStretch(1);
    boxes->addWidget(splitButton_);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(top);
    layout->addWidget(info_);
    layout->addLayout(boxes);
    layout->addWidget(statusLabel_);
    layout->addStretch(1);

    try {
        options_.apply(QJsonDocument::fromJson(store_.value("options").toByteArray()).object());
    } catch (const std::exception&) {
        // Options that no longer make sense are forgotten.
    }
    regions_ = store_.value("regions", false).toBool();
    splitAgain_ = store_.value("splitAgain", true).toBool();
    updateControls();

    for (QSpinBox* box : {columns_, rows_}) connect(box, &QSpinBox::valueChanged, this, &Panel::optionsChanged);
    for (QComboBox* box : {xOrder_, yOrder_, fastAxis_})
        connect(box, &QComboBox::currentIndexChanged, this, &Panel::optionsChanged);
    connect(names_, &QLineEdit::editingFinished, this, &Panel::optionsChanged);
    connect(readoutOrderBox_, &QCheckBox::toggled, this, &Panel::optionsChanged);
    connect(regionsBox_, &QCheckBox::toggled, this, [this](bool on) {
        regions_ = on;
        save();
        splitter_.setOutlines(on);
    });
    connect(splitAgainBox_, &QCheckBox::toggled, this, [this](bool on) {
        splitAgain_ = on;
        save();
        splitter_.setSplitAgain(on);
    });
    connect(splitButton_, &QPushButton::clicked, this, &Panel::splitClicked);
    connect(&host_, &fv::ui::PluginHost::dataChanged, this, &Panel::updateInfo);
    connect(&splitter_, &fv::ui::ImageSplitter::again, this, &Panel::splitAgain);
    splitter_.setSplitAgain(splitAgain_);
    splitter_.setOutlines(regions_);
    splitter_.setOutputs([this](const fv::Layer& layer) { return outputs(layer); }, "OUTBLOCK");
}

std::vector<fv::SplitOutput> Panel::outputs(const fv::Layer& layer) const {
    try {
        std::vector<fv::SplitOutput> out = fv::splitGrid(options_.grid, layer.width(), layer.height());
        return out.size() > 1 ? out : std::vector<fv::SplitOutput>{};
    } catch (const fv::InvalidInput&) {
        return {};
    }
}

void Panel::split(bool resetView) {
    fv::ui::ImageSplitter::Source source = splitter_.source();
    const bool several = source.layers.size() > 1;
    std::set<std::string> names;   // layers are told apart by name
    std::vector<fv::remote::LayerData> layers;
    std::vector<fv::SplitOutput> last;
    for (const fv::Layer& from : source.layers) {
        try {
            last = fv::splitGrid(options_.grid, from.width(), from.height());
        } catch (const fv::InvalidInput& e) {
            throw fv::Failure((several ? from.name + ": " : std::string()) + e.what());
        }
        const fv::Metadata header = fv::outputHeader(from.metadata());
        for (const fv::SplitOutput& o : last) {
            fv::remote::LayerData layer;
            const std::string name = several && !from.name.empty() ? from.name + " " + o.name : o.name;
            layer.name = name;
            for (int n = 2; !names.insert(layer.name).second; ++n) layer.name = name + "#" + std::to_string(n);
            layer.image = fv::cutOutput(*from.document, o);
            layer.toFrame = from.toFrame * fv::outputPlacement(o, options_.readoutOrder);
            layer.scan = options_.grid.scan();
            layer.ignoredSections = from.ignoredSections;
            layer.metadata = header;
            fv::Metadata& m = layer.metadata;
            m.append({"OUTNAME", o.name, "detector output"});
            m.append({"OUTBLOCK", o.section(), "the output's pixels in the image it was split from"});
            m.append({"OUTFLIPX", o.flipX ? "T" : "F", "read from the right of its block"});
            m.append({"OUTFLIPY", o.flipY ? "T" : "F", "read from the top of its block"});
            m.append({"OUTSRC", from.document->displayName(), "the image the output was split from"});
            layers.push_back(std::move(layer));
        }
    }
    const QString name = source.name;
    const std::size_t images = source.layers.size(), count = layers.size();
    splitter_.show(std::move(source), std::move(layers), options_.toJson(), resetView);
    status_ = several ? tr("Split the %1 images of %2 into %3 outputs.").arg(images).arg(name).arg(count)
                      : tr("Split %1 into %2.").arg(name, sizeText(last));
    updateControls();
}

void Panel::splitClicked() {
    try {
        split();
    } catch (const std::exception& e) {
        status_ = tr("Not split: %1.").arg(QString::fromStdString(e.what()));
        updateControls();
    }
}

void Panel::splitAgain(const QJsonObject& last) {
    try {
        options_.apply(last);
        split();
        status_ = tr("Split again, as when this image was last shown. ") + status_;
    } catch (const std::exception& e) {
        status_ = tr("Not split again: %1.").arg(QString::fromStdString(e.what()));
    }
    save();
    updateControls();
}

void Panel::optionsChanged() {
    const Options before = options_;
    options_.grid.columns = columns_->value();
    options_.grid.rows = rows_->value();
    options_.grid.x = static_cast<ReadDirection>(xOrder_->currentData().toInt());
    options_.grid.y = static_cast<ReadDirection>(yOrder_->currentData().toInt());
    options_.grid.fastAlongY = fastAxis_->currentIndex() == 1;
    if (!names_->text().trimmed().isEmpty()) options_.grid.names = names_->text().trimmed().toStdString();
    options_.readoutOrder = readoutOrderBox_->isChecked();
    if (options_.grid == before.grid && options_.readoutOrder == before.readoutOrder) return;
    save();
    // While the result is shown, it follows; elsewhere the outlines do.
    if (host_.displayName() == kOwner && splitter_.splitIsOpen()) {
        try {
            split(/*resetView=*/false);
        } catch (const std::exception& e) {
            status_ = tr("Not split: %1.").arg(QString::fromStdString(e.what()));
        }
    }
    updateControls();
}

void Panel::updateControls() {
    {
        const QSignalBlocker b1(columns_), b2(rows_), b3(xOrder_), b4(yOrder_), b5(fastAxis_), b6(names_),
            b7(readoutOrderBox_), b8(regionsBox_), b9(splitAgainBox_);
        columns_->setValue(static_cast<int>(options_.grid.columns));
        rows_->setValue(static_cast<int>(options_.grid.rows));
        xOrder_->setCurrentIndex(xOrder_->findData(static_cast<int>(options_.grid.x)));
        yOrder_->setCurrentIndex(yOrder_->findData(static_cast<int>(options_.grid.y)));
        fastAxis_->setCurrentIndex(options_.grid.fastAlongY ? 1 : 0);
        names_->setText(QString::fromStdString(options_.grid.names));
        readoutOrderBox_->setChecked(options_.readoutOrder);
        regionsBox_->setChecked(regions_);
        splitAgainBox_->setChecked(splitAgain_);
    }
    statusLabel_->setText(status_);
    updateInfo();
    splitter_.updateOutlines();
}

void Panel::updateInfo() {
    QString text;
    try {
        const fv::ui::ImageSplitter::Source source = splitter_.source();
        std::vector<fv::SplitOutput> outputs;
        for (const fv::Layer& layer : source.layers)
            outputs = fv::splitGrid(options_.grid, layer.width(), layer.height());
        text = source.layers.size() > 1
                   ? tr("%1 images, each split into %2 outputs.").arg(source.layers.size()).arg(outputs.size())
                   : sizeText(outputs) + QLatin1Char('.');
        if (!options_.grid.scan()) text += tr(" The pixel read first is not known.");
        splitButton_->setEnabled(true);
    } catch (const std::exception& e) {
        const QString why = QString::fromStdString(e.what());
        text = why.left(1).toUpper() + why.mid(1) + QLatin1Char('.');
        splitButton_->setEnabled(false);
    }
    info_->setText(text);
}

void Panel::save() const {
    store_.setValue("options", QJsonDocument(options_.toJson()).toJson(QJsonDocument::Compact));
    store_.setValue("regions", regions_);
    store_.setValue("splitAgain", splitAgain_);
}

void Panel::splitWith(const QJsonObject& p) {
    const auto bad = [](const QString& why) {
        throw RemoteError(RemoteError::Code::BadRequest, ("split: " + why).toStdString());
    };
    const QJsonObject known = options_.toJson();
    for (auto it = p.begin(); it != p.end(); ++it)
        if (it.key() != "regions" && !known.contains(it.key())) bad(tr("unknown option '%1'").arg(it.key()));
    if (p.contains("regions") && !p["regions"].isBool()) bad(tr("'regions' must be true or false"));
    const Options before = options_;
    try {
        options_.apply(p);
        split();
    } catch (const RemoteError&) {
        options_ = before;
        throw;
    } catch (const std::exception& e) {
        options_ = before;
        bad(QString::fromStdString(e.what()));
    }
    if (p.contains("regions")) regions_ = p["regions"].toBool();
    save();
    splitter_.setOutlines(regions_);
    updateControls();
}

QJsonObject Panel::stateJson() const {
    QJsonObject out = options_.toJson();
    out["regions"] = regions_;
    out["status"] = status_;
    out["target"] = kOwner;
    QJsonArray list;
    try {
        const fv::Layer first = splitter_.source().layers.front();
        for (const fv::SplitOutput& o : fv::splitGrid(options_.grid, first.width(), first.height()))
            list.append(QJsonObject{{"name", QString::fromStdString(o.name)},
                                    {"x0", static_cast<qint64>(o.x0)},
                                    {"y0", static_cast<qint64>(o.y0)},
                                    {"width", static_cast<qint64>(o.width)},
                                    {"height", static_cast<qint64>(o.height)},
                                    {"flip_x", o.flipX},
                                    {"flip_y", o.flipY},
                                    {"section", QString::fromStdString(o.section())}});
    } catch (const std::exception&) {
        // Nothing here to split: no outputs.
    }
    out["outputs"] = list;
    return out;
}

void Plugin::initialize(fv::ui::PluginHost& host) {
    panel_ = new Panel(host, host.settings(*this), host.memory(*this));
    QDockWidget* dock = host.addDock(panel_, tr("Split Image"), QStringLiteral("splitDock"), ui::PanelGroup::Data);
    connect(dock, &QDockWidget::visibilityChanged, panel_, &Panel::setOnScreen);
    QAction* action = dock->toggleViewAction();
    action->setText(tr("Split &Image"));
    action->setToolTip(tr("Split an image into one layer for each output of the detector"));
    host.addToolAction(action);

    const auto reply = [this] {
        fv::remote::PluginResult out;
        out.json = QJsonDocument(panel_->stateJson()).toJson(QJsonDocument::Compact).toStdString();
        return out;
    };
    host.addRemoteMethod(kOwner, "get", [reply](const QJsonObject&) { return reply(); });
    // Python: viewer.split_image(columns=..., rows=..., ...).
    host.addRemoteMethod(kOwner, "split", [this, reply](const QJsonObject& params) {
        panel_->splitWith(params);
        return reply();
    });
}

} // namespace fv::plugins::split
