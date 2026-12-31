// Exchanging images and sky positions with other programs (docs/DESIGN.md
// §12, "SAMP"): what the messages do here, and File ▸ Other Programs.

#include "MainWindow.h"

#include "RemoteController.h"
#include "Samp.h"
#include "ViewArea.h"

#include "fv/core/io/DataSource.h"
#include "fv/core/io/FileCache.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/ImageView.h"

#include <QAction>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <exception>
#include <stdexcept>

namespace fv::app {

namespace {
const QString kLoadImage = QStringLiteral("image.load.fits");
const QString kPointAt = QStringLiteral("coord.pointAt.sky");

/// The FITS file on disk that shows what `frame` does: one whole image, as
/// stored, that programs find first in it. Empty: none.
QString fileAsShown(const fv::Frame& frame) {
    const fv::Layer* shown = nullptr;
    for (const fv::Layer& l : frame.layers()) {
        if (!l.visible) continue;
        if (shown) return {};
        shown = &l;
    }
    if (!shown || !shown->document || shown->source.path.empty() || !shown->source.output.empty()) return {};
    if (shown->values && !shown->values->appliedExpression().empty()) return {};
    const fv::PixelRect r = shown->shownPixels();
    if (r.width() != static_cast<long long>(shown->width()) || r.height() != static_cast<long long>(shown->height())) return {};
    try {
        const auto file = io::FileCache::shared().open(shown->source.path);
        if (file->formatName() != "FITS" || file->defaultImageHdu() != shown->source.hdu) return {};
    } catch (const std::exception&) {
        return {};
    }
    return QFileInfo(QFile::decodeName(QByteArray::fromStdString(shown->source.path))).absoluteFilePath();
}
} // namespace

void MainWindow::setupSamp() {
    samp_ = new SampClient(this);
    samp_->handle(kLoadImage, [this](const QString& sender, const QVariantMap& parameters,
                                     const std::shared_ptr<SampReply>& reply) { receiveImage(sender, parameters, reply); });
    samp_->handle(kPointAt, [this](const QString& sender, const QVariantMap& parameters,
                                   const std::shared_ptr<SampReply>& reply) {
        const QString error = pointAtSky(sender, parameters);
        if (!error.isEmpty()) statusBar()->showMessage(tr("Position from %1 not shown: %2").arg(sender, error), 8000);
        reply->finish(error);
    });
    connect(samp_, &SampClient::connectionChanged, this, [this] {
        if (samp_->connected()) statusBar()->showMessage(tr("Connected to other programs (SAMP)"), 4000);
        updateSampMenu();
    });
    connect(samp_, &SampClient::peersChanged, this, &MainWindow::updateSampMenu);
}

void MainWindow::addSampMenu(QMenu* file) {
    QMenu* menu = file->addMenu(tr("Other &Programs"));
    menu->setToolTipsVisible(true);
    sampAction_ = menu->addAction(tr("&Connect (SAMP)"));
    sampAction_->setObjectName(QStringLiteral("samp.connect"));
    sampAction_->setCheckable(true);
    sampAction_->setToolTip(tr("Exchange images and sky positions with ds9, TOPCAT, Aladin and others through a SAMP hub.\n"
                               "While connected, those programs can open files here"));
    connect(sampAction_, &QAction::toggled, this, [this](bool on) {
        settings_.samp = on;
        if (const QString error = settings_.save(); !error.isEmpty())
            QMessageBox::warning(this, tr("Settings Not Saved"),
                                 tr("The settings apply to this run but were not saved: %1").arg(error));
        applySamp();
    });
    sampStatus_ = menu->addAction(QString());
    sampStatus_->setEnabled(false);
    menu->addSeparator();
    sampSendMenu_ = menu->addMenu(tr("Send &Image to"));
    sampPointAction_ = menu->addAction(tr("Send &Position to All"), this, &MainWindow::sendSkyPosition);
    sampPointAction_->setObjectName(QStringLiteral("samp.sendPosition"));
    sampPointAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P));
    sampPointAction_->setToolTip(tr("Have the other programs show the sky position under the cursor, or from the menu the\n"
                                    "one at the centre of the view"));
    updateSampMenu();
}

void MainWindow::applySamp() {
    if (!remoteConfigured_) return;   // not a run with a window
    if (settings_.samp) samp_->start();
    else samp_->stop();
    updateSampMenu();
}

void MainWindow::updateSampMenu() {
    if (!sampAction_) return;
    {
        const QSignalBlocker blocker(sampAction_);
        sampAction_->setChecked(settings_.samp);
    }
    const bool connected = samp_->connected();
    sampStatus_->setText(connected ? tr("Connected: %n other program(s)", "", static_cast<int>(samp_->peers().size()))
                         : settings_.samp && !samp_->problem().isEmpty() ? tr("Waiting: %1").arg(samp_->problem())
                                                                         : tr("Not connected"));
    sampSendMenu_->clear();
    std::vector<const SampClient::Peer*> takers;
    bool points = false;
    for (const SampClient::Peer& p : samp_->peers()) {
        if (p.takes(kLoadImage)) takers.push_back(&p);
        points = points || p.takes(kPointAt);
    }
    if (takers.size() > 1) {
        sampSendMenu_->addAction(tr("&All of Them"), this, [this] { sendImage({}, {}); });
        sampSendMenu_->addSeparator();
    }
    for (const SampClient::Peer* p : takers) {
        // Two of the same program are told apart by the hub's names for them.
        const auto same = std::count_if(takers.begin(), takers.end(), [&](const auto* q) { return q->name == p->name; });
        QString label = same > 1 ? tr("%1 (%2)").arg(p->name, p->id) : p->name;
        label.replace(QLatin1Char('&'), QLatin1String("&&"));
        sampSendMenu_->addAction(label, this, [this, id = p->id, name = p->name] { sendImage(id, name); });
    }
    sampSendMenu_->setEnabled(!takers.empty());
    sampPointAction_->setEnabled(points);
}

void MainWindow::receiveImage(const QString& sender, const QVariantMap& parameters,
                              const std::shared_ptr<SampReply>& reply) {
    const QString url = parameters.value(QStringLiteral("url")).toString();
    const auto refuse = [&](const QString& why) {
        statusBar()->showMessage(tr("Image from %1 not opened: %2").arg(sender, why), 10000);
        reply->finish(why);
    };
    const QString path = localFileOf(url);
    if (path.isEmpty()) return refuse(tr("only files on this computer can be opened, not %1").arg(url));
    if (!QFileInfo(path).isFile()) return refuse(tr("there is no file %1").arg(QDir::toNativeSeparators(path)));
    openFiles({path}, /*asMosaic=*/false, /*replace=*/false, [this, sender, reply](const QString& error) {
        if (!error.isEmpty()) statusBar()->showMessage(tr("Image from %1 not opened: %2").arg(sender, error), 10000);
        reply->finish(error);
    });
}

QString MainWindow::pointAtSky(const QString& sender, const QVariantMap& parameters) {
    bool raOk = false, decOk = false;
    const double ra = parameters.value(QStringLiteral("ra")).toString().toDouble(&raOk);
    const double dec = parameters.value(QStringLiteral("dec")).toString().toDouble(&decOk);
    if (!raOk || !decOk || !std::isfinite(ra) || !std::isfinite(dec) || std::abs(dec) > 90.0)
        return tr("it is not a position");
    ui::CanvasView* canvas = imageView_->canvas();
    const QRectF view = canvas->viewRect();
    if (!imageView_->world().equatorial()) return tr("the image shown has no RA and Dec (J2000)");
    const auto at = imageView_->world().skyToFrame(ra, dec, view.center().x(), view.center().y(), imageView_->plane());
    const fv::Bounds b = imageView_->frame().bounds();
    if (!at || at->first < b.xMin || at->first > b.xMax || at->second < b.yMin || at->second > b.yMax)
        return tr("it is outside the image shown");
    const QPointF centre(at->first, at->second);
    canvas->setViewRect(view.translated(centre - view.center()));
    canvas->setCrosshair(centre);
    QTimer::singleShot(5000, canvas, [canvas] { canvas->setCrosshair(std::nullopt); });
    statusBar()->showMessage(tr("Position from %1: RA %2°, Dec %3°").arg(sender).arg(ra, 0, 'f', 6).arg(dec, 0, 'f', 6), 8000);
    return {};
}

QString MainWindow::sampFolder() {
    if (!sampFiles_) {
        // Not the system's temporary folder: a Flatpak has its own, which
        // other programs do not see.
        const QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/samp");
        QDir().mkpath(base);
        // Left by a viewer that did not end well.
        const QDateTime old = QDateTime::currentDateTime().addDays(-7);
        for (const QFileInfo& f : QDir(base).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks))
            if (f.lastModified() < old) QDir(f.absoluteFilePath()).removeRecursively();
        sampFiles_ = std::make_unique<QTemporaryDir>(base + QStringLiteral("/XXXXXX"));
        if (!sampFiles_->isValid()) {
            const QString why = sampFiles_->errorString();
            sampFiles_.reset();
            throw std::runtime_error(why.toStdString());
        }
    }
    return sampFiles_->path();
}

void MainWindow::sendImage(const QString& peer, const QString& name) {
    const auto failed = [this](const QString& why) { QMessageBox::warning(this, tr("Send Image"), why); };
    QString path = fileAsShown(imageView_->frame());
    int images = 1;
    const remote::Target* target = remote_->displayedTarget();
    const QString title = target ? QString::fromStdString(target->name) : QString();
    // ds9 (8.8) takes a URL's %20 for part of the name, so what it gets is
    // called something that needs none: a link to the file, or a copy.
    if (path.isEmpty() || fileUrlOf(path).contains(QLatin1Char('%'))) {
        try {
            QString plain = title.left(80);
            for (QChar& c : plain)
                if (c.unicode() > 127 || (!c.isLetterOrNumber() && c != QLatin1Char('-') && c != QLatin1Char('.')))
                    c = QLatin1Char('_');
            const QString file = QStringLiteral("%1/%2-%3").arg(sampFolder(), plain.isEmpty() ? QStringLiteral("image") : plain).arg(++sampSent_);
            bool linked = false;
#ifndef Q_OS_WIN   // there, QFile::link makes a shortcut
            const QString link = file + (path.endsWith(QLatin1String(".gz")) ? QLatin1String(".fits.gz") : QLatin1String(".fits"));
            linked = !path.isEmpty() && QFile::link(path, link);
            if (linked) path = link;
#endif
            if (!linked) {
                path = file + QStringLiteral(".fits");
                images = saveImageData(path, /*shownOnly=*/true);
            }
        } catch (const std::exception& e) {
            return failed(QString::fromLocal8Bit(e.what()));
        }
    }
    const QVariantMap parameters{{QStringLiteral("url"), fileUrlOf(path)},
                                 {QStringLiteral("image-id"), fileUrlOf(path)},
                                 {QStringLiteral("name"), title}};
    const QString to = peer.isEmpty() ? tr("all programs") : name;
    const auto done = [this, to, images, failed](const QString& error) {
        statusBar()->clearMessage();
        if (!error.isEmpty()) return failed(tr("%1 did not take the image: %2").arg(to, error));
        QString message = tr("Sent the image to %1").arg(to);
        if (images > 1) message = tr("Sent %n images in one file to %1; many programs show only the first", "", images).arg(to);
        statusBar()->showMessage(message, 8000);
    };
    statusBar()->showMessage(tr("Sending the image to %1…").arg(to));
    if (peer.isEmpty()) samp_->sendAll(kLoadImage, parameters, done);
    else samp_->send(peer, kLoadImage, parameters, done);
}

void MainWindow::sendSkyPosition() {
    ui::CanvasView* canvas = imageView_->canvas();
    const QPointF at = cursorAt_ && cursorView_ == imageView_ ? *cursorAt_ : canvas->viewRect().center();
    const auto sky = imageView_->world().skyAt(at.x(), at.y(), imageView_->plane());
    if (!sky) {
        statusBar()->showMessage(tr("No position sent: there is no RA and Dec (J2000) here"), 8000);
        return;
    }
    const QString ra = QString::number(sky->first, 'f', 8), dec = QString::number(sky->second, 'f', 8);
    samp_->sendAll(kPointAt, {{QStringLiteral("ra"), ra}, {QStringLiteral("dec"), dec}}, [this, ra, dec](const QString& error) {
        statusBar()->showMessage(error.isEmpty() ? tr("Sent the position RA %1°, Dec %2°").arg(ra, dec)
                                                 : tr("Position not sent: %1").arg(error),
                                 8000);
    });
}

} // namespace fv::app
