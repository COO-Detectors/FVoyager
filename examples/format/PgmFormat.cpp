#include "PgmFormat.h"

#include <fv/core/Error.h>

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {

/// The next number of the header, after white space and "# ..." lines.
std::size_t number(std::istream& in, const std::string& path) {
    while (std::isspace(in.peek()) || in.peek() == '#') {
        if (in.get() == '#')
            for (int c = in.get(); c != '\n' && c != EOF;) c = in.get();
    }
    std::size_t value = 0;
    if (!std::isdigit(in.peek()) || !(in >> value)) throw fv::Failure(path + ": the PGM header is damaged");
    return value;
}

/// An open file: one entry, the picture.
class PgmFile final : public fv::io::DataSource {
public:
    explicit PgmFile(const std::string& path) : path_(path) {
        std::ifstream in(path, std::ios::binary);
        if (!in || in.get() != 'P' || in.get() != '5') throw fv::Failure(path + ": not a binary PGM file");
        width_ = number(in, path);
        height_ = number(in, path);
        largest_ = number(in, path);
        in.get();   // a single white space, then the pixels
        dataStart_ = in.tellg();
        constexpr std::size_t kMost = 1000000;   // a side; also keeps the product below from overflowing
        if (width_ == 0 || height_ == 0 || width_ > kMost || height_ > kMost || largest_ == 0 || largest_ > 65535)
            throw fv::Failure(path + ": the PGM header is damaged");
        // Said now rather than when the pixels are read.
        if (std::filesystem::file_size(path) < static_cast<std::uintmax_t>(dataStart_) + bytes())
            throw fv::Failure(path + ": the file is cut off");

        fv::io::DataSourceEntry entry;
        entry.axes = {static_cast<long long>(width_), static_cast<long long>(height_)};   // x first
        entry.pixelType = wide() ? "uint16" : "uint8";
        entry.kindName = "picture";
        entries_.push_back(entry);
    }

    const std::string& path() const override { return path_; }
    std::string formatName() const override { return "PGM"; }
    const std::vector<fv::io::DataSourceEntry>& hdus() const override { return entries_; }

    fv::Metadata readHeader(int) override {
        fv::Metadata header;
        header.append({"FORMAT", "PGM (P5)", ""});
        header.append({"MAXVAL", std::to_string(largest_), "white"});
        return header;
    }

    std::shared_ptr<fv::ImageDocument> readImage(int) override {
        std::vector<unsigned char> data(bytes());
        std::ifstream in(path_, std::ios::binary);
        in.seekg(dataStart_);
        if (!in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size())))
            throw fv::Failure(path_ + ": cannot be read");

        dip::Image image({width_, height_}, 1, wide() ? dip::DT_UINT16 : dip::DT_UINT8);
        for (std::size_t y = 0; y < height_; ++y) {
            // The file starts at the top; FVoyager's row 0 is at the bottom.
            const std::size_t row = (height_ - 1 - y) * width_;
            for (std::size_t x = 0; x < width_; ++x) {
                const auto to = static_cast<std::ptrdiff_t>(x) * image.Stride(0) +
                                static_cast<std::ptrdiff_t>(y) * image.Stride(1);
                if (wide()) {   // the high byte first
                    const std::size_t i = 2 * (row + x);
                    static_cast<dip::uint16*>(image.Origin())[to] = static_cast<dip::uint16>(data[i] << 8 | data[i + 1]);
                } else {
                    static_cast<dip::uint8*>(image.Origin())[to] = data[row + x];
                }
            }
        }
        return std::make_shared<fv::ImageDocument>(std::move(image), readHeader(0), fv::Provenance{path_, -1, {}});
    }

private:
    bool wide() const { return largest_ > 255; }
    std::size_t bytes() const { return width_ * height_ * (wide() ? 2 : 1); }

    std::string path_;
    std::vector<fv::io::DataSourceEntry> entries_;
    std::size_t width_ = 0, height_ = 0, largest_ = 0;
    std::streamoff dataStart_ = 0;
};

} // namespace

fv::io::Match PgmFormat::match(const fv::io::Probe& probe) const {
    const std::string& start = probe.start;
    const bool known = start.size() > 2 && start.starts_with("P5") &&
                       (std::isspace(static_cast<unsigned char>(start[2])) || start[2] == '#');
    return known ? fv::io::Match::ByContent : fv::io::Match::No;
}

std::unique_ptr<fv::io::DataSource> PgmFormat::open(const std::string& path) const {
    return std::make_unique<PgmFile>(path);
}
