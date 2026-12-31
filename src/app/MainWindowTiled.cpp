// The window's part in opening what is on Tiled servers (Tiled.h).

#include "MainWindow.h"

#include "AppConfig.h"
#include "Tiled.h"
#include "TiledPanel.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStatusBar>
#include <QVBoxLayout>

#include <algorithm>

namespace fv::app {

void MainWindow::setupTiled() {
    // Beside the settings, but not in them: people show those to others.
    const std::filesystem::path settings = appConfig().userFile();
    tiled_ = std::make_shared<tiled::Client>(settings.empty() ? settings : settings.parent_path() / "tiled-keys.json");
    io::FormatRegistry::shared().remove("Tiled");   // an earlier window's
    io::FormatRegistry::shared().add(tiled::format(tiled_));
    tiledPanel_->setClient(tiled_, [this](const QString& address, std::function<void()> retry) {
        return askForTiledKey({address}, std::move(retry));
    });
    connect(tiledPanel_, &TiledPanel::openRequested, this,
            [this](const QString& address, bool newTarget) { openFiles({address}, /*asMosaic=*/false, /*replace=*/!newTarget); });
}

bool MainWindow::askForTiledKey(const QStringList& paths, std::function<void()> retry) {
    const auto wanted = std::find_if(paths.begin(), paths.end(), [this](const QString& p) {
        return tiled::Address::is(p) && tiled_->wantsKey(tiled::Address::parse(p).origin);
    });
    if (wanted == paths.end()) return false;
    const tiled::Address address = tiled::Address::parse(*wanted);
    const QUrl origin = address.origin;
    const QString server = origin.toString();
    const QString name = QStringLiteral("tiledKey ") + server;
    if (auto* open = findChild<QDialog*>(name)) {   // one question for each server
        connect(open, &QDialog::accepted, this, std::move(retry));
        open->raise();
        return true;
    }
    auto* dialog = new QDialog(this);
    dialog->setObjectName(name);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("API Key for Tiled"));
    auto* layout = new QVBoxLayout(dialog);
    const bool had = !tiled_->keys().of(origin).isEmpty();
    auto* text = new QLabel((had ? tr("%1 does not accept the API key it was given.") : tr("%1 needs an API key.")).arg(server) +
                            (address.text().startsWith(QLatin1String("tiled+http:"))   // not this computer's own
                                 ? QStringLiteral("\n\n") + tr("The connection is not encrypted, so others on the way there could read the key.")
                                 : QString()));
    text->setTextFormat(Qt::PlainText);
    text->setWordWrap(true);
    layout->addWidget(text);
    auto* key = new QLineEdit;
    key->setObjectName(QStringLiteral("key"));
    key->setEchoMode(QLineEdit::Password);
    key->setPlaceholderText(tr("API key"));
    layout->addWidget(key);
    auto* remember = new QCheckBox(tr("&Remember it on this computer"));
    remember->setToolTip(tr("Kept in a file in your settings folder that only you can read, not encrypted"));
    layout->addWidget(remember);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    const auto entered = [key] { return key->text().trimmed().toUtf8(); };
    buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
    connect(key, &QLineEdit::textChanged, dialog,
            [buttons, entered] { buttons->button(QDialogButtonBox::Ok)->setEnabled(!entered().isEmpty()); });
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(dialog, &QDialog::accepted, this, [this, origin, entered, remember] {
        const QString error = tiled_->keys().set(origin, entered(), remember->isChecked());
        if (!error.isEmpty()) statusBar()->showMessage(tr("The API key was not saved: %1").arg(error), 10000);
    });
    connect(dialog, &QDialog::accepted, this, std::move(retry));
    dialog->open();
    return true;
}

} // namespace fv::app
