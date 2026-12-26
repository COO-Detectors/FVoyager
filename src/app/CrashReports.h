#pragma once

// The viewer's side of crash reports (docs/DESIGN.md §10, Crash reports):
// the user's answer (reports.send) decides whether fv::reporting runs.

#include <QString>

class QWidget;

namespace fv::app {

/// Whether this build can send crash reports; if not, nothing asks about
/// or shows them.
bool crashReportsAvailable();
/// What a report holds and does not, for the question and the settings.
QString crashReportsExplained();
/// Starts or stops the reports as reports.send says now.
void applyCrashReports();
/// Asks once whether to send reports, unless answered, and saves the
/// answer. Closed without an answer, it asks again at the next start.
void askAboutCrashReports(QWidget* parent);

} // namespace fv::app
