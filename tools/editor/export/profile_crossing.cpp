#include "export/profile_crossing.h"

#include "edit/profile_edits.h"
#include "export/corn_effect_build.h"
#include "export/export_options.h"
#include "export/m3_export.h"
#include "export/pbr_encode.h"
#include "export/sc2_corn_build.h"
#include "export/wc3_to_sc2_export.h"
#include "io/wem/wem_profiles.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

bool CrossMaterialSet(wem::Document& document, wem::ProfileId profile, wem::ProfileId from,
                      const edit::CrossingChoices& choices, io::IContentProvider* provider,
                      const io::ReplaceableScene& replaceables, const std::filesystem::path& beside, wem::Diagnostics& report) {
    if (from == wem::ProfileId::Generic)
        return choices.textures && CrossPbrMaterials(document, profile, provider, beside.parent_path(), report);
    if (wem::IsWc3(profile)) {
        const Wc3SetCrossing crossed = CrossMaterialsToWc3(document, profile, provider,
                                                           beside.parent_path(), report, choices.textures);
        if (!crossed.ok) {
            report.warn(wem::DiagCode::Unspecified, crossed.error);
            return false;
        }
        std::printf("[viewer] %d baked map(s) written\n", crossed.written);
        if (!choices.particles || !wem::IsWc3Hd(profile) || !CarriesSc2Emitters(document))
            return true;
        if (beside.empty()) {
            report.warn(wem::DiagCode::LossyKindConversion, "the PopcornFX effects have no folder to go in");
            return true;
        }
        CornBuildContext context;
        context.outputDir = beside.parent_path();
        context.modelStem = io::PathToUtf8(beside.stem());
        // The sheets are baked beside the effects; a set's own maps are
        // the textures choice's.
        context.writeTexture = [](u32) { return true; };
        std::printf("[viewer] %u PopcornFX twin(s) made\n",
                    AddSc2CornTwins(document, profile, context, provider, report));
        return true;
    }
    Wc3ToSc2Options options;
    options.bake = choices.textures;
    options.replaceables = replaceables;
    const Sc2SetCrossing crossed =
        CrossMaterialsToSc2(document, profile, provider, beside.parent_path(), report, options);
    if (!crossed.ok) {
        report.warn(wem::DiagCode::Unspecified, crossed.error);
        return false;
    }
    std::printf("[viewer] %d material(s) restated, %d block(s), %d baked map(s) and %d video(s) written\n",
                crossed.restated, crossed.blocks, crossed.written, crossed.videos);
    Sc2EffectChoices effects;
    effects.emitters = choices.particles;
    effects.popcorn = choices.popcorn;
    effects.childModels = static_cast<ChildModels>(std::min<u8>(choices.childModels, 3));
    effects.eventObjects = static_cast<EventObjects>(std::min<u8>(choices.eventObjects, 2));
    effects.textures = choices.textures;
    effects.replaceables = replaceables;
    const Sc2EffectsCrossing made = CrossWc3EffectsToSc2(document, profile, provider,
                                                         beside.parent_path(), io::PathToUtf8(beside.stem()),
                                                         effects, report);
    std::printf("[viewer] %d emitter twin(s), %d PopcornFX fitted, %d written in, %d child model(s), %d map(s)\n",
                made.twins, made.popcorn, made.writtenIn, made.childFiles, made.maps);
    return true;
}

} // namespace whiteout::flakes
