#include "fv/core/io/FormatPlugins.h"

#include "../Text.h"
#include "fv/core/BuildInfo.h"
#include "fv/core/Error.h"
#include "fv/core/QtPath.h"
#include "fv/core/io/FormatPlugin.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QtGlobal>

#ifndef FV_CORE_STATIC_DEFINE
#include <QLibrary>
#include <QPluginLoader>
#endif

#include <algorithm>
#include <exception>
#include <utility>

namespace fv::io {

FormatPlugin::~FormatPlugin() = default;

namespace {

bool namedAs(const FormatPluginInfo& info, const Probe& probe) {
    for (const FileType& type : info.fileTypes)
        for (const std::string& ending : type.extensions)
            if (type.folder == probe.isFolder && probe.endsWith(ending)) return true;
    return false;
}

void warn(const FormatPluginInfo& info) {
    qWarning("FVoyager: format plugin %s not loaded: %s", qUtf8Printable(toQString(info.path)), info.error.c_str());
}

#ifndef FV_CORE_STATIC_DEFINE
/// A value fv_stamp_plugin() (cmake/FVoyagerPlugin.cmake) had moc put in the
/// metadata; moc makes an array of it. Empty if there is none.
QString stamp(const QJsonObject& metaData, const char* key) {
    return metaData.value(QLatin1String(key)).toArray().at(0).toString();
}

/// Why a plugin was not built against this FVoyager; empty if it was.
QString buildMismatch(const QJsonObject& metaData) {
    const QString version = QString::fromStdString(fv::version());
    const QString expected = QStringLiteral(FV_FORMAT_INTERFACE);
    const QString built = stamp(metaData, "fvoyagerInterface");
    if (built == expected) return {};
    if (built.isEmpty())
        return QStringLiteral("does not say which FVoyager it was built for, this is %1 (format interface %2); "
                              "rebuild it with fv_add_format_plugin()")
            .arg(version, expected);
    return QStringLiteral("built for FVoyager %1 (format interface %2), this is %3 (format interface %4); "
                          "rebuild the plugin")
        .arg(stamp(metaData, "fvoyagerVersion"), built, version, expected);
}

/// What the library at `path` says of itself; `error` if it cannot be used.
FormatPluginInfo described(const QString& path) {
    FormatPluginInfo info;
    info.path = toPath(path);
    const QJsonObject meta = QPluginLoader(path).metaData();
    const QJsonObject data = meta.value(QLatin1String("MetaData")).toObject();
    const auto text = [&data](const char* key) { return data.value(QLatin1String(key)).toString().toStdString(); };
    info.id = text("id");
    info.name = text("name").empty() ? info.id : text("name");
    info.version = text("version");
    info.description = text("description");
    for (const QJsonValue& value : data.value(QLatin1String("fileTypes")).toArray()) {
        const QJsonObject object = value.toObject();
        FileType type{object.value(QLatin1String("title")).toString(QString::fromStdString(info.name)).toStdString(), {}};
        for (const QJsonValue& ending : object.value(QLatin1String("extensions")).toArray())
            if (const std::string e = fv::detail::lower(ending.toString().toStdString()); e.size() > 1 && e[0] == '.')
                type.extensions.push_back(e);
        type.folder = object.value(QLatin1String("folder")).toBool();
        if (type.folder || !type.extensions.empty()) info.fileTypes.push_back(std::move(type));
    }

    const QString iid = meta.value(QLatin1String("IID")).toString();
    const int api = data.value(QLatin1String("apiVersion")).toInt(-1);
    if (meta.isEmpty()) info.error = "not a Qt plugin";
    else if (iid != QStringLiteral(FV_FORMAT_PLUGIN_IID))
        info.error = "not a format plugin (interface " + iid.toStdString() + ")";
    else if (api != kFormatPluginApiVersion)
        info.error = "built for format plugin API " + std::to_string(api) + ", this FVoyager has " +
                     std::to_string(kFormatPluginApiVersion);
    else if (const QString mismatch = buildMismatch(meta); !mismatch.isEmpty()) info.error = mismatch.toStdString();
    else if (info.id.empty()) info.error = "no \"id\" in its metadata";
    return info;
}
#endif

} // namespace

/// Stands for a plugin in the registry, and loads it when first needed.
class FormatPlugins::Format final : public DataFormat {
public:
    explicit Format(FormatPluginInfo info) : info_(std::move(info)) {}

    std::string name() const override { return info_.name; }
    std::vector<FileType> fileTypes() const override { return info_.fileTypes; }

    Match match(const Probe& probe) const override {
        const FormatPlugin* p = plugin();
        if (!p) return namedAs(info_, probe) ? Match::ByName : Match::No;   // so that open() says why
        try {
            return p->match(probe);
        } catch (const std::exception& e) {   // must not keep other formats from the file
            qWarning("FVoyager: format plugin %s failed to look at %s: %s", info_.id.c_str(), probe.path.c_str(), e.what());
            return Match::No;
        }
    }

    std::unique_ptr<DataSource> open(const std::string& path) const override {
        const FormatPlugin* p = plugin();
        if (!p)
            throw Failure(path + " looks like a file for the format plugin \"" + info_.name + "\" (" +
                          QDir::toNativeSeparators(toQString(info_.path)).toStdString() +
                          "), which cannot be used: " + info().error);
        std::unique_ptr<DataSource> source = p->open(path);
        if (!source) throw Failure("the format plugin \"" + info_.name + "\" did not open " + path);
        return source;
    }

    /// Loads the library if that was not tried yet.
    FormatPluginInfo info() const {
        plugin();
        const std::lock_guard<std::mutex> guard(mutex_);
        FormatPluginInfo out = info_;
        out.loaded = plugin_ != nullptr;
        out.error = error_.empty() ? info_.error : error_;
        return out;
    }

private:
    const FormatPlugin* plugin() const {
        const std::lock_guard<std::mutex> guard(mutex_);   // others wait until it is loaded
        if (tried_ || !info_.error.empty()) return plugin_;
        tried_ = true;
#ifndef FV_CORE_STATIC_DEFINE
        // One instance per library for the process; it is never unloaded.
        QPluginLoader loader(toQString(info_.path));
        QObject* instance = loader.instance();
        plugin_ = qobject_cast<FormatPlugin*>(instance);
        if (!instance) error_ = loader.errorString().toStdString();
        else if (!plugin_) error_ = "does not implement fv::io::FormatPlugin";
        if (!plugin_) {
            FormatPluginInfo failed = info_;
            failed.error = error_;
            warn(failed);
        }
#endif
        return plugin_;
    }

    const FormatPluginInfo info_;
    mutable std::mutex mutex_;
    mutable bool tried_ = false;                    // guarded by `mutex_`, as are the next two
    mutable const FormatPlugin* plugin_ = nullptr;
    mutable std::string error_;                     // from loading it
};

FormatPlugins& FormatPlugins::shared() {
    static FormatPlugins* plugins = new FormatPlugins(FormatRegistry::shared());   // never destroyed, as the registry
    return *plugins;
}

FormatPlugins::FormatPlugins(FormatRegistry& registry) : registry_(registry) {}
FormatPlugins::~FormatPlugins() = default;

void FormatPlugins::add(const std::vector<std::filesystem::path>& folders) {
#ifndef FV_CORE_STATIC_DEFINE
    const std::lock_guard<std::mutex> guard(mutex_);
    const auto usable = [this](const std::string& id) {
        return std::any_of(found_.begin(), found_.end(), [&](const Found& f) { return f.format && f.info.id == id; });
    };
    const std::size_t before = found_.size();
    for (const std::filesystem::path& folder : folders) {
        const QDir dir(QDir(toQString(folder)).filePath(QStringLiteral("formats")));
        for (const QFileInfo& file : dir.entryInfoList(QDir::Files, QDir::Name)) {
            if (!QLibrary::isLibrary(file.fileName())) continue;
            Found found{described(file.absoluteFilePath()), nullptr};
            if (found.info.error.empty() && usable(found.info.id)) {
                found.info.error = "a format plugin with id \"" + found.info.id + "\" was found already";
            } else if (found.info.error.empty()) {
                auto format = std::make_shared<Format>(found.info);
                try {
                    registry_.add(format);
                    found.format = std::move(format);
                } catch (const InvalidInput& e) {   // the name is taken
                    found.info.error = e.what();
                }
            }
            if (!found.info.error.empty()) warn(found.info);
            found_.push_back(std::move(found));
        }
    }
    // Those that cannot be used, once it is known that no other copy can:
    // they say so when one of their files is opened.
    for (std::size_t i = before; i < found_.size(); ++i) {
        const FormatPluginInfo& info = found_[i].info;
        if (found_[i].format || info.id.empty() || info.fileTypes.empty() || usable(info.id)) continue;
        try {
            registry_.add(std::make_shared<Format>(info));
        } catch (const InvalidInput&) {
            // Another refused copy, or a name that is taken: that one speaks.
        }
    }
#else
    (void)folders;
#endif
}

std::vector<FormatPluginInfo> FormatPlugins::list() const {
    const std::lock_guard<std::mutex> guard(mutex_);
    std::vector<FormatPluginInfo> out;
    for (const Found& found : found_) out.push_back(found.format ? found.format->info() : found.info);
    return out;
}

} // namespace fv::io
