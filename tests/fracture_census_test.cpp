// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// G-F3 (EDIT_MODE_FRACTURE_DESIGN.md §17): Warcraft III models broken at 16 and
// 100 pieces, each written as `.mdx` and read back. Hidden: it reads the
// install and the corpus, one path a line from FRACTURE_LIST.

#include <catch2/catch_test_macros.hpp>

#include "io/file_content_provider.h"
#include "io/wem/wem_export.h"

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/mdx/writer.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/fracture/fracture.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::models::wem;
namespace fr = whiteout::models::wem::geom::fracture;

namespace {

/// @p path as a document: a `war3.w3mod/` path the disk lacks is read from
/// the install, at the tier its folder names, as the ragdoll census reads.
std::optional<Document> ReadModel(const std::string& path,
                                  std::optional<flakes::io::FileContentProvider>& provider) {
    const std::size_t mod = path.find("war3.w3mod/");
    if (!std::filesystem::exists(path) && mod != std::string::npos) {
        std::string inside = path.substr(mod + 11);
        const bool hd = inside.rfind("_hd.w3mod/", 0) == 0;
        if (hd)
            inside = inside.substr(10);
        if (!provider) {
            provider.emplace();
            provider->SetGame(flakes::ProductId::Wc3);
            if (!provider->HasCasc())
                return std::nullopt;
        }
        provider->SetArtTier(hd ? flakes::Wc3ArtTier::Reforged : flakes::Wc3ArtTier::Classic);
        const std::optional<std::vector<u8>> bytes = provider->ReadFile(inside);
        if (!bytes || bytes->empty())
            return std::nullopt;
        Result<Document> converted =
            MdxConverter().importFromBytes(std::span<const u8>(bytes->data(), bytes->size()));
        if (!converted.ok())
            return std::nullopt;
        return std::move(*converted);
    }
    mdx::Parser parser;
    const mdx::Model source = parser.parse(path);
    Result<Document> converted = MdxConverter().fromMdx(source);
    if (!converted.ok())
        return std::nullopt;
    return std::move(*converted);
}

u32 Triangles(const Mesh& mesh) {
    u32 count = 0;
    for (u32 valence : mesh.faceSet().faceValence)
        count += valence - 2;
    return count;
}

/// @p document written as `.mdx`, as the export writes it: its geosets and
/// bones, or none when it fails.
std::optional<std::pair<u32, u32>> Exported(const Document& document, std::string& error) {
    flakes::io::MdxExportOptions options;
    options.profile = document.defaultProfile == ProfileId::Wc3Classic ? ProfileId::Wc3Classic
                                                                       : ProfileId::Wc3Reforged;
    const flakes::io::MdxExportResult exported = flakes::io::ConvertWemToMdx(document, options);
    if (!exported.ok()) {
        error = exported.error;
        return std::nullopt;
    }
    return std::make_pair(static_cast<u32>(exported.model->geosets.size()),
                          static_cast<u32>(exported.model->bones.size()));
}

bool Finite(const Mesh& mesh) {
    for (const Vector3f& p : mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            return false;
    return true;
}

} // namespace

TEST_CASE("G-F3 fracture census over Warcraft III models", "[.fracture-census]") {
    const char* list = std::getenv("FRACTURE_LIST");
    REQUIRE(list != nullptr);
    std::ifstream in(list);
    std::optional<flakes::io::FileContentProvider> provider;
    const std::filesystem::path scratch = std::filesystem::temp_directory_path() / "fracture_census";
    std::filesystem::create_directories(scratch);
    std::string path;
    u32 tried = 0, read = 0, failed = 0;
    while (std::getline(in, path)) {
        if (!path.empty() && path.back() == '\r')
            path.pop_back();
        if (path.empty() || path[0] == '#')
            continue;
        ++tried;
        std::optional<Document> source = ReadModel(path, provider);
        if (!source || source->models.empty()) {
            std::printf("%-70s unreadable\n", path.c_str());
            continue;
        }
        ++read;
        // The largest mesh it can break.
        const Model& model = source->models[0];
        u32 target = kInvalidIndex;
        u32 most = 0;
        for (u32 m = 0; m < model.meshes.size(); ++m) {
            const u32 n = Triangles(model.meshes[m]);
            if (n > most && fr::RefuseTarget(model, m) == fr::Refusal::None) {
                most = n;
                target = m;
            }
        }
        if (target == kInvalidIndex) {
            std::printf("%-70s no mesh to break\n", path.c_str());
            continue;
        }
        // What the model exports unbroken: a break adds no geoset by default.
        std::string error;
        const std::optional<std::pair<u32, u32>> whole = Exported(*source, error);
        for (u16 pieces : {u16(16), u16(100)}) {
            Document document = *source;
            fr::FractureSpec spec;
            spec.targets.push_back({target, pieces});
            const auto start = std::chrono::steady_clock::now();
            const fr::FractureResult result = fr::BreakModel(document, 0, spec);
            const f64 seconds =
                std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count();
            std::string trouble;
            if (!result.ok()) {
                trouble = std::string("refused: ") + fr::ToString(result.refusal);
            } else {
                for (const fr::FracturePiece& piece : result.pieces)
                    if (!(piece.volume > 0.0f || piece.area > 0.0f) || !std::isfinite(piece.volume))
                        trouble = "a piece has no volume";
                for (const Mesh& mesh : document.models[0].meshes)
                    if (!Finite(mesh))
                        trouble = "a position is not finite";
                if (result.failedFaces != 0)
                    trouble += " " + std::to_string(result.failedFaces) + " cell faces failed";
            }
            u32 geosets = 0, bones = 0;
            if (result.ok() && whole) {
                const std::optional<std::pair<u32, u32>> broken = Exported(document, error);
                if (!broken)
                    trouble += " export failed: " + error;
                else if (broken->first != whole->first)
                    trouble += " " + std::to_string(broken->first) + " geosets against " +
                               std::to_string(whole->first) + " unbroken";
            }
            if (result.ok()) {
                flakes::io::MdxExportOptions options;
                options.profile = document.defaultProfile == ProfileId::Wc3Classic ? ProfileId::Wc3Classic
                                                                                   : ProfileId::Wc3Reforged;
                const flakes::io::MdxExportResult exported = flakes::io::ConvertWemToMdx(document, options);
                if (!exported.ok()) {
                    trouble += " export failed: " + exported.error;
                } else {
                    const std::filesystem::path file = scratch / "census.mdx";
                    ::whiteout::mdx::Writer().write(file.string(), *exported.model);
                    mdx::Parser parser;
                    const mdx::Model back = parser.parse(file.string());
                    geosets = static_cast<u32>(back.geosets.size());
                    bones = static_cast<u32>(back.bones.size());
                    if (geosets != exported.model->geosets.size() || bones != exported.model->bones.size())
                        trouble += " read back " + std::to_string(geosets) + " geosets, " +
                                   std::to_string(bones) + " bones";
                }
            }
            if (!trouble.empty())
                ++failed;
            std::printf("%-70s %6u tris  %3u asked  %3zu pieces  %+6d tris  %.3f s  %u geosets %u bones%s%s\n",
                        path.c_str(), most, pieces, result.pieces.size(),
                        static_cast<int>(result.trianglesAfter) - static_cast<int>(result.trianglesBefore),
                        seconds, geosets, bones, trouble.empty() ? "" : "  ", trouble.c_str());
        }
    }
    std::printf("tried %u, read %u, failed %u\n", tried, read, failed);
    CHECK(failed == 0);
}
