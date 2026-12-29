#pragma once
// What plugins build their answers to remote methods from
// (PluginHost::addRemoteMethod): the JSON text and 1-D arrays.

#include "fv/core/remote/RemoteApi.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <string>
#include <vector>

namespace fv::ui {

inline std::string jsonText(const QJsonObject& json) {
    return QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();
}

/// A 1-D array of a reply. Images cannot be empty: no values are sent as one 0.
inline fv::remote::LayerData vectorArray(const std::string& name, const std::vector<double>& values) {
    dip::Image image({std::max<std::size_t>(values.size(), 1)}, 1, dip::DT_DFLOAT);
    if (values.empty()) static_cast<double*>(image.Origin())[0] = 0.0;
    std::copy(values.begin(), values.end(), static_cast<double*>(image.Origin()));
    return {name, image, {}, {}, {}};
}

/// Adds a 1-D array to a reply; empty ones are left out, and the Python
/// client fills them in.
inline void addArray(fv::remote::PluginResult& result, const std::string& name, const std::vector<double>& values) {
    if (!values.empty()) result.arrays.push_back(vectorArray(name, values));
}

} // namespace fv::ui
