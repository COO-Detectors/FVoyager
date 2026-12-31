#include "format_plugin.h"

#include "fv/core/Error.h"

#include <QByteArray>
#include <QtGlobal>

#include <filesystem>
#include <vector>

namespace {

// Runs as soon as the library is loaded, before the plugin is asked for.
const bool counted = qputenv("FV_TEST_FORMAT_LOADED", QByteArray::number(qEnvironmentVariableIntValue("FV_TEST_FORMAT_LOADED") + 1));

class LabFile final : public fv::io::DataSource {
public:
    explicit LabFile(std::string path) : path_(std::move(path)) {
        fv::io::DataSourceEntry entry;
        entry.axes = {3, 2};
        entry.pixelType = "uint8";
        entries_.push_back(entry);
    }
    const std::string& path() const override { return path_; }
    std::string formatName() const override { return "Lab"; }
    const std::vector<fv::io::DataSourceEntry>& hdus() const override { return entries_; }
    fv::Metadata readHeader(int) override { return {}; }
    std::shared_ptr<fv::ImageDocument> readImage(int) override {
        dip::Image image({3, 2}, 1, dip::DT_UINT8);
        image.Fill(7);
        return std::make_shared<fv::ImageDocument>(std::move(image));
    }

private:
    std::string path_;
    std::vector<fv::io::DataSourceEntry> entries_;
};

} // namespace

fv::io::Match LabFormat::match(const fv::io::Probe& probe) const {
    if (probe.isFolder)
        return std::filesystem::exists(std::filesystem::path(probe.path) / "lab.txt") ? fv::io::Match::ByContent : fv::io::Match::No;
    if (probe.start.starts_with("BAD!")) throw std::runtime_error("cannot look at this");
    if (probe.start.starts_with("LAB1")) return fv::io::Match::ByContent;
    return counted && probe.endsWith(".lab") ? fv::io::Match::ByName : fv::io::Match::No;
}

std::unique_ptr<fv::io::DataSource> LabFormat::open(const std::string& path) const {
    if (path.find("empty") != std::string::npos) return nullptr;
    if (path.find("broken") != std::string::npos) throw fv::Failure("the lab file is broken");
    return std::make_unique<LabFile>(path);
}
