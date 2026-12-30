#pragma once
// Files as FVoyager shows them (docs/DESIGN.md §3, "Instrument profiles"):
// the entry or mosaic asked for, placed, labelled and corrected as the
// file's instrument profile says. Used wherever a file becomes a target.

#include "fv/core/Frame.h"
#include "fv/core/Profile.h"
#include "fv/core/ViewRecord.h"
#include "fv/core/export.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fv::io {
class DataSource;
}

namespace fv {

/// What was chosen by hand for one file.
struct FileChoices {
    std::optional<std::string> profile;   ///< a profile's id; empty: none; unset: the best match
    bool untrimmed = false;               ///< show the outputs whole (ProfileLayout::setTrimmed)
    bool valuesAsStored = false;          ///< leave out the profile's `[values]` expression
};

/// What loading a file needs besides the file. A copy can go to another
/// thread.
struct FV_CORE_EXPORT LoadContext {
    std::shared_ptr<const ProfileLibrary> profiles;   ///< null: none are used
    std::map<std::string, FileChoices> choices;       ///< by io::DataSource::path()

    /// Those of a file; the defaults if it has none.
    FileChoices choicesFor(const std::string& path) const;
};

/// What to load. The files are used, not kept.
struct LoadRequest {
    std::vector<io::DataSource*> files;    ///< at least one; the first one's profile is used
    std::optional<int> hdu;                ///< that entry alone; unset: every image as one mosaic
                                           ///  (one file with a single image: that one)
    io::DataSource* entryFile = nullptr;   ///< the file `hdu` is in; null: the first
    /// A large mosaic comes back placed from its headers, with its pixels
    /// still to read (PendingPixels, io::readPlannedLayers).
    bool plan = false;
};

struct LoadedFile {
    Frame frame;                             ///< empty for an entry without an image
    std::string file;                        ///< the entry's file, or the mosaic's first
    std::optional<int> hdu;                  ///< the entry; unset: a mosaic
    std::vector<std::string> mosaicFiles;    ///< every file, when there are several
    /// How it starts out: the profile's trims, turns, hidden layers and
    /// world coordinates. Nothing else is set.
    ViewRecord start;
    std::string name;                        ///< a name for it, from the file's
    ProfileUse profile;                      ///< what was used, and `notes`
};

/// Loads what `request` asks for. `notes` (UTF-8) gets what went
/// differently than the profile says, and why. Throws if there is no such
/// entry, nothing to show, or a file cannot be read.
FV_CORE_EXPORT LoadedFile loadFile(const LoadContext& context, const LoadRequest& request,
                                   std::vector<std::string>& notes);

/// A file's profile: the one chosen by hand, else the best match; null if
/// none, as for a saved mosaic (io::MosaicFile). `note` (if given) gets what should be said about the choice.
/// Lives as long as `context.profiles`.
FV_CORE_EXPORT const Profile* profileFor(const LoadContext& context, io::DataSource& file, std::string* note = nullptr);

/// The files of `file`'s exposure: itself first, then the others in its folder
/// that its profile's `[group]` puts with it (ProfileGroup::members, which
/// says what `readPrimary` is), in name order. Throws Failure saying why
/// (UTF-8) if there are no others.
FV_CORE_EXPORT std::vector<std::filesystem::path> exposureFiles(
    const LoadContext& context, io::DataSource& file,
    const std::function<std::optional<Metadata>(const std::filesystem::path&)>& readPrimary);

/// What profiles are matched against in `file`; its headers are kept in
/// `headers`, which the result points into.
FV_CORE_EXPORT ProfileMatchInput matchInput(io::DataSource& file, std::vector<Metadata>& headers);

/// The profile expression `frame`'s values went through; empty: none.
FV_CORE_EXPORT std::string appliedValues(const Frame& frame);

} // namespace fv
