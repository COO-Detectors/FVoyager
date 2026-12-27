#include "stamp_plugin.h"

#include <QtGlobal>

namespace {

// Runs as soon as the library is loaded, before the plugin is asked for.
const bool counted = qputenv("FV_TEST_STAMP_LOADED", QByteArray::number(qEnvironmentVariableIntValue("FV_TEST_STAMP_LOADED") + 1));

} // namespace

void StampPlugin::initialize(fv::ui::PluginHost&) { qputenv("FV_TEST_STAMP_INITIALIZED", counted ? "1" : "0"); }
