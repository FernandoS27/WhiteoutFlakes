#include "install_builds.h"

#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace whiteout::flakes::io {

namespace {

/// The `|`-separated cells of a line.
std::vector<std::string_view> CellsOf(std::string_view line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
        line.remove_suffix(1);
    std::vector<std::string_view> out;
    for (usize at = 0; at <= line.size();) {
        const usize end = std::min(line.find('|', at), line.size());
        out.push_back(line.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

} // namespace

std::vector<InstallBuild> ReadBuildInfo(const std::string& directory) {
    std::ifstream in(FsPathFromUtf8(directory) / ".build.info");
    std::string header;
    if (!in || !std::getline(in, header))
        return {};
    // The first line names the columns, `Name!TYPE:length`.
    const std::vector<std::string_view> names = CellsOf(header);
    const auto column = [&](std::string_view name) {
        const auto it = std::find_if(names.begin(), names.end(),
                                     [&](std::string_view cell) { return cell.substr(0, cell.find('!')) == name; });
        return static_cast<usize>(it - names.begin());
    };
    const usize product = column("Product"), version = column("Version"), tags = column("Tags"),
                active = column("Active");
    std::vector<InstallBuild> out;
    for (std::string line; std::getline(in, line);) {
        const std::vector<std::string_view> cells = CellsOf(line);
        const auto cell = [&](usize i) { return i < cells.size() ? cells[i] : std::string_view(); };
        if (cells.size() < 2)
            continue;
        out.push_back({std::string(cell(product)), std::string(cell(version)), std::string(cell(tags)),
                       active == names.size() || cell(active) == "1"});
    }
    return out;
}

std::vector<InstallBuild> OpenableBuilds(const std::string& root) {
    if (root.empty())
        return {};
    std::vector<InstallBuild> out = ReadBuildInfo(root);
    if (out.empty())
        out = ReadBuildInfo(PathToUtf8((FsPathFromUtf8(root) / "..").lexically_normal()));
    std::erase_if(out, [](const InstallBuild& build) { return !build.active || build.product.empty(); });
    // A code opens the first row that has it.
    for (usize i = 0; i < out.size(); ++i)
        out.erase(std::remove_if(out.begin() + static_cast<std::ptrdiff_t>(i) + 1, out.end(),
                                 [&](const InstallBuild& later) { return later.product == out[i].product; }),
                  out.end());
    return out;
}

std::string BuildName(std::string_view product) {
    static constexpr std::pair<std::string_view, std::string_view> kNames[] = {
        {"wow", "Retail"},
        {"wowt", "PTR"},
        // A second test realm, installed beside the first in `_xptr_`.
        {"wowxptr", "XPTR"},
        {"wow_beta", "Beta"},
        {"wow_classic", "Classic"},
        {"wow_classic_ptr", "Classic PTR"},
        {"wow_classic_beta", "Classic Beta"},
        {"wow_classic_era", "Classic Era"},
        {"wow_classic_era_ptr", "Classic Era PTR"},
        {"wow_classic_era_beta", "Classic Era Beta"},
        {"w3", "Retail"},
        {"w3t", "PTR"},
        {"w3b", "Beta"},
        {"s2", "Retail"},
        {"s2t", "PTR"},
        {"s2b", "Beta"},
        {"hero", "Retail"},
        {"herot", "PTR"},
        {"d3", "Retail"},
        {"d3t", "PTR"},
        {"d3b", "Beta"},
        {"pro", "Retail"},
        {"prot", "PTR"},
    };
    for (const auto& [code, name] : kNames)
        if (code == product)
            return std::string(name);
    return std::string(product);
}

} // namespace whiteout::flakes::io
