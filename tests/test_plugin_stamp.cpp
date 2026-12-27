// PluginManager loads a plugin built against this FVoyager, and refuses one
// built against another, or that does not say, before any of its code runs.
// The argument is the folder of the three plugins built from stamp_plugin.cpp.

#include "testing.h"

#include "fv/core/BuildInfo.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/plugin/PluginHost.h"
#include "fv/ui/plugin/PluginManager.h"

#include <QApplication>
#include <QFileInfo>

#include <map>

using namespace fv;

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    if (argc < 2) return 2;
    const QString dir = QString::fromLocal8Bit(argv[1]);

    test::run("plugin stamps", [&] {
        ui::ImageView view;
        ui::PluginHost host(&view, ui::PluginHost::Backend{});
        ui::PluginManager manager(host);
        manager.loadAll({dir});
        std::map<QString, ui::PluginInfo> plugins;
        for (const ui::PluginInfo& p : manager.plugins()) plugins[QFileInfo(p.path).completeBaseName()] = p;
        FV_CHECK(plugins.size() == 3);

        const ui::PluginInfo& same = plugins["test_stamp_this"];
        FV_CHECK(same.loaded);
        FV_CHECK(same.error.isEmpty());

        // Both versions, and both interfaces: the versions can be equal.
        const QString version = QString::fromStdString(fv::version());
        const ui::PluginInfo& other = plugins["test_stamp_other"];
        std::cout << other.error.toStdString() << "\n";
        FV_CHECK(!other.loaded);
        FV_CHECK(other.id == "stamp");   // still known, for the list of plugins
        for (const QString& part : {QStringLiteral("9.8.7"), QStringLiteral("0123456789ab"), version,
                                    QStringLiteral(FV_PLUGIN_INTERFACE)})
            FV_CHECK(other.error.contains(part));

        const ui::PluginInfo& none = plugins["test_stamp_none"];
        std::cout << none.error.toStdString() << "\n";
        FV_CHECK(!none.loaded);
        FV_CHECK(none.error.contains("does not say"));
        FV_CHECK(none.error.contains(version));

        // One library was loaded, the others were only read.
        FV_CHECK(qEnvironmentVariableIntValue("FV_TEST_STAMP_LOADED") == 1);
        FV_CHECK(qEnvironmentVariableIntValue("FV_TEST_STAMP_INITIALIZED") == 1);
    });
    return test::report();
}
