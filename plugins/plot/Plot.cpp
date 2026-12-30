#include "Plot.h"

#include "FitDialog.h"

#include "fv/ui/CurveList.h"
#include "fv/ui/PlotNavigator.h"
#include "fv/ui/plugin/LatestTask.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDockWidget>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <tuple>
#include <utility>
#include <variant>

namespace fv::plugins::plot {

using fv::ui::CurveList;
using fv::ui::CurveStyle;
using fv::ui::PlotCurve;

namespace {

constexpr int kReadDelayMs = 30;     // several changes at once (a line dragged) are read together
constexpr int kEntryRole = Qt::UserRole;   // an item's index in entries_
// Of a fit's item instead: the keys of its curve and of itself.
constexpr int kFitCurveRole = Qt::UserRole + 1;
constexpr int kFitRole = Qt::UserRole + 2;
constexpr int kLineSamples = 400;    // of a fitted curve
constexpr int kFitsListed = 5;       // below the plot
const char* const kAutoRefitKey = "autoRefit";

bool isFit(const QTreeWidgetItem* item) { return item->data(0, kFitRole).isValid(); }
std::pair<int, int> fitKeys(const QTreeWidgetItem* item) {
    return {item->data(0, kFitCurveRole).toInt(), item->data(0, kFitRole).toInt()};
}

QTreeWidgetItem* addSection(QTreeWidget* list, const QString& title) {
    auto* section = new QTreeWidgetItem(list, {title});
    section->setFlags(Qt::ItemIsEnabled);
    QFont font = list->font();
    font.setBold(true);
    section->setFont(0, font);
    return section;
}

QString value(double v, double error) {
    QString out = QString::number(v, 'g', 8);
    if (std::isfinite(error) && error > 0.0) out += QStringLiteral(" ± ") + QString::number(error, 'g', 3);
    return out;
}

} // namespace

std::string FitSettings::parametersKey() const {
    const auto& models = fv::curveModels();
    return std::any_of(models.begin(), models.end(), [this](const auto& m) { return m.id == model; }) ? model : std::string();
}

std::map<std::string, fv::FitParameterSpec> FitSettings::specs() const {
    const auto it = parameters.find(parametersKey());
    if (it == parameters.end()) return {};
    std::map<std::string, fv::FitParameterSpec> out;   // a formula typed before may have had others
    for (const fv::CurveParameter& p : fv::curveModel(model).parameters)
        if (const auto spec = it->second.find(p.name); spec != it->second.end()) out.insert(*spec);
    return out;
}

fv::Series modelLine(const fv::CurveModel& model, const std::vector<double>& values, double low, double high) {
    std::vector<double> x;
    for (int i = 0; i <= kLineSamples; ++i) {
        const double part = static_cast<double>(i) / kLineSamples;
        x.push_back(low + part * (high - low));
        if (low > 0.0 && high > 0.0) x.push_back(low * std::pow(high / low, part));   // for a logarithmic axis
    }
    std::sort(x.begin(), x.end());
    fv::Series line;
    line.title = modelName(model.id.empty() ? model.formula : model.id).toStdString();
    line.values = fv::curveValues(model, values, x);
    line.position = fv::Series::Points{std::move(x)};
    return line;
}

Panel::Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings store, QWidget* parent)
    : QWidget(parent), host_(host), store_(std::move(store)) {
    autoRefit_ = store_.value(kAutoRefitKey, false).toBool();
    plot_ = new fv::ui::SeriesPlot;
    plot_->setPointTracking(true);

    const auto button = [](const QString& text, const QString& tip) {
        auto* b = new QToolButton;
        b->setText(text);
        b->setToolTip(tip);
        return b;
    };
    keep_ = button(tr("Keep Copy"), tr("Add the selected curves again as they are now, to compare them with later ones"));
    remove_ = button(tr("Remove"), tr("Remove the selected table plots, copies and fits (Delete). What another panel plots "
                                      "can only be unticked"));
    fit_ = button(tr("Fit…"), tr("Fit a function to the selected curve: a straight line, a peak, a formula of your own…"));
    color_ = button(tr("Colour…"), tr("The colour of the selected curves and fits"));
    copy_ = button(tr("Copy"), tr("Copy the curves shown as tab-separated text"));
    export_ = button(tr("Export…"), tr("Save the curves shown as CSV, FITS, HDF5 or NumPy"));
    style_ = new QComboBox;
    style_->setToolTip(tr("How the selected curves are drawn. Automatic: a line for equally spaced data, "
                          "points for other data, steps for bins"));
    style_->addItem(tr("Automatic"), static_cast<int>(CurveStyle::Auto));
    style_->addItem(tr("Line"), static_cast<int>(CurveStyle::Line));
    style_->addItem(tr("Points"), static_cast<int>(CurveStyle::Points));
    style_->addItem(tr("Line and points"), static_cast<int>(CurveStyle::LineAndPoints));
    style_->addItem(tr("Steps"), static_cast<int>(CurveStyle::Steps));
    logX_ = new QCheckBox(tr("Log x"));
    logY_ = new QCheckBox(tr("Log y"));
    for (QCheckBox* box : {logX_, logY_}) box->setToolTip(tr("A logarithmic axis; points at or below zero are not shown"));

    list_ = new CurveList({tr("Curve")});
    list_->setIndentation(12);
    list_->setTextElideMode(Qt::ElideMiddle);   // the end tells copies and columns apart
    list_->setToolTip(tr("Tick a curve to show it; double-click to rename it. Those in italics follow the panel they are from"));
    list_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    auto* grey = new QToolButton;
    grey->setDefaultAction(plot_->greyOthersAction());
    fits_ = new QLabel;
    fits_->setTextFormat(Qt::PlainText);
    fits_->setWordWrap(true);
    fits_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    fits_->hide();
    info_ = new QLabel;
    info_->setTextFormat(Qt::PlainText);
    info_->setWordWrap(true);

    auto* controls = new QHBoxLayout;
    for (QWidget* w : std::initializer_list<QWidget*>{keep_, remove_, fit_, color_, style_, grey, logX_, logY_}) controls->addWidget(w);
    controls->addStretch(1);
    controls->addWidget(copy_);
    controls->addWidget(export_);
    auto* splitter = new QSplitter;
    splitter->addWidget(plot_);
    splitter->addWidget(list_);
    splitter->setStretchFactor(0, 4);
    splitter->setStretchFactor(1, 1);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(controls);
    layout->addWidget(splitter, 1);
    layout->addWidget(fits_);
    layout->addWidget(info_);

    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    timer_->setInterval(kReadDelayMs);
    connect(timer_, &QTimer::timeout, this, &Panel::readStale);
    connect(&host_, &fv::ui::PluginHost::seriesListChanged, this, &Panel::refreshOffered);
    connect(&host_, &fv::ui::PluginHost::seriesChanged, this, &Panel::sourceChanged);
    fitter_ = new fv::ui::LatestTask(this);
    connect(fitter_, &fv::ui::LatestTask::busyChanged, this, &Panel::fitsChanged);
    connect(this, &Panel::fitsChanged, this, [this] {
        syncFitItems(selectedFits());
        showFits();
    });
    connect(fit_, &QToolButton::clicked, this, &Panel::openFits);
    connect(keep_, &QToolButton::clicked, this, &Panel::keepCopy);
    connect(remove_, &QToolButton::clicked, this, &Panel::removeSelected);
    connect(list_, &CurveList::deleteRequested, this, &Panel::removeSelected);
    connect(color_, &QToolButton::clicked, this, &Panel::chooseColor);
    connect(copy_, &QToolButton::clicked, this, &Panel::copy);
    connect(export_, &QToolButton::clicked, this, [this] { openExport(this, {QStringLiteral("curves")}); });
    connect(style_, &QComboBox::activated, this, &Panel::styleChosen);
    connect(list_, &QTreeWidget::itemChanged, this, &Panel::itemChanged);
    connect(list_, &QTreeWidget::itemSelectionChanged, this, [this] {
        plot_->setSelected(selected());
        updateControls();
        showFits();
        const auto rows = selected();
        const FitKeys fits = selectedFits();
        if (rows.size() == 1 && fits.empty()) emit curveSelected(entries_[rows.front()].key);
        if (rows.empty() && fits.size() == 1) emit fitSelected(fits.begin()->first, fits.begin()->second);
    });
    connect(list_, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* item) { collapsed_.insert(item->text(0)); });
    connect(list_, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) { collapsed_.erase(item->text(0)); });
    for (QCheckBox* box : {logX_, logY_})
        connect(box, &QCheckBox::toggled, this, [this] {
            plot_->setLogarithmic(logX_->isChecked(), logY_->isChecked());
            updateControls();
        });
    connect(plot_, &fv::ui::SeriesPlot::pointHovered, this, &Panel::showPoint);
    refreshOffered();
    updateControls();
}

QString Entry::title() const {
    if (!name.isEmpty()) return name;
    return curve.series.title.empty() ? offered : QString::fromStdString(curve.series.title);
}

std::vector<std::size_t> Panel::selected() const {
    std::vector<std::size_t> out;
    for (const QTreeWidgetItem* item : list_->selectedItems())
        if (!isFit(item)) out.push_back(item->data(0, kEntryRole).toULongLong());
    std::sort(out.begin(), out.end());
    return out;
}

std::set<int> Panel::selectedKeys() const {
    std::set<int> keys;
    for (std::size_t i : selected()) keys.insert(entries_[i].key);
    return keys;
}

Panel::FitKeys Panel::selectedFits() const {
    FitKeys keys;
    for (const QTreeWidgetItem* item : list_->selectedItems())
        if (isFit(item)) keys.insert(fitKeys(item));
    return keys;
}

QColor Panel::freshColor() const {
    std::vector<QColor> used;
    for (const Entry& e : entries_) used.push_back(e.curve.color);
    return CurveList::freshColor(used);
}

// --- what other panels plot ----------------------------------------------------------

void Panel::refreshOffered() {
    if (!reading_.isEmpty()) {   // read() is using an entry
        QMetaObject::invokeMethod(this, &Panel::refreshOffered, Qt::QueuedConnection);
        return;
    }
    const std::vector<fv::ui::PluginHost::SeriesInfo> offered = host_.seriesList();
    const std::set<int> keys = selectedKeys();   // before the indices change
    std::erase_if(entries_, [&](const Entry& e) {
        // One not made (any more) stays while it is ticked: it may come back.
        return e.follows() && std::none_of(offered.begin(), offered.end(), [&](const auto& o) {
            return o.id == e.id && (o.made || e.curve.visible);
        });
    });
    for (const auto& o : offered) {
        const auto it = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.id == o.id; });
        if (it != entries_.end()) {
            it->offered = o.title;
            it->section = o.section;
            it->made = o.made;
            continue;
        }
        if (!o.made) continue;   // ticking it would have its panel make it
        Entry e;
        e.id = o.id;
        e.offered = o.title;
        e.section = o.section;
        e.curve.color = QColor();   // given one when it is first shown
        e.curve.visible = false;
        insert(std::move(e));
    }
    updatePlot();
    rebuildList(keys, selectedFits());
}

void Panel::sourceChanged(const QString& id) {
    if (id == reading_) return;   // reading it had it computed
    for (Entry& e : entries_)
        if (e.id == id && e.follows()) {
            e.stale = true;
            if (e.curve.visible && isVisible() && !timer_->isActive()) timer_->start();
        }
}

void Panel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    timer_->start();   // what changed meanwhile
}

void Panel::readStale() {
    if (!isVisible()) return;   // when it is shown
    bool changed = false;
    for (Entry& e : entries_)
        if (e.follows() && e.stale && e.curve.visible) {
            read(e);
            changed = true;
        }
    if (!changed) return;
    updatePlot();
    syncList();
    updateControls();
}

void Panel::read(Entry& entry) {
    entry.stale = false;
    entry.problem.clear();
    reading_ = entry.id;
    try {
        entry.curve.series = host_.series(entry.id).value_or(fv::Series{});
        if (entry.curve.series.size() == 0) entry.problem = tr("no data to plot");
    } catch (const std::exception& e) {
        entry.curve.series = {};
        entry.problem = QString::fromStdString(e.what());
    }
    reading_.clear();
    pointsChanged(entry);
}

// --- fits ----------------------------------------------------------------------------

const Entry* Panel::entry(int key) const {
    const auto it = std::find_if(entries_.begin(), entries_.end(), [key](const Entry& e) { return e.key == key; });
    return it == entries_.end() ? nullptr : &*it;
}

const Fit* Panel::fit(int key, int fit) const {
    const Entry* e = entry(key);
    if (!e) return nullptr;
    const auto it = std::find_if(e->fits.begin(), e->fits.end(), [fit](const Fit& f) { return f.key == fit; });
    return it == e->fits.end() ? nullptr : &*it;
}

Entry* Panel::find(int key) { return const_cast<Entry*>(std::as_const(*this).entry(key)); }
Fit* Panel::find(int key, int fit) { return const_cast<Fit*>(std::as_const(*this).fit(key, fit)); }

int Panel::addFit(int key, int like) {
    Entry* e = find(key);
    if (!e) return -1;
    Fit f;
    if (const Fit* other = fit(key, like)) f.settings = other->settings;
    f.key = nextFit_++;
    std::vector<QColor> used;
    for (const Fit& other : e->fits) used.push_back(other.color);
    used.push_back(e->curve.color);
    f.color = CurveList::freshColor(used);
    e->fits.push_back(std::move(f));
    emit fitsChanged();
    return nextFit_ - 1;
}

void Panel::removeFit(int key, int fit) {
    Entry* e = find(key);
    if (!e || std::erase_if(e->fits, [fit](const Fit& f) { return f.key == fit; }) == 0) return;
    updatePlot();
    emit fitsChanged();
}

void Panel::setFitSettings(int key, int fit, FitSettings settings) {
    Fit* f = find(key, fit);
    if (!f || f->settings == settings) return;
    f->settings = std::move(settings);
    f->stale = true;
    ++f->serial;
    f->wanted = autoRefit_ && (f->wanted || f->result || !f->error.isEmpty());
    startFits();
    emit fitsChanged();
}

void Panel::setFitVisible(int key, int fit, bool visible) {
    Fit* f = find(key, fit);
    if (!f || f->visible == visible) return;
    f->visible = visible;
    updatePlot();
    emit fitsChanged();
}

void Panel::setFitColor(int key, int fit, const QColor& color) {
    Fit* f = find(key, fit);
    if (!f || f->color == color) return;
    f->color = color;
    updatePlot();
    emit fitsChanged();
}

void Panel::runFit(int key, int fit) {
    Fit* f = find(key, fit);
    if (!f) return;
    f->wanted = true;
    startFits();
    emit fitsChanged();
}

bool Panel::fitting() const { return fitter_->busy(); }

void Panel::setAutoRefit(bool on) {
    if (on == autoRefit_) return;
    autoRefit_ = on;
    store_.setValue(kAutoRefitKey, on);
    if (on)
        for (Entry& e : entries_)
            for (Fit& f : e.fits)
                if (f.stale && (f.result || !f.error.isEmpty())) f.wanted = true;
    startFits();
    emit fitsChanged();
}

void Panel::pointsChanged(Entry& entry) {
    for (Fit& f : entry.fits) {
        f.stale = true;
        ++f.serial;
        f.wanted = autoRefit_ && (f.wanted || f.result || !f.error.isEmpty());
    }
    startFits();
}

void Panel::setExcluded(int key, std::size_t point, bool excluded) {
    Entry* e = find(key);
    if (!e || e->follows() || point >= e->curve.series.size()) return;
    std::vector<bool>& out = e->curve.series.excluded;
    if (out.empty()) out.assign(e->curve.series.size(), false);
    if (out[point] == excluded) return;
    out[point] = excluded;
    if (std::find(out.begin(), out.end(), true) == out.end()) out.clear();
    pointsChanged(*e);
    updatePlot();
    emit curvesChanged();
}

void Panel::includeAll(int key) {
    Entry* e = find(key);
    if (!e || e->follows() || e->curve.series.excluded.empty()) return;
    e->curve.series.excluded.clear();
    pointsChanged(*e);
    updatePlot();
    emit curvesChanged();
}

void Panel::startFits() {
    struct Job {
        int key, fit, serial;
        fv::Series series;
        FitSettings settings;
        // What comes of it.
        std::optional<fv::CurveFitResult> result;
        fv::CurveResiduals residuals;
        fv::Series line;
        QString error;
    };
    auto jobs = std::make_shared<std::vector<Job>>();
    for (const Entry& e : entries_)
        for (const Fit& f : e.fits)
            if (f.wanted && e.curve.series.size() > 0) {
                Job job{e.key, f.key, f.serial, e.curve.series, f.settings, {}, {}, {}, {}};
                job.series.details.clear();   // not needed, and may be large
                jobs->push_back(std::move(job));
            }
    if (jobs->empty()) return;
    fitter_->run([this, jobs]() -> std::function<void()> {
        for (Job& job : *jobs) {
            try {
                fv::CurveFitOptions options;
                if (job.settings.range) std::tie(options.low, options.high) = *job.settings.range;
                options.robust = job.settings.robust;
                options.parameters = job.settings.specs();
                job.result = fv::fitCurve(job.series, fv::curveModel(job.settings.model), options);
                job.residuals = fv::curveResiduals(job.series, *job.result);
                job.line = modelLine(job.result->model, job.result->values, job.result->low, job.result->high);
            } catch (const std::exception& e) {
                job.result.reset();
                job.error = QString::fromStdString(e.what());
            }
        }
        return [this, jobs] {   // not run if the panel is gone
            for (Job& job : *jobs) {
                Fit* f = find(job.key, job.fit);
                if (!f) continue;
                if (!f->result && f->error.isEmpty()) collapsed_.erase(tr("Fits"));   // its first result
                f->result = std::move(job.result);
                f->residuals = std::move(job.residuals);
                f->line = std::move(job.line);
                f->error = job.error;
                f->stale = f->serial != job.serial;
                f->wanted = f->stale && f->wanted;   // asked for again meanwhile
            }
            updatePlot();
            emit fitsChanged();
        };
    });
}

void Panel::openFits() {
    const Entry* chosen = nullptr;
    for (std::size_t i : selected())
        if (!chosen && entries_[i].shown()) chosen = &entries_[i];
    int fit = -1;
    if (const FitKeys fits = selectedFits(); !chosen && !fits.empty())
        if (const Entry* e = entry(fits.begin()->first); e && e->shown()) {
            chosen = e;
            fit = fits.begin()->second;
        }
    for (const Entry& e : entries_)
        if (!chosen && e.shown()) chosen = &e;
    if (!chosen) return;
    if (!dialog_) dialog_ = new FitDialog(*this, store_, this);
    dialog_->showCurve(chosen->key, fit);
    dialog_->show();
    dialog_->raise();
    dialog_->activateWindow();
}

void Panel::showFits() {
    const std::set<int> keys = selectedKeys();
    const FitKeys chosen = selectedFits();
    // The selected ones and those of the selected curves, else every one shown.
    const auto collect = [&](bool every) {
        QStringList lines;
        for (const Entry& e : entries_)
            if (e.shown())
                for (const Fit& f : e.fits)
                    if (f.visible && f.result && (every || keys.count(e.key) > 0 || chosen.count({e.key, f.key}) > 0))
                        lines << tr("%1: %2").arg(e.title(), fitSummary(f));
        return lines;
    };
    QStringList lines = collect(false);
    if (lines.isEmpty()) lines = collect(true);
    if (const qsizetype more = lines.size() - kFitsListed; more > 0) {
        lines.resize(kFitsListed);
        lines << tr("More fits: %1").arg(more);
    }
    fits_->setText(lines.join('\n'));
    fits_->setVisible(!lines.isEmpty());
}

// --- the entries ---------------------------------------------------------------------

void Panel::insert(Entry entry) {
    entry.key = nextKey_++;
    const auto before = [](const Entry& a, const Entry& b) {
        if (a.section != b.section) return QString::localeAwareCompare(a.section, b.section) < 0;
        return a.follows() && !b.follows();
    };
    entries_.insert(std::upper_bound(entries_.begin(), entries_.end(), entry, before), std::move(entry));
}

void Panel::add(const fv::Series& series, const QString& section) {
    Entry e;
    e.section = section;
    e.stale = false;
    e.curve.series = series;
    e.curve.color = freshColor();
    collapsed_.erase(section);
    insert(std::move(e));
    updatePlot();
    plot_->navigator()->reset();   // a zoomed plot might not show it
    rebuildList({nextKey_ - 1});
}

void Panel::keepCopy() {
    std::vector<Entry> copies;
    for (std::size_t i : selected()) {
        Entry& e = entries_[i];
        if (e.follows() && e.stale) read(e);
        if (e.problem.isEmpty()) copies.push_back(e);
    }
    std::set<int> keys;
    for (Entry& c : copies) {
        const QString title = c.title();
        const auto taken = [&](const QString& t) {
            return std::any_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.title() == t; });
        };
        c.name = tr("%1, copy").arg(title);
        for (int n = 2; taken(c.name); ++n) c.name = tr("%1, copy %2").arg(title, QString::number(n));
        c.id.clear();
        c.curve.visible = true;
        c.curve.color = freshColor();
        collapsed_.erase(c.section);
        keys.insert(nextKey_);
        insert(std::move(c));
    }
    startFits();   // those the copies wait for
    updatePlot();
    if (keys.empty()) syncList();
    else rebuildList(keys);
    updateControls();
}

void Panel::removeSelected() {   // what another panel plots stays listed
    std::vector<std::size_t> rows = selected();
    std::erase_if(rows, [this](std::size_t i) { return entries_[i].follows(); });
    if (const FitKeys fits = selectedFits(); !fits.empty()) {
        for (Entry& e : entries_) std::erase_if(e.fits, [&](const Fit& f) { return fits.count({e.key, f.key}) > 0; });
        updatePlot();
        emit fitsChanged();
    }
    if (rows.empty()) return;
    for (auto r = rows.rbegin(); r != rows.rend(); ++r) entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(*r));
    std::set<int> keys;
    if (!entries_.empty()) keys.insert(entries_[std::min(rows.front(), entries_.size() - 1)].key);
    updatePlot();
    rebuildList(keys);
}

void Panel::updatePlot() {
    std::vector<PlotCurve> curves;
    for (const Entry& e : entries_) {
        curves.push_back(e.curve);
        curves.back().series.title = e.title().toStdString();
        if (!e.curve.visible) curves.back().series = {};   // no time spent on it
    }
    for (const Entry& e : entries_)
        for (const Fit& f : e.fits)
            if (e.shown() && f.visible && f.result) {
                PlotCurve line{f.line, f.color, CurveStyle::Line};
                line.width = 1.5;
                line.smooth = true;
                line.scalesAxes = false;   // a bad fit would squash the points
                line.alone = true;
                curves.push_back(std::move(line));
            }
    plot_->setCurves(std::move(curves));
    plot_->setSelected(selected());
}

// --- the list ------------------------------------------------------------------------

void Panel::rebuildList(const std::set<int>& keys, const FitKeys& fits) {
    {
        const QSignalBlocker blocker(list_);
        list_->clear();
        fitSection_ = nullptr;
        QTreeWidgetItem* section = nullptr;
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            const Entry& e = entries_[i];
            if (!section || section->text(0) != e.section) section = addSection(list_, e.section);
            auto* item = new QTreeWidgetItem(section);
            item->setData(0, kEntryRole, static_cast<qulonglong>(i));
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable | Qt::ItemIsEditable);
            QFont font = list_->font();
            font.setItalic(e.follows());
            item->setFont(0, font);
            item->setSelected(keys.count(e.key) > 0);
        }
        for (int i = 0; i < list_->topLevelItemCount(); ++i) {
            QTreeWidgetItem* item = list_->topLevelItem(i);
            item->setExpanded(collapsed_.count(item->text(0)) == 0);
        }
    }
    syncFitItems(fits);
    plot_->setSelected(selected());
    syncList();
    updateControls();
    showFits();
}

void Panel::syncList() {
    const QSignalBlocker blocker(list_);
    for (int s = 0; s < list_->topLevelItemCount(); ++s)
        for (int i = 0; i < list_->topLevelItem(s)->childCount(); ++i) {
            QTreeWidgetItem* item = list_->topLevelItem(s)->child(i);
            if (isFit(item)) continue;
            const Entry& e = entries_[item->data(0, kEntryRole).toULongLong()];
            item->setText(0, e.title());
            item->setToolTip(0, e.title());
            item->setIcon(0, CurveList::swatch(e.curve.color));
            item->setCheckState(0, e.curve.visible ? Qt::Checked : Qt::Unchecked);
        }
    syncFitItems(selectedFits());   // they are named after their curves
    showFits();
    emit curvesChanged();
}

void Panel::syncFitItems(const FitKeys& selected) {
    const QSignalBlocker blocker(list_);
    // Those that have been fitted; one still being set up is in the Fit window only.
    std::vector<std::pair<const Entry*, const Fit*>> fits;
    for (const Entry& e : entries_)
        for (const Fit& f : e.fits)
            if (f.result || !f.error.isEmpty()) fits.emplace_back(&e, &f);
    bool same = (fitSection_ ? static_cast<std::size_t>(fitSection_->childCount()) : 0) == fits.size();
    for (std::size_t i = 0; same && i < fits.size(); ++i)
        same = fitKeys(fitSection_->child(static_cast<int>(i))) == std::pair(fits[i].first->key, fits[i].second->key);
    if (!same) {
        delete fitSection_;
        fitSection_ = fits.empty() ? nullptr : addSection(list_, tr("Fits"));
        for (const auto& [e, f] : fits) {
            auto* item = new QTreeWidgetItem(fitSection_);
            item->setData(0, kFitCurveRole, e->key);
            item->setData(0, kFitRole, f->key);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            item->setSelected(selected.count({e->key, f->key}) > 0);
        }
        if (fitSection_) fitSection_->setExpanded(collapsed_.count(fitSection_->text(0)) == 0);
    }
    for (std::size_t i = 0; i < fits.size(); ++i) {
        const auto& [e, f] = fits[i];
        QTreeWidgetItem* item = fitSection_->child(static_cast<int>(i));
        const QString title = tr("%1, %2").arg(fitName(*f), e->title());
        item->setText(0, title);
        item->setIcon(0, CurveList::swatch(f->color));
        item->setCheckState(0, f->visible ? Qt::Checked : Qt::Unchecked);
        // Grey where ticking it draws nothing.
        const QString why = !f->result ? f->error : !e->shown() ? tr("Not drawn, as its curve is not shown") : QString();
        item->setForeground(0, why.isEmpty() ? QBrush() : list_->palette().brush(QPalette::Disabled, QPalette::Text));
        item->setToolTip(0, why.isEmpty() ? title : title + '\n' + why);
    }
    if (!same) updateControls();
}

void Panel::itemChanged(QTreeWidgetItem* item) {   // a tick or a name
    if (!item->parent()) return;
    if (isFit(item)) {
        const auto [curve, fit] = fitKeys(item);
        setFitVisible(curve, fit, item->checkState(0) == Qt::Checked);
        return;
    }
    Entry& e = entries_[item->data(0, kEntryRole).toULongLong()];
    if (item->text(0) != e.title()) e.name = item->text(0).trimmed();   // empty: its own title again
    e.curve.visible = item->checkState(0) == Qt::Checked;
    if (e.curve.visible) {
        if (!e.curve.color.isValid()) e.curve.color = freshColor();
        if (e.follows() && e.stale) read(e);
    } else if (e.follows() && !e.made) {
        QMetaObject::invokeMethod(this, &Panel::refreshOffered, Qt::QueuedConnection);   // it goes; not from within the list's signal
    }
    updatePlot();
    syncList();
    updateControls();
}

void Panel::styleChosen() {
    for (std::size_t i : selected()) entries_[i].curve.style = static_cast<CurveStyle>(style_->currentData().toInt());
    updatePlot();
}

void Panel::chooseColor() {
    const std::set<int> keys = selectedKeys();
    const FitKeys fits = selectedFits();
    if (keys.empty() && fits.empty()) return;
    const Fit* first = fits.empty() ? nullptr : fit(fits.begin()->first, fits.begin()->second);
    const QColor before = !keys.empty() ? entries_[selected().front()].curve.color : first ? first->color : QColor();
    const auto color = CurveList::askColor(this, before.isValid() ? before : freshColor(), tr("Curve Colour"));
    if (!color) return;
    for (Entry& e : entries_)   // the list may have changed meanwhile
        if (keys.count(e.key) > 0) e.curve.color = *color;
    for (const auto& [curve, fit] : fits) setFitColor(curve, fit, *color);
    updatePlot();
    syncList();
    updateControls();
}

void Panel::updateControls() {
    const std::vector<std::size_t> rows = selected();
    for (QWidget* w : std::initializer_list<QWidget*>{keep_, style_}) w->setEnabled(!rows.empty());
    const bool fits = !selectedFits().empty();
    color_->setEnabled(fits || !rows.empty());
    remove_->setEnabled(fits || std::any_of(rows.begin(), rows.end(), [this](std::size_t i) { return !entries_[i].follows(); }));
    if (!rows.empty()) style_->setCurrentIndex(style_->findData(static_cast<int>(entries_[rows.front()].curve.style)));
    const bool shown = std::any_of(entries_.begin(), entries_.end(),
                                   [](const Entry& e) { return e.curve.visible && e.curve.series.size() > 0; });
    fit_->setEnabled(shown);
    copy_->setEnabled(shown);
    export_->setEnabled(shown);
    showPoint(-1, -1);
}

void Panel::showPoint(int curve, qsizetype point) {
    if (curve < 0) {
        QStringList notes;
        bool ticked = false;
        for (const Entry& e : entries_) {
            ticked = ticked || e.curve.visible;
            if (e.curve.visible && !e.problem.isEmpty()) notes << tr("%1: %2").arg(e.title(), e.problem);
        }
        if (entries_.empty())
            notes << tr("Nothing to plot yet. Draw a cut line, open the Histogram or Overscan panel, or use Plot… in the Table panel.");
        else if (!ticked) notes << tr("Nothing plotted. Tick a curve in the list, or use Plot… in the Table panel.");
        if (const QString note = plot_->note(); !note.isEmpty()) notes << note;
        info_->setText(notes.join(QStringLiteral("; ")));
        return;
    }
    const fv::Series& s = plot_->curves()[static_cast<std::size_t>(curve)].series;
    const auto i = static_cast<std::size_t>(point);
    const auto with = [](const QString& text, const fv::Quantity& q) {
        const QString named = q.name.empty() ? text : QString::fromStdString(q.name) + QStringLiteral(" = ") + text;
        return q.unit.empty() ? named : named + ' ' + QString::fromStdString(q.unit);
    };
    QStringList parts{with(value(s.at(i), s.xError.empty() ? 0.0 : s.xError[i]), s.x),
                      with(value(s.values[i], s.error.empty() ? 0.0 : s.error[i]), s.y)};
    for (const fv::Series::Detail& d : s.details)
        parts << with(std::holds_alternative<std::vector<double>>(d.values)
                          ? QString::number(std::get<std::vector<double>>(d.values)[i], 'g', 8)
                          : QString::fromStdString(std::get<std::vector<std::string>>(d.values)[i]),
                      d.what);
    if (!s.excluded.empty() && s.excluded[i]) parts << tr("excluded");
    info_->setText(QString::fromStdString(s.title) + QStringLiteral(": ") + parts.join(QStringLiteral(", ")));
}

void Panel::copy() { QApplication::clipboard()->setText(plot_->text('\t')); }

void Panel::openExport(QWidget* parent, const QStringList& keys) { host_.openExport(parent, QStringLiteral("plot"), keys); }

std::vector<fv::ui::PluginHost::ExportItem> Panel::exports() {
    std::vector<fv::ui::PluginHost::ExportItem> out;
    if (export_->isEnabled())
        out.push_back({QStringLiteral("curves"), tr("Curves shown"), [this] { return plot_->table("curves"); }, {}, {}, true,
                       QStringLiteral("plot")});
    if (dialog_)
        for (fv::ui::PluginHost::ExportItem& item : dialog_->exports()) out.push_back(std::move(item));
    return out;
}

// --- Plugin --------------------------------------------------------------------------

void Plugin::initialize(fv::ui::PluginHost& host) {
    panel_ = new Panel(host, host.settings(*this));
    QDockWidget* dock = host.addDock(panel_, tr("Plot"), QStringLiteral("plotDock"));
    QAction* action = dock->toggleViewAction();
    action->setText(tr("&Plot"));
    action->setShortcut(QKeySequence(Qt::Key_P));
    action->setToolTip(tr("Plot table columns, cut lines and other 1-D data together (P)"));
    host.addToolAction(action);

    host.addExports(QStringLiteral("plot"), tr("Plot"), [this] { return panel_->exports(); });
    connect(&host, &fv::ui::PluginHost::plotRequested, this, [this, dock](const fv::Series& series, const QString& section) {
        panel_->add(series, section);
        dock->show();
        dock->raise();
    });
}

} // namespace fv::plugins::plot
