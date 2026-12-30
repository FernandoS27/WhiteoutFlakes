#include "io/ow/ow_game_program.h"

#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_files.h"
#include "io/ow/ow_material.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/ow/parser.h>

#include <algorithm>
#include <array>
#include <cstdio>

namespace whiteout::flakes::io {

namespace ow = ::whiteout::models::ow;

namespace {

/// ShaderProgram::permutation of a vertex program for vertices that follow bones.
constexpr u32 kSkinned = 1;

/// @p group's vertex program like its main one but for the bones.
const ow::ShaderProgram* SkinnedVertex(const ow::ShaderGroup& group) {
    const ow::ShaderProgram* plain = group.mainVertex();
    const auto found = std::ranges::find_if(group.programs, [&](const ow::ShaderProgram& p) {
        return plain && !p.pixel && p.pass == plain->pass && p.permutation == kSkinned;
    });
    return found != group.programs.end() ? &*found : nullptr;
}

} // namespace

OwGameProgram::Pass OwGameProgram::pass() const {
    // One that blends or is lit by itself gives a colour, and one that multiplies
    // what is behind a second; the G-buffer takes four values. A decal can be lit
    // by itself too (Moira's `made_my_night` arms).
    if (pixel.signature.outputs.size() < 4)
        return Pass::Forward;
    return (flags & ow::ShaderGroup::kDecal) != 0 ? Pass::Decal : Pass::Solid;
}

bool OwGameProgram::lit() const {
    // Some say nothing and read them: hair the probes, a backdrop, which is solid, a
    // cube of the light around.
    constexpr u32 kProbes = 43, kAround = 5;
    using Shape = ow::ShaderReflection::Shape;
    return (flags & ow::ShaderGroup::kLitItself) != 0 ||
           std::ranges::any_of(pixel.reads.textures, [&](const auto& t) {
               return t.reg == kProbes || (t.reg == kAround && t.shape == Shape::Cube);
           });
}

std::vector<std::shared_ptr<const OwGameMaterial>> OwAssetCache::GameMaterials(
    std::span<const std::shared_ptr<const OwMaterial>> materials) {
    std::vector<Guid> groups;
    for (const auto& m : materials)
        if (m && gamePrograms_.try_emplace(m->material.shaderGroup).second)
            groups.push_back(m->material.shaderGroup);
    if (provider_ && !groups.empty()) {
        constexpr usize kCodes = 3;
        std::vector<OwGameProgram> read(groups.size());
        std::vector<Guid> shaders(groups.size() * kCodes, 0), reflections(shaders.size(), 0);
        const auto codeAt = [&](usize i) -> OwGameCode& {
            OwGameProgram& p = read[i / kCodes];
            return i % kCodes == 0 ? p.pixel : i % kCodes == 1 ? p.vertex : p.skinned;
        };
        ow::Parser parser;
        OwReadFiles(*provider_, groups, [&](usize i, std::vector<u8>&& bytes) {
            const auto group = parser.parseShaderGroup(bytes);
            if (!group)
                return;
            read[i].group = groups[i];
            read[i].flags = group->flags;
            const std::array<const ow::ShaderProgram*, kCodes> codes{group->main(), group->mainVertex(),
                                                                     SkinnedVertex(*group)};
            for (usize c = 0; c < kCodes; ++c)
                if (codes[c]) {
                    shaders[i * kCodes + c] = codes[c]->shader;
                    reflections[i * kCodes + c] = codes[c]->reflection;
                }
        });
        std::vector<std::vector<u8>> files(shaders.size());
        OwReadFiles(*provider_, shaders,
                    [&](usize i, std::vector<u8>&& bytes) { files[i] = std::move(bytes); });
        OwReadFiles(*provider_, reflections, [&](usize i, std::vector<u8>&& bytes) {
            auto reads = parser.parseShaderReflection(bytes, files[i]);
            auto signature = parser.parseShaderSignature(files[i]);
            auto code = parser.parseShader(files[i]);
            if (reads && signature && code)
                codeAt(i) = {shaders[i], std::move(code->code), std::move(*reads), std::move(*signature)};
        });
        for (usize i = 0; i < groups.size(); ++i) {
            if (read[i].pixel && read[i].vertex)
                gamePrograms_[groups[i]] = std::make_shared<const OwGameProgram>(std::move(read[i]));
            else
                std::fprintf(stderr, "[ow] the programs of shader group %016llx cannot be read\n",
                             static_cast<unsigned long long>(groups[i]));
        }
    }
    std::vector<std::shared_ptr<const OwGameMaterial>> out(materials.size());
    for (usize i = 0; i < materials.size(); ++i)
        if (materials[i])
            if (auto program = gamePrograms_[materials[i]->material.shaderGroup])
                out[i] = std::make_shared<const OwGameMaterial>(
                    OwGameMaterial{materials[i], std::move(program)});
    return out;
}

} // namespace whiteout::flakes::io
