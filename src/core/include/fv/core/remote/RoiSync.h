#pragma once

#include "fv/core/Region.h"
#include "fv/core/export.h"

#include <optional>
#include <string>
#include <vector>

/// Keeping the ROIs of a server's target, shown in a viewer, the same on both
/// sides (docs/DESIGN.md §12, "ROIs on a server's image"). ROIs are matched
/// by name; the order of a list does not matter.
namespace fv::remote {

class RemoteClient;

/// The same ROI: its shape, place and look, as the protocol carries them.
FV_CORE_EXPORT bool sameRoi(const Region& a, const Region& b);

struct RoiChanges {
    std::vector<Region> set;            ///< new or different
    std::vector<std::string> removed;
    bool empty() const { return set.empty() && removed.empty(); }
};

/// What turns the ROIs `from` into `to`.
FV_CORE_EXPORT RoiChanges roiChanges(const std::vector<Region>& from, const std::vector<Region>& to);

/// Both sides' ROIs in one list, given what both had when they last agreed
/// (`known`, unset: never). A change made on one side only is taken. If both
/// changed an ROI, `here` wins, except that a changed one is never deleted.
/// Two ROIs that got the same name on their own are both kept: the one from
/// `here` gets the next free "roiN".
FV_CORE_EXPORT std::vector<Region> mergedRois(const std::optional<std::vector<Region>>& known,
                                              const std::vector<Region>& here, const std::vector<Region>& there);

/// Merges `here` with the ROIs of `target` on the server, sends it what it
/// lacks and returns what it then has. Throws RemoteError; trying again with
/// the same `known` is then safe, whatever was sent.
FV_CORE_EXPORT std::vector<Region> exchangeRois(RemoteClient& client, const std::string& target,
                                                const std::optional<std::vector<Region>>& known,
                                                const std::vector<Region>& here);

} // namespace fv::remote
