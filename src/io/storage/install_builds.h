#pragma once

// ============================================================================
// What an install's `.build.info` lists. One install directory can hold several
// builds of its game (retail, the PTR, World of Warcraft's Classic ones) over
// one shared `Data/`: a row each, told apart by their product codes.
// ============================================================================

#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

struct InstallBuild {
    std::string product; ///< `wow`, `w3t`: what CascOpenKey::productCode takes. Diablo's rows have none.
    std::string version;
    std::string tags;
    bool active = true;
};

/// Every row of the `.build.info` in @p directory, in its order; none without one.
std::vector<InstallBuild> ReadBuildInfo(const std::string& directory);

/// The builds of the install at @p root, or at its parent for its `Data/`, that
/// can be opened by their code. The first is the one an empty code opens.
std::vector<InstallBuild> OpenableBuilds(const std::string& root);

/// What a build is called: "PTR", "Classic Era". The code itself for one not
/// known here. Not translated: it is part of the paths a user keeps.
std::string BuildName(std::string_view product);

} // namespace whiteout::flakes::io
