#include "CrashReports.h"

#include "AppConfig.h"

#include "fv/core/remote/InternalError.h"
#include "fv/reporting/CrashReporter.h"

#include <QCoreApplication>
#include <QMessageBox>
#include <QPushButton>

#include <iostream>
#include <string>

namespace fv::app {

namespace {

constexpr auto kProgram = fv::reporting::Program::Viewer;

QString tr(const char* text) { return QCoreApplication::translate("CrashReports", text); }

void answer(QWidget* parent, bool send) {
    const std::string error =
        appConfig().saveUser({{"reports.send", fv::config::Value(std::string(send ? "yes" : "no"))}});
    if (!error.empty())
        QMessageBox::warning(parent, tr("Settings Not Saved"),
                             tr("Your answer applies to this run but was not saved: %1")
                                 .arg(QString::fromStdString(error)));
    applyCrashReports();
}

} // namespace

bool crashReportsAvailable() { return fv::reporting::available(kProgram); }

QString crashReportsExplained() {
    return tr("A report says where in the program it failed, and the versions of FVoyager and of your system. It "
              "goes to FVoyager's developers through sentry.io. Your images, file names and settings are not sent. If "
              "FVoyager is installed in your home folder, the report shows that folder's name.");
}

void applyCrashReports() {
    if (!crashReportsAvailable()) return;
    if (appConfig().getString("reports.send") != "yes") {
        fv::remote::setInternalErrorHandler({});
        fv::reporting::stop();
        return;
    }
    if (fv::reporting::running()) return;
    if (!fv::reporting::start(kProgram)) {
        std::cerr << "fvoyager: crash reports could not start ("
                  << fv::reporting::databaseDirectory(kProgram).string() << ")\n";
        return;
    }
    // Requests that failed in this viewer, or in a server it asked.
    fv::remote::setInternalErrorHandler([](const fv::remote::InternalError& e) {
        fv::reporting::reportError({e.exception, e.message, e.request, e.version});
    });
}

void askAboutCrashReports(QWidget* parent) {
    if (!crashReportsAvailable() || appConfig().getString("reports.send") != "ask") return;
    auto* box = new QMessageBox(QMessageBox::Question, tr("Crash Reports"),
                                tr("Send a report to the developers when FVoyager crashes?"), QMessageBox::NoButton,
                                parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setInformativeText(crashReportsExplained() + QStringLiteral("\n\n") +
                            tr("You can change this at any time in File ▸ Settings."));
    const QPushButton* send = box->addButton(tr("Send Reports"), QMessageBox::AcceptRole);
    QPushButton* dont = box->addButton(tr("Don't Send"), QMessageBox::DestructiveRole);
    // Escape and the close button answer nothing.
    QPushButton* later = box->addButton(tr("Ask Later"), QMessageBox::RejectRole);
    box->setEscapeButton(later);
    box->setDefaultButton(later);
    QObject::connect(box, &QMessageBox::buttonClicked, parent, [parent, send, dont](QAbstractButton* clicked) {
        if (clicked == send) answer(parent, true);
        else if (clicked == dont) answer(parent, false);
    });
    box->open();
}

} // namespace fv::app
