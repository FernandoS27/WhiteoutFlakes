#include "io/wem/wem_import.h"
#include "io/wem/interchange_import.h"

#include "io/mdx_model_adapter.h"
#include "io/wem/reference_paths.h"
#include "io/worker_pool.h"
#include "whiteout/flakes/util/path_utf8.h"

#if WDX_ENABLE_M2
#include "io/m2/m2_model_adapter.h"
#endif
#if WDX_ENABLE_M3
#include "io/m3/m3_model_adapter.h"
#endif
#if WDX_ENABLE_D3
#include <whiteout/models/wem/d3_converter.h>
#include "io/d3/d3_model_adapter.h"
#include "io/d3/d3_sno_cache.h"
#endif

#include <whiteout/models/gltf/parser.h>
#include <whiteout/models/wem/anim/stage_bake.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/meshes/remove.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/soft_bake.h>
#include <whiteout/models/wem/physics/soft_region.h>
#include <whiteout/models/wem/retarget.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <utility>
#include <variant>

namespace whiteout::flakes::io {

namespace {

/// The `.m2` header version the block records, or the parser's own default.
/// `M2Converter::fromM2` puts it on the set because `m2::Model` does not carry
/// one — the parser consumes it and keeps nothing.
u32 M2VersionOf(const wem::Model& model, wem::ProfileId profile) {
    if (const wem::ProfileMaterialSet* set = model.setFor(profile))
        return static_cast<u32>(set->native.value("sourceVersion", 274));
    return 274;
}

/// The `MODL` version the view converts at: the one Export writes, so the file
/// drawn while editing is the file written (EDIT_MODE_SC2_PROFILE_PLAN.md P17).
/// A source's own version is not kept: v30+ reads as Heroes, and a StarCraft II
/// export is pinned to 29 whatever it was read at.
u32 M3VersionOf(const wem::Model&, wem::ProfileId profile) {
    return M3VersionForWemProfile(profile);
}

/// Give a texture MDX cannot name the one key the host can still resolve.
///
/// MDX addresses a texture by file name and by nothing else, so a document that
/// addresses its own by ID — a Diablo III SNO, a World of Warcraft fileDataID —
/// converts to a model of empty names, and an empty name stages a 4x4
/// placeholder per slot. That is a white Barbarian on a Warcraft III grid.
///
/// `#<id>` is the host's spelling of "resolve this by id" — the same key
/// `D3ModelAdapter` and `M2ModelAdapter` hand out and `ModelLoader` turns back
/// into a `ContentRef::FromFileId`. A real `.mdx` on disk could not use it, and
/// that is fine: this model is never written, and the alternative is no
/// reference at all.
///
/// `toMdx` writes one MDX texture per document texture in order, so the index
/// is the join.
void NameIdTextures(const wem::Document& document, ::whiteout::mdx::Model& out) {
    for (usize i = 0; i < out.textures.size() && i < document.textures.size(); ++i) {
        if (!out.textures[i].fileName.empty())
            continue;
        const wem::TextureRef& ref = document.textures[i];
        if (const auto* sno = std::get_if<wem::TextureSnoId>(&ref.key))
            out.textures[i].fileName = "#" + std::to_string(sno->id);
        else if (const auto* fileId = std::get_if<wem::TextureFileDataId>(&ref.key))
            out.textures[i].fileName = "#" + std::to_string(fileId->value);
    }
}

} // namespace

bool LooksLikeWem(std::span<const ::whiteout::u8> data) {
    return wem::IsWemFile(data);
}

std::shared_ptr<WemDocument> ParseWemDocument(std::span<const ::whiteout::u8> data,
                                              std::string name, std::string* why) {
    if (!LooksLikeWem(data)) {
        if (why)
            *why = "not a WEM file of a version this build reads";
        return nullptr;
    }

    wem::Parser parser;
    std::optional<wem::Document> parsed = parser.parse(data);
    if (!parsed) {
        if (why) {
            const std::vector<wem::Diagnostic> errors =
                parser.diagnostics().bySeverity(wem::Severity::Error);
            *why = errors.empty() ? "the file could not be read" : errors.front().message;
        }
        return nullptr;
    }

    auto out = std::make_shared<WemDocument>();
    out->document = std::move(*parsed);
    out->diagnostics = parser.diagnostics();
    out->name = std::move(name);
    // The chunks this build did not understand ride back out on the document
    // (§11.4), so a read-edit-write round trip preserves them by doing nothing.
    // The parser hands them over separately; putting them where the writer
    // looks is this one line.
    if (out->document.unknownChunks.empty() && !parser.unknownChunks().empty())
        out->document.unknownChunks = parser.unknownChunks();
    SanitizeReferences(out->document.references);
    return out;
}

std::shared_ptr<WemDocument> ParseWemFile(const std::filesystem::path& path, std::string* why) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return nullptr;
    std::vector<::whiteout::u8> bytes((std::istreambuf_iterator<char>(file)),
                                      std::istreambuf_iterator<char>());
    if (bytes.empty()) {
        if (why)
            *why = "the file is empty";
        return nullptr;
    }
    std::shared_ptr<WemDocument> document = ParseWemDocument(bytes, PathToUtf8(path.filename()), why);
    if (document)
        ResolveReferenceImages(document->document.references, path.parent_path());
    return document;
}

// ---- glTF -------------------------------------------------------------------

bool LooksLikeGlb(std::span<const ::whiteout::u8> data) {
    return ::whiteout::models::gltf::Parser::LooksLikeGlb(data);
}

bool LooksLikeGltfPath(const std::filesystem::path& path) {
    std::string ext = PathToUtf8(path.extension());
    for (char& c : ext)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".gltf" || ext == ".glb";
}

// No siblings to read; embedded images still reach the cache
// (interchange_import.h).
std::shared_ptr<WemDocument> ParseGltfDocument(std::span<const ::whiteout::u8> data,
                                               std::string name) {
    return ParseGltfDocument(data, std::move(name), SiblingReader{});
}

std::shared_ptr<WemDocument> ParseGltfFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return nullptr;
    std::vector<::whiteout::u8> bytes((std::istreambuf_iterator<char>(file)),
                                      std::istreambuf_iterator<char>());
    if (bytes.empty())
        return nullptr;
    return ParseGltfDocument(bytes, PathToUtf8(path.filename()), FolderReader(path.parent_path()));
}

std::string DescribeWemDiagnostics(const wem::Diagnostics& diagnostics, usize maxLines) {
    if (diagnostics.empty())
        return {};
    std::string out;
    usize drawn = 0;
    for (const wem::Diagnostic& entry : diagnostics.all()) {
        if (drawn >= maxLines) {
            out += "  ... and " + std::to_string(diagnostics.size() - drawn) + " more\n";
            break;
        }
        out += "  [";
        out += wem::ToString(entry.severity);
        out += "] ";
        out += wem::ToString(entry.code);
        out += ": ";
        out += entry.message;
        out += '\n';
        ++drawn;
    }
    return out;
}

namespace {

/// A World of Warcraft skin profile, and a Diablo III appearance's geoset
/// array, as the import keys them on each section (§8.1); the first section's
/// answers for its mesh.
constexpr const char* kSkinProfileKey = "m2SkinProfile";
constexpr const char* kGeoSetKey = "d3GeoSet";

const wem::NativeBag* SetBagOf(const wem::Mesh& mesh) {
    return mesh.sections.empty() ? nullptr : &mesh.sections.front().native;
}

} // namespace

bool CrossesTo(const wem::Mesh& mesh, wem::ProfileId target, u32 skinProfile) {
    const wem::NativeBag* bag = SetBagOf(mesh);
    if (bag == nullptr)
        return true;
    if (target != wem::ProfileId::Wow) {
        const wem::NativeBag::Entry* profile = bag->find(kSkinProfileKey);
        if (profile != nullptr && profile->value != static_cast<i64>(skinProfile))
            return false;
    }
    if (target != wem::ProfileId::Diablo3 && bag->value(kGeoSetKey, 0) != 0)
        return false;
    return true;
}

u32 KeepOneSet(wem::Document& document, wem::ProfileId target, u32 skinProfile,
               wem::Diagnostics& out) {
    u32 removed = 0;
    for (u32 m = 0; m < document.models.size(); ++m) {
        const wem::Model& model = document.models[m];
        // The profile asked for, or the model's lowest when it has none of it:
        // a count past the end is a typo, and an empty model its worst answer.
        u32 chosen = skinProfile;
        bool present = false;
        i64 lowest = -1;
        for (const wem::Mesh& mesh : model.meshes) {
            const wem::NativeBag* bag = SetBagOf(mesh);
            const wem::NativeBag::Entry* key = bag ? bag->find(kSkinProfileKey) : nullptr;
            if (key == nullptr)
                continue;
            present = present || key->value == static_cast<i64>(skinProfile);
            lowest = lowest < 0 ? key->value : std::min(lowest, key->value);
        }
        if (!present && lowest >= 0 && target != wem::ProfileId::Wow) {
            chosen = static_cast<u32>(lowest);
            out.warn(wem::DiagCode::SkinProfileNotCarried,
                     "model '" + model.name + "' has no skin profile " +
                         std::to_string(skinProfile) + "; profile " + std::to_string(chosen) +
                         " was written instead",
                     wem::ElementRef(wem::ElementKind::Document, m), target);
        }
        std::vector<u8> drop(model.meshes.size(), 0);
        for (std::size_t i = 0; i < model.meshes.size(); ++i)
            drop[i] = CrossesTo(model.meshes[i], target, chosen) ? 0 : 1;
        const u32 count = wem::RemoveMeshes(document, m, drop, out);
        if (count != 0) {
            out.info(wem::DiagCode::SkinProfileNotCarried,
                     std::to_string(count) + " mesh(es) of '" + document.models[m].name +
                         "' belong to another skin profile or geoset set and were not carried; " +
                         wem::Profile(target).displayName + " draws every mesh it is given",
                     wem::ElementRef(wem::ElementKind::Document, m), target);
        }
        removed += count;
    }
    return removed;
}

WemStagingResult StageWemDocument(const wem::Document& source, wem::ProfileId profile,
                                  wem::Document& scratch, const WemStagingOptions& options) {
    WemStagingResult result;
    result.rescaled = 1.0f;

    // The copy is made only when something actually has to change. A document
    // is large — every mesh's attribute layers are in it — and opening a file as
    // the profile it already carries should not pay for that.
    const wem::Document* staged = &source;
    const auto mutate = [&]() -> wem::Document& {
        if (staged != &scratch) {
            scratch = *staged;
            staged = &scratch;
        }
        return scratch;
    };

    if (!source.carries(profile)) {
        const wem::ProfileId from = WemDeriveSource(source, profile);
        if (from == wem::ProfileId::Count) {
            result.error = std::string("declares no profile to derive ") +
                           wem::Profile(profile).displayName + " from";
            return result;
        }
        wem::Document& document = mutate();
        document.declare(profile);
        const wem::DeriveResult derive = wem::DeriveProfile(document, from, profile);
        result.diagnostics.append(derive.diagnostics);
        if (!derive.ok) {
            result.error = std::string("could not be derived as ") +
                           wem::Profile(profile).displayName + " from " +
                           wem::Profile(from).displayName;
            return result;
        }
        // A copy between two profiles of one shading approximated nothing.
        result.derived = !wem::SameShading(from, profile);
    }

    // The rig convention, which a converter only WARNS about (§10.5): restating
    // a skeleton edits the document, and a read of one may not do that
    // silently. Nothing else in the host ran it, so a Diablo III or StarCraft
    // II document — both `ExplicitBind` — reached `toMdx` with pivots composed
    // from its rest chain and node tracks still keyed against the bind frame
    // those pivots just replaced, which poses the skeleton at neither.
    const wem::RigConvention wantedRig = wem::Profile(profile).rig;
    const bool restateRig =
        std::any_of(staged->models.begin(), staged->models.end(), [wantedRig](const wem::Model& m) {
            return !m.nodes.empty() && m.nodes.rig != wantedRig;
        });
    if (restateRig) {
        const wem::SkeletonRetargetResult rig = wem::RetargetSkeleton(mutate(), profile);
        result.diagnostics.append(rig.diagnostics);
        if (!rig.ok) {
            result.error =
                std::string("could not be restated as a ") + wem::ToString(wantedRig) + " rig";
            return result;
        }
    }

    // Before the rescale, so the numbers the rescale reports are the numbers
    // that were written. One skin profile, and one geoset array, cross into a
    // game that draws every mesh it is given; the copy is made only when
    // something has to go.
    if (options.oneSet) {
        const bool any =
            std::any_of(staged->models.begin(), staged->models.end(), [&](const wem::Model& m) {
                return std::any_of(m.meshes.begin(), m.meshes.end(), [&](const wem::Mesh& mesh) {
                    return !CrossesTo(mesh, profile, options.skinProfile);
                });
            });
        if (any)
            KeepOneSet(mutate(), profile, options.skinProfile, result.diagnostics);
    }

    // Last, so the retarget above measures its residual in the units the model
    // was authored in — and because a uniform scale commutes with everything
    // either step does, which is what makes the order a matter of reporting
    // rather than of correctness.
    if (options.rescale != 1.0f) {
        // A move speed in the units the target game states one in.
        const f32 speed = options.rescale * wem::MoveSpeedUnitsBetween(source.defaultProfile, profile);
        const wem::RescaleResult rescale = wem::RescaleDocument(mutate(), options.rescale, speed);
        result.diagnostics.append(rescale.diagnostics);
        if (!rescale.ok) {
            result.error = "could not be rescaled";
            return result;
        }
        result.rescaled = options.rescale;
    }

    result.document = staged;
    return result;
}

bool PlaysPoseStages(const wem::Document& document) {
    return std::any_of(document.models.begin(), document.models.end(), [](const wem::Model& model) {
        return std::any_of(model.poseStages.begin(), model.poseStages.end(),
                           [](const wem::PoseStage& s) { return s.enabled; });
    });
}

WemSourceResult BuildWemSource(const WemDocument& parsed, wem::ProfileId profile,
                               const std::filesystem::path& basePath, IContentProvider* provider,
                               D3SnoCache* d3Cache, const WemMdxOptions& mdx, bool oneSet) {
    WemSourceResult result;

    if (profile == wem::ProfileId::Count)
        profile = DefaultWemProfile(parsed.document);
    if (profile == wem::ProfileId::Count) {
        result.error = "'" + parsed.name + "' carries no profile this build can open";
        return result;
    }
    if (!WemProfileOpenable(profile)) {
        result.error = std::string("cannot open as ") + wem::Profile(profile).displayName + ": " +
                       WemProfileUnsupportedReason(profile);
        return result;
    }
    if (parsed.document.models.empty()) {
        result.error = "'" + parsed.name + "' holds no model";
        return result;
    }

    result.profile = profile;
    result.product = ProductForWemProfile(profile);
    result.hd = WemProfileIsHd(profile);
    // The profiles the GEOMETRY and the texture keys belong to, which are not
    // necessarily the one being opened: the derive below restates a material
    // set and never touches a vertex or a key. The geometry is in the main
    // profile's units, which a move to another game restates; the texture keys
    // name the storage of the game the document was authored in, which no move
    // changes (`Document::assetSource`).
    result.assetProduct = ProductForWemProfile(parsed.document.assetSource());
    result.worldScale = wem::Profile(parsed.document.defaultProfile).sceneScale;

    // An open leaves the geometry in the units it was authored in and stamps
    // `worldScale` above; only a WRITTEN file has to be rescaled, which is what
    // the export path asks the staging for.
    // The pose stages as their export plays them, on a copy only when there
    // is one to bake.
    wem::Document baked;
    const bool bake = mdx.bakeStages && !mdx.baked && PlaysPoseStages(parsed.document);
    if (bake) {
        baked = parsed.document;
        wem::BakeStages(baked, profile, mdx.stageHooks, result.diagnostics);
    }
    wem::Document stagedDocument;
    WemStagingOptions staging;
    staging.oneSet = oneSet;
    const WemStagingResult staged =
        StageWemDocument(mdx.baked && mdx.bakeStages ? *mdx.baked
                         : bake                      ? baked
                                                     : parsed.document,
                         profile, stagedDocument, staging);
    result.diagnostics.append(staged.diagnostics);
    if (!staged.ok()) {
        result.error = "'" + parsed.name + "' " + staged.error;
        return result;
    }
    result.derived = staged.derived;
    // Reforged reads roughness and metalness from one packed map, which an
    // interchange file states as factors and unpacked maps (FBX_OBJ_DESIGN §6).
    // A derive always staged a copy of its own, so there is one to change.
    if (staged.derived && result.hd && parsed.document.defaultProfile == wem::ProfileId::Generic &&
        staged.document == &stagedDocument) {
        // First: what the two after it look at are then maps they can read.
        RestateOverwatchMaps(stagedDocument, profile, provider, result.diagnostics);
        DropHeightNormals(stagedDocument, profile, provider, result.diagnostics);
        SynthesizeOrm(stagedDocument, profile, provider, result.diagnostics);
        RestateOrms(stagedDocument, profile, provider, result.diagnostics);
    }
    const wem::Document* source = staged.document;
    // A viewed file plays what an export would (soft design §12): its soft
    // bodies' lumps as bones, a baked clip's lump tracks as their keys. Edit
    // Mode's host skins them itself, on the document's own nodes.
    wem::Document expanded;
    if (mdx.expandSoft && wem::CarriesSoft(*source)) {
        expanded = *source;
        wem::ExpandSoftToBones(expanded, profile, result.diagnostics);
        wem::DropSoftForProfile(expanded, profile, result.diagnostics);
        source = &expanded;
    }

    // One converter per format, chosen by the profile's `formatId` — the same
    // join `ConverterRegistry::findForProfile` makes, spelled out because each
    // arm needs its own typed entry point and its own adapter.
    const wem::ProfileDesc& desc = wem::Profile(profile);
    // Every openable profile names a format; `WemProfileOpenable` refuses the
    // one that does not (`Generic`), because a converter refuses a profile it
    // does not serve and `MdxConverter` serves the two WC3 ids by name.
    const std::string formatId = desc.formatId ? desc.formatId : "";

    if (formatId == "mdx") {
        // At the version a file is written at. Nothing parses this model, so it
        // has to arrive in the shape a reader would have put it in: from v1100
        // `toMdx` writes a Reforged material as the one HD layer with six
        // sub-textures, which `Parser::upgradeMaterials` makes of an older file.
        wem::MdxConverter converter;
        const bool moved = !source->models.empty() && (!source->models.front().physics.cloths.empty() ||
                                                       !source->models.front().physics.soft.empty());
        std::shared_ptr<wem::MdxExportMap> map;
        if (mdx.liveGeometry || moved)
            map = std::make_shared<wem::MdxExportMap>();
        wem::Result<::whiteout::mdx::Model> converted =
            converter.toMdx(*source, profile, MdxVersionForWemProfile(profile), mdx.skinAs,
                            mdx.secondUvSet, map.get(), SharedWorkerPool().get());
        result.diagnostics.append(converted.diagnostics);
        if (!converted.ok()) {
            result.error = "converting '" + parsed.name + "' to a Warcraft III model failed";
            return result;
        }
        ::whiteout::mdx::Model model = converted.take();
        NameIdTextures(*source, model);
        auto adapter = std::make_shared<MdxModelAdapter>(std::move(model), basePath, provider);
        adapter->SetModelPath(parsed.path);
        if (parsed.document.defaultProfile == wem::ProfileId::Generic)
            adapter->ReadMapsBySlot();
        // A cloth's drawn faces are moved by the editor's host, which rewrites
        // their geosets (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §9.2); so are a
        // soft body's (EDIT_MODE_SOFTBODY_DESIGN.md §10).
        if (moved) {
            const wem::Model& front = source->models.front();
            const std::vector<std::vector<u8>> soft = wem::SoftSections(front);
            std::vector<i32> deformable;
            for (u32 m = 0; m < front.meshes.size() && m < map->geosetsOfMesh.size(); ++m)
                for (u32 s = 0; s < front.meshes[m].sections.size() && s < map->geosetsOfMesh[m].size(); ++s)
                    if (wem::hasFlag(front.meshes[m].sections[s].flags, wem::SectionFlags::ClothInfluenced) ||
                        (m < soft.size() && s < soft[m].size() && soft[m][s] != 0))
                        deformable.push_back(static_cast<i32>(map->geosetsOfMesh[m][s]));
            adapter->SetDeformableGeosets(std::move(deformable));
        }
        // The map of the conversion drawn, as the `.m3`'s below.
        if (mdx.liveGeometry)
            adapter->SetDrawnMap(std::move(map));
        result.source = std::move(adapter);
        return result;
    }

#if WDX_ENABLE_M2
    if (formatId == "m2") {
        wem::M2Converter converter;
        wem::Result<::whiteout::m2::Model> converted =
            converter.toM2(*source, profile, M2VersionOf(source->models.front(), profile));
        result.diagnostics.append(converted.diagnostics);
        if (!converted.ok()) {
            result.error = "converting '" + parsed.name + "' to a World of Warcraft model failed";
            return result;
        }
        result.source = std::make_shared<M2ModelAdapter>(converted.take());
        return result;
    }
#endif

#if WDX_ENABLE_M3
    if (formatId == "m3") {
        wem::M3Converter converter;
        auto map = std::make_shared<wem::M3ExportMap>();
        // As the `.m3` export writes a Warcraft III model's: its effects'
        // nodes are bones, which the StarCraft twins a set crossed hang off.
        wem::M3ExportSettings settings;
        settings.effectNodeBones = wem::IsWc3(source->assetSource());
        wem::Result<::whiteout::m3::Model> converted =
            converter.toM3(*source, profile, M3VersionOf(source->models.front(), profile), settings, map.get());
        result.diagnostics.append(converted.diagnostics);
        if (!converted.ok()) {
            result.error = "converting '" + parsed.name + "' to a StarCraft II model failed";
            return result;
        }
        // The map of the conversion drawn, so an editor's crossings are this
        // file's by construction (EDIT_MODE_SC2_PROFILE_PLAN.md P11).
        auto adapter = std::make_shared<M3ModelAdapter>(converted.take());
        adapter->SetDrawnMap(map);
        adapter->SetLiveGeometry(mdx.liveGeometry);
        result.m3Map = std::move(map);
        result.source = std::move(adapter);
        return result;
    }
#endif

#if WDX_ENABLE_D3
    if (formatId == "d3") {
        // The only arm that needs somewhere to put what it built. A
        // `D3ModelAdapter` reads its appearance, and later every `.ani` a tag
        // names, through a `D3SnoCache` — so the converted assets are adopted
        // into one rather than handed over directly, and the adapter's own
        // lazy-clip path then works unchanged.
        if (d3Cache == nullptr) {
            result.error = "opening a Diablo III model needs the scene's SNO cache";
            return result;
        }
        wem::D3Converter converter;
        wem::D3ExportOptions options;
        wem::Result<wem::D3AppearanceExport> converted = converter.toAppearance(*source, options);
        result.diagnostics.append(converted.diagnostics);
        if (!converted.ok()) {
            result.error = "converting '" + parsed.name + "' to a Diablo III model failed";
            return result;
        }

        const u32 look = converted.value->look;
        std::vector<u8> hidden = std::move(converted.value->hidden);
        // A `.wem` that carries no appearance id -- one derived from another
        // profile -- still needs one the cache can key on, and a negative id is
        // no id at all.
        i32 appearanceSno = converted.value->appearance.dwSnoId;
        if (appearanceSno <= 0) {
            appearanceSno = wem::d3SyntheticAppearanceId;
            converted.value->appearance.dwSnoId = appearanceSno;
        }
        auto appearance =
            d3Cache->AdoptAppearance(appearanceSno, std::move(converted.value->appearance));
        auto adapter = std::make_shared<D3ModelAdapter>(appearance, look);

        // The dressing, all three parts of it. None is in a `.app` — which
        // armour draws, which look each piece resolves under and what it is
        // dyed are equipment state the engine applies — so the document's own
        // answers are re-applied here or every armour variant draws at once, in
        // the model's default look, undyed.
        if (!hidden.empty())
            adapter->SetGeosetHidden(std::move(hidden));
        if (!converted.value->looks.empty()) {
            std::vector<u32> perGeoset = std::move(converted.value->looks);
            for (u32& entry : perGeoset) {
                if (entry == wem::kInvalidIndex)
                    entry = look;
            }
            adapter->SetGeosetLooks(std::move(perGeoset));
        }
        if (!converted.value->dyes.empty())
            adapter->SetGeosetDyes(std::move(converted.value->dyes));

        wem::Result<wem::D3Converter::D3AnimExport> anims = converter.toAnimSet(*source, 0);
        result.diagnostics.append(anims.diagnostics);
        if (anims.ok() && !anims.value->anims.empty()) {
            for (::whiteout::sno::d3::native::Anim& anim : anims.value->anims) {
                const i32 sno = anim.dwSnoId;
                d3Cache->AdoptAnim(sno, std::move(anim));
            }
            i32 setSno = anims.value->animSet.dwSnoId;
            if (setSno <= 0) {
                setSno = wem::d3SyntheticAnimSetId;
                anims.value->animSet.dwSnoId = setSno;
            }
            auto set = d3Cache->AdoptAnimSet(setSno, std::move(anims.value->animSet));
            // Not lazy: every clip is already in memory, and the lazy path
            // exists to keep a browser from parsing 259 `.ani` files per cell.
            adapter->BindAnimations(*d3Cache, std::move(set), /*lazy=*/false);
        }

        result.source = std::move(adapter);
        return result;
    }
#else
    (void)d3Cache;
#endif

    // WemProfileOpenable already refused everything that reaches here, so this
    // is the "the two disagreed" branch rather than a user-visible path.
    result.error = std::string("no converter for format '") + formatId + "'";
    return result;
}

} // namespace whiteout::flakes::io
