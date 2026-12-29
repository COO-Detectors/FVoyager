#pragma once
// std::filesystem paths to and from QString: through UTF-16 on Windows, and
// in the file system's encoding (QFile::encodeName) elsewhere.

#include <QByteArray>
#include <QFile>
#include <QString>

#include <filesystem>

namespace fv {

inline std::filesystem::path toPath(const QString& path) {
#ifdef _WIN32
    return std::filesystem::path(path.toStdWString());
#else
    return std::filesystem::path(QFile::encodeName(path).toStdString());
#endif
}

inline QString toQString(const std::filesystem::path& path) {
#ifdef _WIN32
    return QString::fromStdWString(path.wstring());
#else
    return QFile::decodeName(QByteArray::fromStdString(path.string()));
#endif
}

} // namespace fv
