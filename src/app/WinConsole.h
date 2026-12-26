#pragma once

namespace fv::app {

/// Windows: fvoyager.exe is a GUI program, which starts without a console.
/// If it was started from one, this sends stdout and stderr there, so that
/// --version, --help and messages show. Streams that were redirected (to a
/// file or a pipe) are left alone.
void attachParentConsole();

} // namespace fv::app
