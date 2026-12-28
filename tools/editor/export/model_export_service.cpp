#include "export/model_export_service.h"

#include "documents/document_manager.h"
#include "documents/model_formats.h"
#include "documents/playback_controller.h"
#include "edit/anim_sample.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_scope.h"
#include "edit/edit_session.h"
#include "edit/profile_edits.h"
#include "export/export_clips.h"
#include "export/export_texture_set.h"
#include "export/mdx_save.h"
#include "export/gltf_export.h"
#include "export/fbx_export.h"
#include "export/interchange_export.h"
#include "export/obj_export.h"
#include "export/print/print_export.h"
#include "export/source_game.h"
#include "io/file_content_provider.h"
#include "io/mdx_model_adapter.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "export/m3_export.h"
#include "export/mdx_export.h"
#include "export/texture_io.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_template.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "whiteout/flakes/util/path_utf8.h"
#if WDX_ENABLE_M2
#include "io/m2/m2_model_adapter.h"
#include "io/wow/wmo_model_adapter.h"
#include "renderer/profiles/wow/m2_surface_table.h"
#endif
#if WDX_ENABLE_M3
#include "io/m3/m3_model_adapter.h"
#include "export/m3_save.h"
#include "export/m3a_export.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_model_adapter.h"
#endif
#if WDX_ENABLE_D4
#include "io/d4/d4_model_adapter.h"
#endif
#if WDX_ENABLE_D3
#include "io/d3/d3_model_adapter.h"
#endif

#include <whiteout/models/wem/physics/bake.h>
#if WDX_ENABLE_M2
#include <whiteout/models/m2/animation_names.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <unordered_set>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

// A cross-format write is lossy by construction; the list of what it cost is
// capped where a game model's hundreds of dropped keys would bury the rest.
constexpr usize kConversionDiagnosticLines = 400;

std::string Format(const char* format, ...) {
    va_list args;
    va_start(args, format);
    va_list count;
    va_copy(count, args);
    const int size = std::vsnprintf(nullptr, 0, format, count);
    va_end(count);
    std::string out(size > 0 ? static_cast<usize>(size) : 0, '\0');
    if (size > 0)
        std::vsnprintf(out.data(), out.size() + 1, format, args);
    va_end(args);
    return out;
}

ExportOutcome Refused(std::string reason) {
    ExportOutcome outcome;
    outcome.refused = true;
    outcome.error = reason;
    outcome.notes.push_back(std::move(reason));
    return outcome;
}

void Describe(ExportOutcome& outcome, const wem::Diagnostics& diagnostics, usize maxLines) {
    if (diagnostics.empty())
        return;
    outcome.diagnosticCount = diagnostics.size();
    outcome.diagnostics = io::DescribeWemDiagnostics(diagnostics, maxLines);
}

// The WEM export keeps the describer's own short default.
void Describe(ExportOutcome& outcome, const wem::Diagnostics& diagnostics) {
    if (diagnostics.empty())
        return;
    outcome.diagnosticCount = diagnostics.size();
    outcome.diagnostics = io::DescribeWemDiagnostics(diagnostics);
}

bool IsMdxSource(const model::Actor* actor) {
    return actor && dynamic_cast<const io::MdxModelAdapter*>(actor->animation.Source().get()) != nullptr;
}

#if WDX_ENABLE_M3
const io::M3ModelAdapter* M3SourceOf(const model::Actor* actor) {
    return actor && actor->animation.HasSource()
               ? dynamic_cast<const io::M3ModelAdapter*>(actor->animation.Source().get())
               : nullptr;
}
#endif

bool IsM3Source(const model::Actor* actor) {
#if WDX_ENABLE_M3
    return M3SourceOf(actor) != nullptr;
#else
    (void)actor;
    return false;
#endif
}

bool IsM2Source(const model::Actor* actor) {
#if WDX_ENABLE_M2
    return actor && actor->animation.HasSource() &&
           dynamic_cast<const io::M2ModelAdapter*>(actor->animation.Source().get()) != nullptr;
#else
    (void)actor;
    return false;
#endif
}

/// A folder of its own under the system's temporary one, removed with this.
class StagingFolder {
public:
    StagingFolder() {
        static std::atomic<u32> counter{0};
        std::error_code ec;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path(ec) /
                ("whiteout-commit-" + std::to_string(stamp) + "-" + std::to_string(counter++));
        ok_ = !ec && std::filesystem::create_directories(path_, ec) && !ec;
    }
    ~StagingFolder() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    StagingFolder(const StagingFolder&) = delete;
    StagingFolder& operator=(const StagingFolder&) = delete;

    bool Ok() const {
        return ok_;
    }
    const std::filesystem::path& Path() const {
        return path_;
    }

private:
    std::filesystem::path path_;
    bool ok_ = false;
};

/// Every occurrence of @p from in @p text replaced with @p to.
std::string ReplaceAll(std::string text, const std::string& from, const std::string& to) {
    if (from.empty())
        return text;
    for (usize at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
        text.replace(at, from.size(), to);
    return text;
}

/// A run that writes nothing and says why.
ExportRun RefusedRun(std::string reason) {
    return [reason = std::move(reason)](const ExportHooks&) { return Refused(reason); };
}

ExportRun FailedRun(std::string error) {
    return [error = std::move(error)](const ExportHooks&) {
        ExportOutcome outcome;
        outcome.error = error;
        return outcome;
    };
}

/// Where a commit stages its files: a folder whose root stands for the
/// archive's, made before the write so the write knows its path.
struct CommitPlan {
    std::shared_ptr<StagingFolder> staging;
    std::filesystem::path modelFile;
    std::string inArchive;
    ArchiveKind kind = ArchiveKind::Mpq;
    std::string error;
};

CommitPlan PlanCommit(const std::filesystem::path& archive, CommitGame game, const std::string& modelPath) {
    CommitPlan plan;
    const std::optional<ArchiveKind> kind = ArchiveKindOf(archive, game);
    if (!kind) {
        plan.error = "'" + io::PathToUtf8(archive.filename()) + "' is not an archive that game reads";
        return plan;
    }
    plan.kind = *kind;
    plan.inArchive = ArchivePath(modelPath);
    const std::filesystem::path leaf = io::FsPathFromUtf8(plan.inArchive).filename();
    if (plan.inArchive.empty() || leaf.empty()) {
        plan.error = "'" + modelPath + "' is not a path inside an archive";
        return plan;
    }
    plan.staging = std::make_shared<StagingFolder>();
    if (!plan.staging->Ok()) {
        plan.error = "could not make a staging folder under " + io::PathToUtf8(plan.staging->Path().parent_path());
        return plan;
    }
    plan.modelFile = plan.staging->Path() / leaf;
    return plan;
}

/// Everything @p plan's folder holds once @p outcome's write put the model in
/// it, committed to @p archive. @p importFlag is what a new import list entry
/// is flagged.
ExportOutcome CommitStaged(const CommitPlan& plan, const std::filesystem::path& archive, u8 importFlag,
                           ExportOutcome outcome) {
    if (!outcome.ok)
        return outcome;
    CommitRequest request;
    request.archive = archive;
    request.kind = plan.kind;
    request.files = CollectStagedFiles(plan.staging->Path(), plan.modelFile, plan.inArchive);
    request.importFlag = importFlag;
    const CommitReport report = CommitToArchive(request);

    // The export's own lines name the staging folder, which is gone by now.
    const std::string archiveName = io::PathToUtf8(archive);
    for (std::string& line : outcome.summary)
        line = ReplaceAll(std::move(line), io::PathToUtf8(plan.modelFile), archiveName + " > " + plan.inArchive);
    if (!report.ok) {
        outcome.ok = false;
        outcome.error = report.partial ? report.error : report.error + " (" + archiveName + " is unchanged)";
        return outcome;
    }
    outcome.summary.push_back(Format("Committed %zu file(s) to %s: %zu added, %zu replaced",
                                     request.files.size(), archiveName.c_str(), report.added.size(),
                                     report.replaced.size()));
    for (const std::string& path : report.added)
        outcome.summary.push_back("  added    " + path);
    for (const std::string& path : report.replaced)
        outcome.summary.push_back("  replaced " + path);
    if (report.imported != 0)
        outcome.summary.push_back(Format("%s: %zu import(s) listed%s", ImportListName(plan.kind), report.imported,
                                         report.importListCreated ? " (the list was created)" : ""));
    return outcome;
}

/// @p request written with @p hooks, said as the log says it.
ExportOutcome FinishMdx(MdxExportRequest request, const ExportHooks& hooks) {
    request.subject.progress = hooks.progress;
    request.subject.onHost = hooks.onHost;
    const MdxExportOptions& options = request.options;
    const std::filesystem::path outPath = request.subject.outPath;
    const MdxExportReport report = ExportModelAsMdx(request);
    ExportOutcome outcome;
    Describe(outcome, report.diagnostics, kConversionDiagnosticLines);
    if (!report.ok) {
        outcome.error = report.error;
        return outcome;
    }
    outcome.ok = true;
    outcome.summary.push_back(Format("Saved %s model, MDX v%u (from %s, %gx scale): %s",
                                     wem::Profile(options.profile).displayName,
                                     io::MdxVersionForWemProfile(options.profile), report.formatId.c_str(),
                                     static_cast<double>(report.scale), io::PathToUtf8(outPath).c_str()));
    if (options.textures)
        outcome.summary.push_back(Format("Textures: %d exported, %d skipped, %d failed, %d unused, %d the game's own",
                                         report.textures.exported, report.textures.skipped, report.textures.failed,
                                         report.textures.unused, report.textures.inGame));
    if (!report.lods.empty())
        outcome.summary.push_back(Format("Levels of detail: %s", report.lods.c_str()));
    if (!report.keys.empty())
        outcome.summary.push_back(Format("Keys: %s", report.keys.c_str()));
    return outcome;
}

ExportOutcome FinishM3(M3ExportRequest request, const ExportHooks& hooks) {
    request.subject.progress = hooks.progress;
    request.subject.onHost = hooks.onHost;
    const M3ExportOptions& options = request.options;
    const std::filesystem::path outPath = request.subject.outPath;
    const M3ExportReport report = ExportModelAsM3(request);
    ExportOutcome outcome;
    Describe(outcome, report.diagnostics, kConversionDiagnosticLines);
    if (!report.ok) {
        outcome.error = report.error;
        return outcome;
    }
    outcome.ok = true;
    outcome.summary.push_back(Format("Saved StarCraft II model (%s, %gx scale): %s", report.formatId.c_str(),
                                     static_cast<double>(report.scale), io::PathToUtf8(outPath).c_str()));
    // The editor's rules, said whether they hold or not: a file that breaks
    // one loads as nothing in the game's editor (EDIT_MODE_SC2_PROFILE_PLAN.md
    // S3.6).
    if (report.checks.empty())
        outcome.summary.push_back("Check: every rule of the game's editor holds");
    else
        outcome.summary.push_back(Format("Check: %zu rule(s) of the game's editor broken", report.checks.size()));
    for (const std::string& broken : report.checks)
        outcome.notes.push_back("check " + broken);
    if (report.particleRecords != 0 || report.ribbonRecords != 0 || report.cameraRecords != 0 ||
        report.hitTests != 0 || report.spawnedModels != 0 || report.inlinedModels != 0 ||
        report.eventSpawns != 0 || report.eventSplats != 0)
        outcome.summary.push_back(Format("Effects: %d PAR_ from emitters (%d model particles, %d attached models), "
                                         "%d RIB_, %d CAM_ aimed, %d hit tests (%d tight), %d child models written, "
                                         "%d written in, %d spawn and %d splat event(s) written in",
                                         report.particleRecords, report.modelParticles, report.attachedModels,
                                         report.ribbonRecords, report.cameraRecords, report.hitTests,
                                         report.tightHitTests, report.spawnedModels, report.inlinedModels, report.eventSpawns,
                                         report.eventSplats));
    // The PopcornFX effects: what each crosses, before the hundreds of
    // diagnostics that hold their ledgers.
    if (!report.cornEffects.empty()) {
        outcome.summary.push_back(Format(
            "PopcornFX: %d PAR_ and RIB_ from %zu effect(s), %d of %d drawn layers cross",
            report.cornRecords, report.cornEffects.size(), report.cornCrossed, report.cornDrawn));
        for (const std::string& line : report.cornEffects)
            outcome.summary.push_back("  " + line);
        // The ledger by loss: the diagnostics say each line, this what each costs.
        for (const corn_fit::CornLoss& loss : report.cornLosses)
            outcome.summary.push_back(Format("  %s on %zu layer(s): %s",
                                             loss.stops ? "stops" : "loses", loss.layers.size(),
                                             loss.loss.c_str()));
    }
    if (options.textures)
        outcome.summary.push_back(Format("Textures: %d exported, %d skipped, %d failed, %d unused, %d in War3 (Mod), "
                                         "%d the game's own",
                                         report.textures.exported, report.textures.skipped, report.textures.failed,
                                         report.textures.unused, report.textures.inWar3Mod, report.textures.inGame));
    if (!report.keys.empty())
        outcome.summary.push_back(Format("Keys: %s", report.keys.c_str()));
    return outcome;
}

#if WDX_ENABLE_M3
ExportOutcome FinishM3a(M3aExportRequest request, const ExportHooks& hooks) {
    request.subject.progress = hooks.progress;
    request.subject.onHost = hooks.onHost;
    const std::filesystem::path outPath = request.subject.outPath;
    const M3aExportReport report = ExportModelAsM3a(request);
    ExportOutcome outcome;
    Describe(outcome, report.diagnostics, kConversionDiagnosticLines);
    if (!report.ok) {
        outcome.error = report.error;
        return outcome;
    }
    outcome.ok = true;
    outcome.summary.push_back(Format("Saved %s animation file (%u sequence(s), %u bone key(s)): %s",
                                     wem::Profile(report.profile).displayName, report.sequences, report.trackKeys,
                                     io::PathToUtf8(outPath).c_str()));
    const M3aBoneReport& bones = report.bones;
    outcome.summary.push_back(Format("Bones: %u of the target's %u keyed as they are, %u solved for its "
                                     "skeleton, %u at rest",
                                     bones.copied, bones.targetBones, bones.rebuilt, bones.rest));
    if (!bones.dropped.empty()) {
        std::string names;
        for (const std::string& name : bones.dropped)
            names += (names.empty() ? "" : ", ") + name;
        outcome.notes.push_back(Format("%zu animated bone(s) the target has none of: %s", bones.dropped.size(),
                                       names.c_str()));
    }
    if (bones.unbound != 0)
        outcome.notes.push_back(Format("%u channel(s) the target states no animation id for, which no animation "
                                       "file can move",
                                       bones.unbound));
    if (bones.otherTracks != 0)
        outcome.summary.push_back(Format("Other tracks: %u (materials, lights, emitters) under their own ids",
                                         bones.otherTracks));
    if (!report.keys.empty())
        outcome.summary.push_back(Format("Keys: %s", report.keys.c_str()));
    return outcome;
}
#endif

// An `.m2` or a WMO: the World of Warcraft sources, which export alike.
bool IsWowSource(const model::Actor* actor) {
#if WDX_ENABLE_M2
    return IsM2Source(actor) || (actor && actor->animation.HasSource() &&
                                 dynamic_cast<const io::WmoModelAdapter*>(actor->animation.Source().get()));
#else
    (void)actor;
    return false;
#endif
}

bool IsD3Source(const model::Actor* actor) {
#if WDX_ENABLE_D3
    return actor && actor->animation.HasSource() &&
           dynamic_cast<const io::D3ModelAdapter*>(actor->animation.Source().get()) != nullptr;
#else
    (void)actor;
    return false;
#endif
}

bool IsD4Source(const model::Actor* actor) {
#if WDX_ENABLE_D4
    return actor && actor->animation.HasSource() &&
           dynamic_cast<const io::D4ModelAdapter*>(actor->animation.Source().get()) != nullptr;
#else
    (void)actor;
    return false;
#endif
}

/// Diablo IV's and Overwatch's, whose clips are sampled off the running model.
bool IsSampledSource(const model::Actor* actor) {
#if WDX_ENABLE_OVERWATCH
    if (actor && actor->animation.HasSource() &&
        dynamic_cast<const io::OwModelAdapter*>(actor->animation.Source().get()))
        return true;
#endif
    return IsD4Source(actor);
}

} // namespace

void LogOutcome(std::string_view operation, const ExportOutcome& outcome) {
    const std::string op(operation);
    for (const std::string& note : outcome.notes)
        std::fprintf(stderr, "[viewer] %s: %s\n", op.c_str(), note.c_str());
    if (outcome.refused)
        return;
    if (outcome.diagnosticCount != 0)
        std::fprintf(stderr, "[viewer] %s: %zu diagnostic(s)\n%s", op.c_str(), outcome.diagnosticCount,
                     outcome.diagnostics.c_str());
    if (!outcome.ok) {
        std::fprintf(stderr, "[viewer] %s FAILED: %s\n", op.c_str(), outcome.error.c_str());
        return;
    }
    for (const std::string& line : outcome.summary)
        std::printf("[viewer] %s\n", line.c_str());
}

ModelExportService::ModelExportService(renderer::RenderService& service, DocumentManager& documents,
                                       PlaybackController& playback, const EditService& edit)
    : service_(service), documents_(documents), playback_(playback), edit_(edit) {}

std::vector<u32> ModelExportService::SkinProfileTriangles() const {
    std::vector<u32> out;
    if (const wem::Document* held = HeldDocument()) {
        if (held->models.empty())
            return out;
        for (const wem::Mesh& mesh : held->models.front().meshes) {
            const i64 profile =
                mesh.sections.empty() ? -1 : mesh.sections[0].native.value("m2SkinProfile", -1);
            if (profile < 0)
                continue;
            if (out.size() <= static_cast<std::size_t>(profile))
                out.resize(static_cast<std::size_t>(profile) + 1, 0);
            for (const u32 corners : mesh.faceSet().faceValence)
                out[static_cast<std::size_t>(profile)] += corners > 2 ? corners - 2 : 0;
        }
        return out;
    }
#if WDX_ENABLE_M2
    // From a Preview there is no document yet: the counts come from the file.
    const model::Actor* actor = playback_.FocusActor();
    if (IsM2Source(actor)) {
        const auto* m2 = dynamic_cast<const io::M2ModelAdapter*>(actor->animation.Source().get());
        for (const whiteout::m2::SkinProfile& skin : m2->SourceModel().skinProfiles)
            out.push_back(static_cast<u32>(skin.indices.size() / 3));
    }
#endif
    return out;
}

u32 ModelExportService::ClothsAsBones() const {
    if (const wem::Document* held = HeldDocument()) {
        u32 count = 0;
        for (const wem::Model& model : held->models)
            for (const wem::Cloth& cloth : model.physics.cloths)
                count += wem::BakesFullDetail(cloth) ? 1u : 0u;
        return count;
    }
    [[maybe_unused]] const model::Actor* actor = playback_.FocusActor();
#if WDX_ENABLE_M3
    if (const io::M3ModelAdapter* m3 = M3SourceOf(actor))
        return static_cast<u32>(m3->SourceModel().clothPhysics.size());
#endif
#if WDX_ENABLE_D3
    if (auto* d3 = actor && actor->animation.HasSource()
                       ? dynamic_cast<io::D3ModelAdapter*>(actor->animation.Source().get())
                       : nullptr)
        return static_cast<u32>(d3->GetClothOverlays().size());
#endif
    return 0;
}

u32 ModelExportService::SoftClips() const {
    const wem::Document* held = HeldDocument();
    return held ? static_cast<u32>(wem::UnbakedSoftClips(*held).size()) : 0u;
}

u32 ModelExportService::PhysicsClips() const {
    if (const wem::Document* held = HeldDocument())
        return static_cast<u32>(wem::UnbakedPhysicsClips(*held).size());
    const model::Actor* actor = playback_.FocusActor();
    // From a Preview there is no document yet, and an `.m3` switches its
    // bodies and cloths clip by clip, a Diablo III actor collapses where its
    // animations say: the model converted as its export converts it, and read
    // by the rule.
#if WDX_ENABLE_M3 || WDX_ENABLE_D3
    const auto converted = [&](renderer::model::IModelSource& source) {
        io::WemExportOptions options;
        if (const wem::ProfileId game = documents_.ActiveState().sourceGame; game != wem::ProfileId::Count)
            options.m3Profile = game;
        const io::WemExportResult result =
            io::ExportModelToWem(source, service_.Scene().ActiveContentProvider(), options);
        return result.ok() && result.document ? static_cast<u32>(wem::UnbakedPhysicsClips(*result.document).size())
                                              : 0u;
    };
#endif
#if WDX_ENABLE_M3
    if (const io::M3ModelAdapter* m3 = M3SourceOf(actor)) {
        if (m3->SourceModel().rigidBodies.empty() && m3->SourceModel().clothPhysics.empty())
            return 0;
        return converted(*dynamic_cast<renderer::model::IModelSource*>(actor->animation.Source().get()));
    }
#endif
#if WDX_ENABLE_D3
    if (auto* d3 = actor && actor->animation.HasSource()
                       ? dynamic_cast<io::D3ModelAdapter*>(actor->animation.Source().get())
                       : nullptr) {
        return d3->HasPhysicsRig() || !d3->GetClothOverlays().empty() ? converted(*d3) : 0u;
    }
#endif
#if WDX_ENABLE_OVERWATCH
    // Its cloth moves in every clip, and is in none of them.
    if (const auto* ow = actor && actor->animation.HasSource()
                             ? dynamic_cast<const io::OwModelAdapter*>(actor->animation.Source().get())
                             : nullptr)
        return ow->HasCloth() && ow->Animation() ? static_cast<u32>(ow->GetSequences().size()) : 0u;
#endif
#if WDX_ENABLE_D4
    if (const auto* d4 = actor && actor->animation.HasSource()
                             ? dynamic_cast<const io::D4ModelAdapter*>(actor->animation.Source().get())
                             : nullptr)
        return d4->HasLivePhysics() && d4->Animation() ? static_cast<u32>(d4->GetSequences().size()) : 0u;
#endif
#if WDX_ENABLE_M2
    // From a Preview there is no document yet: what the import will make of
    // the file (`m2_physics::Import`), a rig running from creation in every
    // clip once a dynamic body has a shape to fall with.
    if (!IsM2Source(actor))
        return 0;
    const auto* m2 = dynamic_cast<const io::M2ModelAdapter*>(actor->animation.Source().get());
    const ::whiteout::m2::Model& source = m2->SourceModel();
    if (!source.physics || source.physics->version > 6)
        return 0;
    const auto& bodies = source.physics->bodies;
    const bool moves = std::any_of(bodies.begin(), bodies.end(), [&](const ::whiteout::m2::PhysicsBody& body) {
        return body.type == ::whiteout::m2::PhysicsBodyType::Dynamic && body.shapeCount > 0 &&
               body.boneIndex < source.bones.size();
    });
    return moves ? static_cast<u32>(source.sequences.size() + m2->ParentSequencesPlayed().size()) : 0u;
#else
    (void)actor;
    return 0;
#endif
}

std::optional<ExportClipList> ModelExportService::ExportClips() const {
    if (const wem::Document* held = HeldDocument()) {
        const bool wow = std::any_of(held->clips.begin(), held->clips.end(), [](const wem::Clip& clip) {
            return clip.native.find("animationId") != nullptr;
        });
        if (!wow && SourceGameOf(*held) == SourceGame::Other)
            return std::nullopt;
        ExportClipList list;
        list.clips = ClipsOf(*held);
        list.physics.assign(held->clips.size(), false);
        for (const u32 clip : wem::UnbakedPhysicsClips(*held))
            list.physics[clip] = true;
        return list;
    }
    const model::Actor* actor = playback_.FocusActor();
    if (IsSampledSource(actor)) {
        const auto* source = dynamic_cast<const renderer::model::IModelSource*>(actor->animation.Source().get());
        ExportClipList list;
        list.clips.defaultProfile = wem::ProfileId::Generic;
        list.clips.clips = io::LiveClipHeads(*source);
        if (list.clips.clips.empty())
            return std::nullopt;
        list.physics.assign(list.clips.clips.size(), PhysicsClips() != 0);
        list.starts = StartingClips(list.clips);
        return list;
    }
#if WDX_ENABLE_M2
    // From a Preview there is no document yet: the clips the import will make,
    // a sequence each in `M2WithParentClips`' order, named and keyed as it
    // makes them. The global loops after them are never listed.
    if (!IsM2Source(actor))
        return std::nullopt;
    const auto* m2 = dynamic_cast<const io::M2ModelAdapter*>(actor->animation.Source().get());
    const ::whiteout::m2::Model& source = m2->SourceModel();
    ExportClipList list;
    list.clips.defaultProfile = wem::ProfileId::Wow;
    const auto add = [&](const ::whiteout::m2::Sequence& sequence) {
        wem::Clip clip;
        clip.name = ::whiteout::m2::sequenceName(sequence.id, sequence.variationIndex);
        clip.duration = static_cast<f32>(sequence.duration) / 1000.0f;
        clip.looping = !::whiteout::m2::hasFlag(sequence.flags, ::whiteout::m2::SequenceFlag::PlaysOnce);
        clip.readRule = wem::ReadRule::Wow;
        clip.native.set("animationId", static_cast<i64>(sequence.id));
        clip.native.set("variationIndex", static_cast<i64>(sequence.variationIndex));
        list.clips.clips.push_back(std::move(clip));
    };
    for (const ::whiteout::m2::Sequence& sequence : source.sequences)
        add(sequence);
    if (source.parentSkeleton)
        for (const u32 p : m2->ParentSequencesPlayed())
            if (p < source.parentSkeleton->sequences.size())
                add(source.parentSkeleton->sequences[p]);
    list.physics.assign(list.clips.clips.size(), PhysicsClips() != 0);
    return list;
#else
    return std::nullopt;
#endif
}

ExportStart ModelExportService::Start() const {
    ExportStart start;
    if (HeldDocument() || !IsSampledSource(playback_.FocusActor()))
        return start;
    start.reduceKeysPercent = kSampledKeyReduction;
    if (const std::optional<ExportClipList> list = ExportClips())
        for (u32 clip = 0; clip < list->starts.size(); ++clip)
            if (!list->starts[clip])
                start.clips.push_back({clip, false, {}});
    return start;
}

std::optional<ExportClipList> ModelExportService::AnimationClips() const {
    const wem::Document* held = HeldDocument();
    if (!held)
        return ExportClips();
    ExportClipList list;
    list.clips = ClipsOf(*held);
    list.physics.assign(held->clips.size(), false);
    for (const u32 clip : wem::UnbakedPhysicsClips(*held))
        list.physics[clip] = true;
    return list;
}

std::shared_ptr<const ::whiteout::m3::Model> ModelExportService::SourceM3(
    std::string& label, std::optional<wem::ProfileId>& profile) const {
    const DocumentState& state = documents_.ActiveState();
    label = io::PathToUtf8(state.modelPath.filename());
    profile.reset();
    if (state.sourceGame == wem::ProfileId::Sc2 || state.sourceGame == wem::ProfileId::Heroes)
        profile = state.sourceGame;
#if WDX_ENABLE_M3
    if (!HeldDocument())
        if (const io::M3ModelAdapter* m3 = M3SourceOf(playback_.FocusActor()))
            return std::make_shared<const ::whiteout::m3::Model>(m3->SourceModel());
    std::string extension = io::PathToUtf8(state.modelPath.extension());
    for (char& c : extension)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (extension != ".m3")
        return nullptr;
    // Loose first, then the storage the model came out of.
    std::vector<u8> bytes;
    std::error_code ec;
    if (std::filesystem::is_regular_file(state.modelPath, ec)) {
        std::ifstream in(state.modelPath, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    } else if (io::IContentProvider* provider = service_.Scene().ActiveContentProvider()) {
        if (std::optional<std::vector<u8>> read = provider->ReadFile(io::PathToUtf8(state.modelPath)))
            bytes = std::move(*read);
    }
    std::string error;
    return bytes.empty() ? nullptr : ReadM3aTarget(bytes, error);
#else
    return nullptr;
#endif
}

std::shared_ptr<const ::whiteout::m3::Model> ModelExportService::ReadM3Target(std::span<const u8> bytes,
                                                                            std::string& error) {
#if WDX_ENABLE_M3
    return ReadM3aTarget(bytes, error);
#else
    (void)bytes;
    error = "StarCraft II is not built in";
    return nullptr;
#endif
}

std::vector<std::string> ModelExportService::NodeNames() const {
    std::vector<std::string> names;
    if (const wem::Document* held = HeldDocument()) {
        for (const wem::Model& model : held->models)
            for (const wem::Node& node : model.nodes.nodes)
                names.push_back(node.name);
        return names;
    }
#if WDX_ENABLE_M3
    if (const io::M3ModelAdapter* m3 = M3SourceOf(playback_.FocusActor()))
        for (const ::whiteout::m3::Bone& bone : m3->SourceModel().bones)
            names.push_back(bone.name);
#endif
    return names;
}

std::vector<std::string> ModelExportService::UnmatchedBones(const ::whiteout::m3::Model& target,
                                                            const std::vector<std::string>& names, u32& matched) {
    matched = 0;
    std::vector<std::string> unmatched;
#if WDX_ENABLE_M3
    std::unordered_set<std::string> keys;
    for (const std::string& name : names)
        keys.insert(M3aBoneKey(name));
    for (const ::whiteout::m3::Bone& bone : target.bones) {
        if (keys.count(M3aBoneKey(bone.name)) != 0)
            ++matched;
        else
            unmatched.push_back(std::string(bone.name.c_str()));
    }
#else
    (void)target, (void)names;
#endif
    return unmatched;
}

struct HostCalls::Pending {
    const std::function<void()>* work = nullptr;
    bool running = false;
    bool done = false;
};

bool HostCalls::Call(const std::function<void()>& work, const std::function<bool()>& stop) {
    auto pending = std::make_shared<Pending>();
    pending->work = &work;
    std::unique_lock<std::mutex> lock(mu_);
    queue_.push_back(pending);
    while (!pending->done) {
        // Taken back while it waits; once the host runs it, it runs to its end.
        if (!pending->running && stop && stop()) {
            std::erase(queue_, pending);
            return false;
        }
        ran_.wait_for(lock, std::chrono::milliseconds(50));
    }
    return true;
}

void HostCalls::Pump() {
    std::vector<std::shared_ptr<Pending>> taken;
    {
        const std::lock_guard<std::mutex> lock(mu_);
        taken.swap(queue_);
        for (const std::shared_ptr<Pending>& pending : taken)
            pending->running = true;
    }
    if (taken.empty())
        return;
    for (const std::shared_ptr<Pending>& pending : taken) {
        (*pending->work)();
        const std::lock_guard<std::mutex> lock(mu_);
        pending->done = true;
    }
    ran_.notify_all();
}

wem::LodExport ModelExportService::SourceLodExport() const {
    if (const wem::Document* held = HeldDocument())
        return held->models.empty() ? wem::LodExport{} : held->models.front().lodExport;
    wem::LodExport lods;
    // From a Preview there is no document yet: what the import will record,
    // from the file (`DropLevelsOfDetail`: triangles per level over LOD 0's).
    const model::Actor* actor = playback_.FocusActor();
    const auto* mdx = actor ? dynamic_cast<const io::MdxModelAdapter*>(actor->animation.Source().get())
                            : nullptr;
    if (!mdx)
        return lods;
    std::array<u64, 4> triangles{};
    usize levels = 0;
    const auto& geosets = mdx->SourceModel().geosets;
    for (const auto& geoset : geosets) {
        if (geoset.lod < triangles.size())
            triangles[geoset.lod] += geoset.faces.size() / 3;
        levels += geoset.lod != 0 && geoset.lod != wem::kAllLods ? 1u : 0u;
    }
    if (levels == 0 || levels == geosets.size())
        return lods;
    lods.sourceHadLevels = true;
    for (u32 level = 1; level < triangles.size(); ++level)
        if (triangles[0] != 0 && triangles[level] != 0)
            lods.ratios[level - 1] = static_cast<f32>(triangles[level]) / static_cast<f32>(triangles[0]);
    return lods;
}

ExportSubject ModelExportService::SubjectFor(renderer::model::IModelSource& source,
                                             const std::filesystem::path& outPath) const {
    ExportSubject subject{&source, service_.Scene().ActiveContentProvider(), outPath,
                          io::PathToUtf8(documents_.ActiveState().modelPath.stem())};
    // Read under the tier the scene draws. A render-mode change forwards its
    // implied tier to the shared provider and only the next pump re-imposes the
    // scene's own, so an export straight after a load read a `_de` model's art
    // and effects through another overlay.
    if (subject.provider != nullptr)
        subject.provider->SetArtTier(service_.EffectiveArtTier());
    if (const wem::ProfileId game = documents_.ActiveState().sourceGame; game != wem::ProfileId::Count)
        subject.m3Profile = game;
    subject.replaceables = ReplaceablesShown(service_, documents_.ActiveState());
    // As the model on screen names itself, for ReplaceablesOf to know it by.
    if (const auto* mdx = dynamic_cast<const io::MdxModelAdapter*>(&source);
        mdx && playback_.FocusActor() && playback_.FocusActor()->animation.Source().get() == mdx)
        if (!mdx->ModelPath().empty())
            subject.replaceables.modelPath = mdx->ModelPath();
    if (const model::Actor* actor = playback_.FocusActor()) {
        const auto& owner = actor->animation.Source();
        if (owner && dynamic_cast<renderer::model::IModelSource*>(owner.get()) == &source)
            subject.sourceOwner = owner;
    }
    return subject;
}

ModelCapabilities ModelExportService::Capabilities() const {
    ModelCapabilities caps;
    const std::filesystem::path& path = documents_.ActiveState().modelPath;
    const model::Actor* actor = playback_.FocusActor();

    if (actor && actor->animation.Source()) {
        const auto* source = dynamic_cast<const renderer::model::IModelSource*>(actor->animation.Source().get());
        caps.exportWem = source && io::CanExportModelToWem(*source);
    }
    // A document the viewer HOLDS — the edit buffer, or the one a `.wem` /
    // `.gltf` tab was opened from — is a WEM model, and WEM is its own format:
    // Save As writes it whole. A Warcraft III or StarCraft II file states one
    // profile of it, so those are exports, whatever adapter draws it — asked of
    // the document rather than of the actor, whose in-memory model is not the
    // file's shape.
    const bool held = HeldDocument() != nullptr;
    caps.exportMdx = caps.exportWem && actor && (held || !IsMdxSource(actor));
    caps.exportSampled = !held && IsSampledSource(actor);
    caps.exportMdxClassic = caps.exportMdx && (held || caps.exportSampled || IsWowSource(actor));
    // A held document's current profile is the one drawn; a preview's is its file's.
    const DocumentState& state = documents_.ActiveState();
    const wem::ProfileId current =
        state.edit ? state.edit->DrawnProfile() : edit::DrawnProfile(state.interchangeProfile);
    caps.exportMdxWow = caps.exportMdx && (held ? current == wem::ProfileId::Wow : IsWowSource(actor));
    caps.exportMdxD3 = caps.exportMdx && (held ? current == wem::ProfileId::Diablo3 : IsD3Source(actor));
    caps.exportMdxSc2 =
        caps.exportMdx && (held ? current == wem::ProfileId::Sc2 || current == wem::ProfileId::Heroes
                                : IsM3Source(actor));
    caps.exportMdxCards = caps.exportMdxWow || caps.exportMdxD3;
#if WDX_ENABLE_M3
    caps.exportM3 = caps.exportWem && actor && (held || !IsM3Source(actor));
    // An `.m3` on screen too: the file animates another.
    caps.exportM3a = caps.exportWem && actor;
#else
    caps.exportM3 = caps.exportWem;
#endif
    caps.exportGltf = caps.exportWem;
    caps.exportObj = caps.exportWem;
    caps.exportFbx = caps.exportWem;
    caps.exportPrint = caps.exportWem;
    // Diablo IV's and Overwatch's bones have no names an `.m3`'s could match,
    // and a print of their layered shells is not made.
    if (caps.exportSampled)
        caps.exportM3a = caps.exportPrint = false;
    const wem::Document* document = HeldDocument();
    caps.exportGameReflections =
        caps.exportSampled || (document && SourceGameOf(*document) != SourceGame::Other);
    caps.exportMadeMaps =
        caps.exportGameReflections || (document && document->defaultProfile == wem::ProfileId::Generic);
    caps.saveWem = held;
    caps.saveM3 = !held && IsM3Source(actor);

    // A PopcornFX effect is copied verbatim rather than written, so it answers
    // yes on its own terms. A `.m2` / `.m3` has no MDX to write whatever it holds.
    if (!held && !path.empty() && !IsModelKind(path, ModelKind::ForeignModel)) {
        // The model `SaveModelAsMdx` writes, found as it finds it.
        const io::MdxModelAdapter* parsed =
            actor && actor->sourceTemplate
                ? dynamic_cast<const io::MdxModelAdapter*>(actor->sourceTemplate->adapter.get())
                : nullptr;
        if (!parsed && actor)
            parsed = dynamic_cast<const io::MdxModelAdapter*>(actor->animation.Source().get());
        caps.saveAsMdx = IsModelKind(path, ModelKind::Effect) || parsed != nullptr;
        caps.saveAsMdxClassic = parsed && IsClassicMdx(parsed->SourceModel());
    }
#if WHITEOUT_HAS_MPQ
    // A commit is one of those writes, aimed at an archive: an effect has no
    // model to commit.
    caps.commitMdx = caps.exportMdx || (caps.saveAsMdx && !IsModelKind(path, ModelKind::Effect));
    caps.commitM3 = caps.exportM3 || caps.saveM3;
#endif

    // §1.1's predicate, answered by the same function the entry and the tooltip
    // read. The render mode is its tie-break between the two Warcraft III
    // profiles, and it is the scene's rather than the global setting's.
    const edit::EditRefusal refusal = edit::EditRefusalForLoaded(
        documents_.ActiveState(), actor,
        service_.EffectiveRenderMode(service_.SceneAt(documents_.ActiveScene())) == RenderMode::HD);
    caps.editable = refusal == edit::EditRefusal::None;
    caps.editRefusalKey = edit::EditRefusalKey(refusal);
    return caps;
}

const wem::Document* ModelExportService::HeldDocument() const {
    const DocumentState& state = documents_.ActiveState();
    if (state.edit)
        return &state.edit->Document();
    return state.interchangeDocument ? &state.interchangeDocument->document : nullptr;
}

ExportOutcome ModelExportService::ExportWem(const std::filesystem::path& outPath, std::string_view faceActor) {
    // A held document is written as it stands: in Edit Mode the buffer IS the
    // model (EDIT_MODE_DESIGN.md §1), and a `.wem` tab's is the file. Converting
    // the actor instead would go through the `toMdx` it was drawn from: one
    // profile, and none of the names.
    if (const wem::Document* document = HeldDocument()) {
        const DocumentState& state = documents_.ActiveState();
        std::optional<wem::Document> named;
        if (!faceActor.empty() || !state.edit) {
            named = *document;
            if (!faceActor.empty())
                NameFaceFxActor(*named, faceActor, /*add=*/false);
            if (!state.edit)
                named->references = *state.references;
            document = &*named;
        }
        ExportOutcome outcome;
        wem::Diagnostics writeReport;
        if (!io::WriteWemDocument(*document, outPath, &writeReport, &outcome.error))
            return outcome;
        outcome.ok = true;
        std::string profiles;
        for (const wem::ProfileId profile : document->profiles)
            profiles += std::string(profiles.empty() ? "" : ", ") + wem::Profile(profile).displayName;
        outcome.summary.push_back(Format("Saved WEM (%s%s): %s",
                                         state.edit ? "edit buffer: " : "",
                                         profiles.c_str(), io::PathToUtf8(outPath).c_str()));
        return outcome;
    }

    model::Actor* actor = playback_.FocusActor();
    if (!actor || !actor->animation.Source())
        return Refused("no model on screen");
    auto* source = dynamic_cast<renderer::model::IModelSource*>(actor->animation.Source().get());
    if (!source)
        return Refused("this actor has no model source");

    ExportOutcome outcome;
    io::WemExportOptions options;
    options.documentName = io::PathToUtf8(documents_.ActiveState().modelPath.stem());
    options.optimize = edit_.ConversionOptions();
    options.m3ForEditing = true;
    // A model read from the Definitive tier is written as that profile, so
    // the `.wem` opens reading the art it was saved with.
    options.artTier = service_.EffectiveArtTier();
    // A `.wem` has nowhere else to say it.
    options.bakePhysics = true;
    // The colour of a Diablo II item, and a Diablo IV character's dyes, skin
    // and hair, are no map of the game's: they go beside the file as pictures.
    options.composedMedia = options.recolouredMediaOnly = true;
    io::WemExportResult exported = io::ExportModelToWem(*source, service_.Scene().ActiveContentProvider(), options);
    if (!exported.ok()) {
        outcome.error = exported.error;
        return outcome;
    }
    if (!faceActor.empty())
        NameFaceFxActor(*exported.document, faceActor, /*add=*/false);
    exported.document->references = *documents_.ActiveState().references;
    // A lossy conversion that succeeded and one that failed are different
    // states, and this is the one the user can act on — a particle emitter the
    // format does not carry, a look that did not resolve.
    Describe(outcome, exported.diagnostics);

    wem::Diagnostics writeReport;
    if (!WriteComposedBeside(*exported.document, exported.media, outPath, outcome.error) ||
        !io::WriteWemDocument(*exported.document, outPath, &writeReport, &outcome.error))
        return outcome;
    outcome.ok = true;
    outcome.summary.push_back(
        Format("Saved WEM (%s): %s", exported.formatId.c_str(), io::PathToUtf8(outPath).c_str()));
    if (!exported.media.empty())
        outcome.summary.push_back(Format("Its %zu recoloured picture(s) are in %s_textures beside it",
                                         exported.media.size(), io::PathToUtf8(outPath.stem()).c_str()));
    if (const std::string said = exported.optimized ? io::DescribeOptimizeReport(*exported.optimized)
                                                     : std::string();
        !said.empty())
        outcome.summary.push_back("Optimized: " + said);
    return outcome;
}

// The other half of Save As: that one re-serialises a Warcraft III model in its
// own format; this converts a foreign one *into* Warcraft III, which is the
// whole reason the interchange format exists. See mdx_export.h.
ExportOutcome ModelExportService::ExportMdx(const std::filesystem::path& outPath, const MdxExportOptions& options) {
    return PrepareMdx(outPath, options)({});
}

ExportRun ModelExportService::PrepareMdx(const std::filesystem::path& outPath, const MdxExportOptions& options) {
    model::Actor* actor = playback_.FocusActor();
    auto* source = actor ? dynamic_cast<renderer::model::IModelSource*>(actor->animation.Source().get()) : nullptr;
    if (!source)
        return RefusedRun("no model on screen");

    MdxExportRequest request;
    request.subject = SubjectFor(*source, outPath);
    // A WEM model is written from its document, as whichever generation was
    // asked for — the one on screen was built for the view.
    request.subject.document = HeldDocument();
    request.options = options;
    if (faceBones_ && (options.reduceBones || !options.faceActor.empty()))
        request.options.faceBones = faceBones_();
    return [request](const ExportHooks& hooks) { return FinishMdx(request, hooks); };
}

// ExportMdx's twin: a `.mdx`, a `.m2` or a Diablo III `.app` converted through
// WEM and written as `.m3`. See m3_export.h.
std::optional<std::vector<std::string>> ModelExportService::CheckM3(
    const M3ExportOptions& options, std::string& error, std::vector<corn_fit::CornLoss>* losses) {
    model::Actor* actor = playback_.FocusActor();
    auto* source = actor ? dynamic_cast<renderer::model::IModelSource*>(actor->animation.Source().get()) : nullptr;
    if (!source) {
        error = "no model on screen";
        return std::nullopt;
    }
    std::filesystem::path named = documents_.ActiveState().modelPath;
    named.replace_extension(".m3");
    M3ExportRequest request;
    request.subject = SubjectFor(*source, named);
    request.subject.document = HeldDocument();
    request.options = options;
    // War3 (Mod) names a texture, which the rules do not read.
    request.options.war3ModTextures = false;
    request.checkOnly = true;
    M3ExportReport report = ExportModelAsM3(request);
    if (!report.ok) {
        error = report.error;
        return std::nullopt;
    }
    if (losses != nullptr)
        *losses = std::move(report.cornLosses);
    return std::move(report.checks);
}

ExportOutcome ModelExportService::ExportM3(const std::filesystem::path& outPath, const M3ExportOptions& options) {
    return PrepareM3(outPath, options)({});
}

ExportRun ModelExportService::PrepareM3(const std::filesystem::path& outPath, const M3ExportOptions& options) {
    model::Actor* actor = playback_.FocusActor();
    auto* source = actor ? dynamic_cast<renderer::model::IModelSource*>(actor->animation.Source().get()) : nullptr;
    if (!source)
        return RefusedRun("no model on screen");

    M3ExportRequest request;
    request.subject = SubjectFor(*source, outPath);
    // The edit buffer, as ExportMdx reads it: in Edit Mode the actor is a
    // conversion of it that every edit leaves behind until the next rebuild.
    request.subject.document = HeldDocument();
    request.options = options;
    if (faceBones_ && options.reduceBones)
        request.options.faceBones = faceBones_();
    if (options.war3ModTextures) {
        // The StarCraft II root Settings names, else the one the scan found.
        io::FileContentProvider& provider = service_.DefaultScene().GetContentProvider();
        request.starCraft2Install = provider.Game() == ProductId::Sc2
                                        ? provider.InstallPath()
                                        : LoadIoPathOverrides(ProductId::Sc2).installPath;
        if (request.starCraft2Install.empty())
            request.starCraft2Install = provider.GamePath(ProductId::Sc2);
    }
    return [request](const ExportHooks& hooks) { return FinishM3(request, hooks); };
}

ExportOutcome ModelExportService::ExportGltf(const std::filesystem::path& outPath, const GltfExportOptions& options) {
    return PrepareGltf(outPath, options)({});
}

ExportRun ModelExportService::PrepareM3a(const std::filesystem::path& outPath, const M3aExportOptions& options,
                                         std::shared_ptr<const ::whiteout::m3::Model> target,
                                         std::optional<wem::ProfileId> profile) {
#if WDX_ENABLE_M3
    model::Actor* actor = playback_.FocusActor();
    auto* source = actor ? dynamic_cast<renderer::model::IModelSource*>(actor->animation.Source().get()) : nullptr;
    if (!source)
        return RefusedRun("no model on screen");
    if (!target)
        return RefusedRun("no StarCraft II model to animate");
    M3aExportRequest request;
    request.subject = SubjectFor(*source, outPath);
    request.subject.document = HeldDocument();
    request.options = options;
    request.target = std::move(target);
    request.profile = profile;
    return [request](const ExportHooks& hooks) { return FinishM3a(request, hooks); };
#else
    (void)outPath, (void)options, (void)target, (void)profile;
    return RefusedRun("StarCraft II is not built in");
#endif
}

ExportRun ModelExportService::PrepareGltf(const std::filesystem::path& outPath, const GltfExportOptions& options) {
    model::Actor* actor = playback_.FocusActor();
    auto* source = actor ? dynamic_cast<renderer::model::IModelSource*>(actor->animation.Source().get()) : nullptr;
    if (!source)
        return RefusedRun("no model on screen");

    GltfExportRequest request;
    request.subject = SubjectFor(*source, outPath);
    request.subject.document = HeldDocument();
    request.options = options;
    request.teamColor = actor->teamColor;
    return [request](const ExportHooks& hooks) mutable {
        request.subject.progress = hooks.progress;
        request.subject.onHost = hooks.onHost;
        const GltfExportReport report = ExportModelAsGltf(request);
        ExportOutcome outcome;
        Describe(outcome, report.diagnostics, kConversionDiagnosticLines);
        if (!report.ok) {
            outcome.error = report.error;
            return outcome;
        }
        outcome.ok = true;
        outcome.summary.push_back(Format("Saved glTF (%s, %s profile, in m): %s", report.formatId.c_str(),
                                         wem::Profile(report.profile).displayName,
                                         io::PathToUtf8(request.subject.outPath).c_str()));
        if (request.options.textures)
            outcome.summary.push_back(Format("Textures: %d %s, %d failed", report.textures.exported,
                                             request.options.binary ? "embedded" : "exported", report.textures.failed));
        return outcome;
    };
}

ExportOutcome ModelExportService::ExportObj(const std::filesystem::path& outPath, const ObjExportOptions& options) {
    ObjExportOptions posed = options;
    if (!posed.pose)
        posed.pose = UnaskedPose();
    return PrepareObj(outPath, posed)({});
}

ExportRun ModelExportService::PrepareObj(const std::filesystem::path& outPath, const ObjExportOptions& options) {
    model::Actor* actor = playback_.FocusActor();
    auto* source = actor ? dynamic_cast<renderer::model::IModelSource*>(actor->animation.Source().get()) : nullptr;
    if (!source)
        return RefusedRun("no model on screen");

    ObjExportRequest request;
    request.subject = SubjectFor(*source, outPath);
    request.subject.document = HeldDocument();
    request.options = options;
    request.teamColor = actor->teamColor;
    return [request](const ExportHooks& hooks) mutable {
        request.subject.progress = hooks.progress;
        request.subject.onHost = hooks.onHost;
        const ObjExportReport report = ExportModelAsObj(request);
        ExportOutcome outcome;
        Describe(outcome, report.diagnostics, kConversionDiagnosticLines);
        if (!report.ok) {
            outcome.error = report.error;
            return outcome;
        }
        outcome.ok = true;
        outcome.summary.push_back(Format("Saved OBJ (%s, %s profile, in %s): %s", report.formatId.c_str(),
                                         wem::Profile(report.profile).displayName,
                                         wem::LengthUnitSymbol(request.options.units),
                                         io::PathToUtf8(request.subject.outPath).c_str()));
        if (request.options.textures)
            outcome.summary.push_back(Format("Textures: %d exported, %d failed", report.textures.exported,
                                             report.textures.failed));
        return outcome;
    };
}

ExportOutcome ModelExportService::ExportFbx(const std::filesystem::path& outPath, const FbxExportOptions& options) {
    return PrepareFbx(outPath, options)({});
}

ExportRun ModelExportService::PrepareFbx(const std::filesystem::path& outPath, const FbxExportOptions& options) {
    model::Actor* actor = playback_.FocusActor();
    auto* source = actor ? dynamic_cast<renderer::model::IModelSource*>(actor->animation.Source().get()) : nullptr;
    if (!source)
        return RefusedRun("no model on screen");

    FbxExportRequest request;
    request.subject = SubjectFor(*source, outPath);
    request.subject.document = HeldDocument();
    request.options = options;
    request.teamColor = actor->teamColor;
    return [request](const ExportHooks& hooks) mutable {
        request.subject.progress = hooks.progress;
        request.subject.onHost = hooks.onHost;
        const FbxExportReport report = ExportModelAsFbx(request);
        ExportOutcome outcome;
        Describe(outcome, report.diagnostics, kConversionDiagnosticLines);
        if (!report.ok) {
            outcome.error = report.error;
            return outcome;
        }
        outcome.ok = true;
        for (const std::filesystem::path& file : report.files)
            outcome.summary.push_back(Format("Saved FBX (%s, %s profile, in %s): %s", report.formatId.c_str(),
                                             wem::Profile(report.profile).displayName,
                                             wem::LengthUnitSymbol(request.options.units),
                                             io::PathToUtf8(file).c_str()));
        if (request.options.textures)
            outcome.summary.push_back(Format("Textures: %d %s, %d failed", report.textures.exported,
                                             request.options.embedMedia ? "embedded" : "exported",
                                             report.textures.failed));
        return outcome;
    };
}

ExportOutcome ModelExportService::ExportPrint(const std::filesystem::path& outPath, const PrintExportOptions& options) {
    PrintExportOptions posed = options;
    if (!posed.pose)
        posed.pose = UnaskedPose();
    return PreparePrint(outPath, posed)({});
}

bool ModelExportService::PrintRequestFor(const std::filesystem::path& outPath, const PrintExportOptions& options,
                                         PrintExportRequest& request) const {
    model::Actor* actor = playback_.FocusActor();
    auto* source = actor ? dynamic_cast<renderer::model::IModelSource*>(actor->animation.Source().get()) : nullptr;
    if (!source)
        return false;
    request.subject = SubjectFor(*source, outPath);
    request.subject.document = HeldDocument();
    request.options = options;
    request.teamColor = actor->teamColor;
    // What is drawn: Edit Mode's profile, else Warcraft III's mode and art
    // tier, which a model of another game does not carry and so ignores.
    const DocumentState& state = documents_.ActiveState();
    if (state.edit) {
        request.profile = state.edit->DrawnProfile();
    } else {
        const auto& scene = service_.SceneAt(documents_.ActiveScene());
        request.profile = service_.EffectiveRenderMode(scene) == RenderMode::SD ? wem::ProfileId::Wc3Classic
                          : service_.EffectiveArtTier(scene) == Wc3ArtTier::Definitive
                              ? wem::ProfileId::Wc3Definitive
                              : wem::ProfileId::Wc3Reforged;
    }
    // The geosets the viewport hides, as sections: through the drawn file's
    // map in Edit Mode; an `.mdx` imports geoset g as mesh g.
    for (const i32 geoset : state.hiddenGeosets) {
        const usize before = request.viewHidden.size();
        if (state.edit && state.drawn) {
            const auto& parts = state.drawn->Parts();
            const auto& sections = state.drawn->PartSections();
            for (u32 m = 0; m < parts.size() && m < sections.size(); ++m)
                for (usize k = 0; k < parts[m].size() && k < sections[m].size(); ++k)
                    if (static_cast<i32>(parts[m][k]) == geoset && sections[m][k] != wem::kInvalidIndex)
                        request.viewHidden.push_back({state.edit->ModelIndex(), m, sections[m][k]});
        } else if (geoset >= 0 && dynamic_cast<const io::MdxModelAdapter*>(source)) {
            request.viewHidden.push_back({0, static_cast<u32>(geoset), 0});
        }
#if WDX_ENABLE_M2
        // A skin profile's submesh: the converter makes a mesh of each profile
        // and a section of each submesh, in order.
        else if (geoset >= 0 && dynamic_cast<const io::M2ModelAdapter*>(source)) {
            constexpr i32 stride = renderer::profiles::wow::kM2LodGeosetStride;
            request.viewHiddenNative.push_back(
                {"m2SkinProfile", geoset / stride, static_cast<u32>(geoset % stride)});
            continue;
        }
#endif
        if (request.viewHidden.size() == before)
            ++request.viewHiddenUnmapped;
    }
    GatherPrintChildren(*actor, options, request);
    return true;
}

void ModelExportService::GatherPrintChildren(const model::Actor& actor, const PrintExportOptions& options,
                                             PrintExportRequest& request) const {
    // A hung model is where the screen draws it, so it prints with the
    // screen's pose alone (§5).
    const std::optional<ExportPose> onScreen = CurrentPose();
    const bool screenPose = options.pose ? onScreen && options.pose->clip == onScreen->clip &&
                                               std::abs(options.pose->seconds - onScreen->seconds) < 0.0005f
                                         : !onScreen; // a model that plays nothing
    std::vector<std::string> skinned;
    std::vector<std::string> offPose;
#if WDX_ENABLE_M2
    // A map object's document carries its doodads already, and a character's
    // what it wears.
    if (dynamic_cast<const io::WmoModelAdapter*>(actor.animation.Source().get()) ||
        dynamic_cast<const io::M2ModelAdapter*>(actor.animation.Source().get()))
        return;
#endif
    const Matrix44f toFocus = Matrix44f::inverse(actor.ScaledWorldTransform());
    for (const u32 handle : actor.children) {
        const model::Actor* child = service_.Scene().Actors().Find(handle);
        // Particles and events spawn children too; a print keeps the hung ones.
        if (!child || (child->role != model::ActorRole::Attachment && child->role != model::ActorRole::Skinned))
            continue;
        auto* source = dynamic_cast<renderer::model::IModelSource*>(child->animation.Source().get());
        if (!source || !io::CanExportModelToWem(*source))
            continue;
        const bool slotted = child->spawnSlotIndex >= 0 &&
                             child->spawnSlotIndex < static_cast<i32>(actor.attachmentSlots.size());
        if (child->parentVisibility <= 0.0f ||
            (slotted && !actor.attachmentSlots[static_cast<usize>(child->spawnSlotIndex)].wasVisible))
            continue; // not drawn now
        // The stem of the game path the slot names, whatever its separators.
        std::string name;
        if (slotted) {
            const std::string& path = actor.attachmentSlots[static_cast<usize>(child->spawnSlotIndex)].config.modelPath;
            const usize slash = path.find_last_of("/\\");
            name = path.substr(slash == std::string::npos ? 0 : slash + 1);
            name = name.substr(0, name.find_last_of('.'));
        }
        if (name.empty())
            name = "attached model " + std::to_string(request.children.size() + 1);
        if (child->role == model::ActorRole::Skinned) {
            skinned.push_back(name);
            continue;
        }
        PrintChild out;
#if WDX_ENABLE_D3
        // An actor the focus spawned: its converted document carries it too.
        if (const auto* d3 = dynamic_cast<const io::D3ModelAdapter*>(source); d3 && d3->SourceActor())
            out.asset = {static_cast<u32>(::whiteout::sno::d3::native::Group::Actor),
                         static_cast<u32>(d3->SourceActor()->dwSnoId), {}};
#endif
        if (!screenPose && out.asset.empty()) {
            offPose.push_back(name);
            continue;
        }
        out.hung = screenPose;
        out.subject = SubjectFor(*source, {});
        out.subject.modelName = name;
        out.subject.sourceOwner = child->animation.Source();
        out.frame = child->ScaledWorldTransform() * toFocus;
        out.teamColor = child->teamColor;
        const i32 sequence = child->animation.ActiveSequenceIndex();
        const std::vector<SequenceInfo> sequences = child->animation.Sequences();
        if (out.hung && sequence >= 0 && sequence < static_cast<i32>(sequences.size())) {
            const SequenceInfo& info = sequences[static_cast<usize>(sequence)];
            const i32 ms = std::max(child->animation.TimeMs() - info.startMs, 0);
            const i32 world = child->globalClockMs ? *child->globalClockMs
                                                   : service_.Scene().GetAnimationTime() -
                                                         child->animation.BirthTimeMs();
            out.pose = ExportPose{info.name, static_cast<f32>(ms) / 1000.0f,
                                  static_cast<f32>(std::max(world, 0)) / 1000.0f};
        }
        request.children.push_back(std::move(out));
    }
    // One line a reason, a few names in it.
    const auto note = [&](const std::vector<std::string>& names, const char* why) {
        if (names.empty())
            return;
        std::string line;
        for (usize i = 0; i < names.size() && i < 3; ++i)
            line += (i == 0 ? "'" : ", '") + names[i] + "'";
        if (names.size() > 3)
            line += " and " + std::to_string(names.size() - 3) + " more";
        request.childrenLeftOut.push_back(line + (names.size() == 1 ? " is" : " are") + " left out: " + why);
    };
    note(skinned, "worn on the model's skeleton, which a print does not pose them on yet");
    note(offPose, "a hung model prints with the pose on screen alone");
}

ExportRun ModelExportService::PreparePrintDry(const PrintExportOptions& options,
                                              std::shared_ptr<PrintExportReport> out, bool partsOnly) {
    PrintExportRequest request;
    if (!PrintRequestFor({}, options, request))
        return RefusedRun("no model on screen");
    request.write = false;
    request.partsOnly = partsOnly;
    return [request, out = std::move(out)](const ExportHooks& hooks) mutable {
        request.subject.progress = hooks.progress;
        request.subject.onHost = hooks.onHost;
        for (PrintChild& child : request.children)
            child.subject.onHost = hooks.onHost;
        *out = ExportModelForPrint(request);
        ExportOutcome outcome;
        outcome.ok = out->ok;
        outcome.error = out->error;
        return outcome;
    };
}

ExportRun ModelExportService::PreparePrint(const std::filesystem::path& outPath, const PrintExportOptions& options) {
    PrintExportRequest request;
    if (!PrintRequestFor(outPath, options, request))
        return RefusedRun("no model on screen");
    return [request](const ExportHooks& hooks) mutable {
        request.subject.progress = hooks.progress;
        request.subject.onHost = hooks.onHost;
        for (PrintChild& child : request.children)
            child.subject.onHost = hooks.onHost;
        const PrintExportReport report = ExportModelForPrint(request);
        ExportOutcome outcome;
        Describe(outcome, report.diagnostics, kConversionDiagnosticLines);
        if (!report.ok) {
            outcome.error = report.error;
            return outcome;
        }
        outcome.ok = true;
        outcome.summary.push_back(Format("Saved 3D print (%s, %s profile, %s, %.1f x %.1f x %.1f mm, %u triangles)",
                                         report.formatId.c_str(), wem::Profile(report.profile).displayName,
                                         report.pose.c_str(), report.sizeMm.x, report.sizeMm.y, report.sizeMm.z,
                                         report.check.triangles));
        for (const std::filesystem::path& written : report.written)
            outcome.summary.push_back("  " + io::PathToUtf8(written));
        for (std::string& line : DescribePrintLevel(report, request.options))
            outcome.summary.push_back(std::move(line));
        // The print's own findings, which a long conversion report would bury.
        const auto all = report.diagnostics.all();
        for (std::size_t i = report.conversionDiagnostics; i < all.size(); ++i) {
            const wem::Severity severity = all[i].severity;
            const char* label = severity == wem::Severity::Info      ? "Note    "
                                : severity == wem::Severity::Warning ? "Warning "
                                                                     : "Error   ";
            outcome.summary.push_back(label + all[i].message);
        }
        return outcome;
    };
}

bool ModelExportService::CarriesModels() const {
#if WDX_ENABLE_M2
    const model::Actor* actor = playback_.FocusActor();
    const auto* m2 = actor ? dynamic_cast<const io::M2ModelAdapter*>(actor->animation.Source().get()) : nullptr;
    return m2 && std::ranges::any_of(m2->WornModels(), [](const io::M2ModelAdapter::Worn& worn) {
               return !worn.onSkeleton && worn.attachment.has_value();
           });
#else
    return false;
#endif
}

std::optional<ExportPose> ModelExportService::CurrentPose() const {
    const DocumentState& state = documents_.ActiveState();
    std::vector<std::string> silenced;
    for (const i32 sequence : state.silencedGlobals)
        if (sequence >= 0 && sequence < static_cast<i32>(state.sequenceNames.size()))
            silenced.push_back(state.sequenceNames[static_cast<usize>(sequence)]);
    if (state.edit) {
        const edit::PoseTime when = edit_.PlayheadTime();
        const wem::Document& document = state.edit->Document();
        if (when.clip >= document.clips.size())
            return std::nullopt;
        return ExportPose{document.clips[when.clip].name, static_cast<f32>(when.ms) / 1000.0f,
                          static_cast<f32>(std::max(when.globalMs, 0)) / 1000.0f, std::move(silenced)};
    }
    const model::Actor* actor = playback_.FocusActor();
    if (!actor)
        return std::nullopt;
    const i32 sequence = actor->animation.ActiveSequenceIndex();
    const std::vector<SequenceInfo> sequences = actor->animation.Sequences();
    if (sequence < 0 || sequence >= static_cast<i32>(sequences.size()))
        return std::nullopt;
    const SequenceInfo& info = sequences[static_cast<usize>(sequence)];
    const i32 ms = std::max(actor->animation.TimeMs() - info.startMs, 0);
    // The clock the actor's global loops play on, as the edit playhead reads it.
    const i32 world = actor->globalClockMs ? *actor->globalClockMs
                                           : service_.Scene().GetAnimationTime() - actor->animation.BirthTimeMs();
    return ExportPose{info.name, static_cast<f32>(ms) / 1000.0f, static_cast<f32>(std::max(world, 0)) / 1000.0f,
                      std::move(silenced)};
}

bool ModelExportService::SaveAsMdx(const std::string& outPath, bool hiveDialect, bool exportTextures,
                                   const std::string& textureFormat, u32 skinProfile,
                                   std::optional<bool> generateLods, std::optional<f32> reduceKeysPercent) {
    const auto dialect = hiveDialect ? whiteout::mdx::MdlFormat::Hiveworkshop : whiteout::mdx::MdlFormat::WarcraftIII;
    const DocumentState& state = documents_.ActiveState();

    // Whichever of the three the model on screen came from, in the order they
    // are the truth. A document the viewer HOLDS is written by converting it
    // again: the model being drawn was built for the view and is not what a
    // `.mdx` states (mdx_save.h). The menus offer that as Export ▸ MDX, which
    // asks for the generation; `--save-mdx` still lands here and writes the
    // one on screen.
    //
    // 1. The edit buffer, for the reason `ExportWem` reads it — in Edit Mode
    //    the buffer IS the model (EDIT_MODE_DESIGN.md §1), and the actor is a
    //    conversion of it that every edit leaves behind until the next rebuild.
    //    A Generic session is written as the Reforged derive it is drawn as.
    if (const edit::EditSession* session = state.edit.get()) {
        if (session->DrawnProfile() == session->Profile())
            return SaveDocumentAsMdx(&service_, session->Document(), session->Profile(), outPath,
                                     dialect, exportTextures, textureFormat, skinProfile,
                                     generateLods, reduceKeysPercent);
        wem::Document drawn = session->Document();
        if (!edit::StageDrawnSet(drawn, session->Profile()))
            return false;
        return SaveDocumentAsMdx(&service_, drawn, session->DrawnProfile(), outPath, dialect,
                                 exportTextures, textureFormat, skinProfile, generateLods,
                                 reduceKeysPercent);
    }
    // 2. The interchange document a `.wem` / `.gltf` tab was opened from, as
    //    the profile it was opened AS — the same pair the picker settled and
    //    the spawn drew, so the file says what the screen says.
    const wem::ProfileId opened = edit::DrawnProfile(state.interchangeProfile);
    if (state.interchangeDocument && io::MdxVersionForWemProfile(opened) != 0)
        return SaveDocumentAsMdx(&service_, state.interchangeDocument->document, opened, outPath,
                                 dialect, exportTextures, textureFormat, skinProfile, generateLods,
                                 reduceKeysPercent);
    // 3. A parsed `.mdx` / `.mdl`, re-serialised as it stands.
    return SaveModelAsMdx(service_, playback_.FocusActor(), state.modelPath, outPath, dialect,
                          exportTextures, textureFormat);
}

bool ModelExportService::SaveEffect(const std::string& outPath) {
    return SaveEffectCopy(service_, documents_.ActiveState().modelPath, outPath);
}

// ---- Commit ------------------------------------------------------------------
//
// The export as it always runs, aimed at a staging folder rather than the
// user's: that folder's root stands for the archive's, and the model goes into
// it at its leaf name, because everything it names — textures, effects,
// spawned models — is named from the root. The model's own place in the
// archive is free, so it is moved to `modelPath` only as the files go in.

ExportOutcome ModelExportService::CommitMdx(const std::filesystem::path& archive, const std::string& modelPath,
                                            const std::optional<MdxExportOptions>& convert, bool files) {
    if (convert)
        return PrepareCommitMdx(archive, modelPath, *convert)({});

    const model::Actor* actor = playback_.FocusActor();
    const auto* mdx = actor ? dynamic_cast<const io::MdxModelAdapter*>(actor->animation.Source().get()) : nullptr;
    if (!mdx)
        return Refused("no Warcraft III model on screen");
    const CommitPlan plan = PlanCommit(archive, CommitGame::Warcraft3, modelPath);
    if (!plan.error.empty())
        return FailedRun(plan.error)({});
    const whiteout::mdx::Model& parsed = mdx->SourceModel();
    const u8 flag = parsed.version >= 1000 ? kImportFullPathReforged : kImportFullPathClassic;
    const std::filesystem::path& modelFile = plan.modelFile;
    ExportOutcome written;
    written.ok = SaveAsMdx(io::PathToUtf8(modelFile), false, files, std::string{});
    if (!written.ok) {
        written.error = "the model could not be written (the log says why)";
        return written;
    }
    if (files) {
        // Save As writes the textures beside the model; a PopcornFX effect the
        // model names is a file of its own the archive has to hold as well,
        // unless it is the game's: that one stays in the game, as a texture does.
        io::IContentProvider* provider = service_.Scene().ActiveContentProvider();
        int copied = 0;
        int missing = 0;
        for (const whiteout::mdx::CornEmitter& emitter : parsed.cornEmitters) {
            const std::string inArchive = ArchivePath(emitter.path);
            if (inArchive.empty() || (provider && provider->IsGameFile(ProductId::Wc3, emitter.path)))
                continue;
            std::string relative = inArchive;
            std::replace(relative.begin(), relative.end(), '\\', '/');
            const std::filesystem::path target = modelFile.parent_path() / io::FsPathFromUtf8(relative);
            std::error_code ec;
            if (std::filesystem::exists(target, ec))
                continue;
            const std::optional<std::vector<u8>> bytes = provider ? provider->ReadFile(emitter.path) : std::nullopt;
            if (bytes && !bytes->empty() && WriteFileCreatingDirs(target, *bytes)) {
                ++copied;
            } else {
                ++missing;
                written.notes.push_back("PopcornFX effect '" + emitter.path + "' could not be read, so it is not committed");
            }
        }
        if (copied + missing != 0)
            written.summary.push_back(Format("PopcornFX effects: %d copied, %d missing", copied, missing));
    }
    return CommitStaged(plan, archive, flag, std::move(written));
}

ExportOutcome ModelExportService::CommitM3(const std::filesystem::path& archive, const std::string& modelPath,
                                           const std::optional<M3ExportOptions>& convert, const M3SaveOptions& save) {
    if (convert)
        return PrepareCommitM3(archive, modelPath, *convert)({});
    const CommitPlan plan = PlanCommit(archive, CommitGame::StarCraft2, modelPath);
    if (!plan.error.empty())
        return FailedRun(plan.error)({});
    return CommitStaged(plan, archive, kImportFullPathReforged, SaveM3(plan.modelFile, save));
}

// The archive is the import folder: what is written beside the model lands in
// it, and the sources a build keeps are no import.
ExportRun ModelExportService::PrepareCommitMdx(const std::filesystem::path& archive, const std::string& modelPath,
                                               const MdxExportOptions& convert) {
    MdxExportOptions options = convert;
    options.keepEffectSources = false;
    options.hiveMdl = false;
    const u8 flag = options.profile == wem::ProfileId::Wc3Classic ? kImportFullPathClassic : kImportFullPathReforged;
    const CommitPlan plan = PlanCommit(archive, CommitGame::Warcraft3, modelPath);
    if (!plan.error.empty())
        return FailedRun(plan.error);
    ExportRun write = PrepareMdx(plan.modelFile, options);
    return [plan, write, archive, flag](const ExportHooks& hooks) {
        return CommitStaged(plan, archive, flag, write(hooks));
    };
}

ExportRun ModelExportService::PrepareCommitM3(const std::filesystem::path& archive, const std::string& modelPath,
                                              const M3ExportOptions& convert) {
    const CommitPlan plan = PlanCommit(archive, CommitGame::StarCraft2, modelPath);
    if (!plan.error.empty())
        return FailedRun(plan.error);
    ExportRun write = PrepareM3(plan.modelFile, convert);
    return [plan, write, archive](const ExportHooks& hooks) {
        return CommitStaged(plan, archive, kImportFullPathReforged, write(hooks));
    };
}

// ExportM3's mirror: that one derives a StarCraft II material set for a model
// that never had one; this writes back a model that already IS `.m3`, straight
// through `m3::Writer` and not through WEM. See m3_save.h.
ExportOutcome ModelExportService::SaveM3(const std::filesystem::path& outPath, const M3SaveOptions& options) {
#if WDX_ENABLE_M3
    const io::M3ModelAdapter* source = M3SourceOf(playback_.FocusActor());
    if (!source)
        return Refused("no StarCraft II model on screen");

    M3SaveRequest request;
    request.source = source;
    request.provider = service_.Scene().ActiveContentProvider();
    request.outPath = outPath;
    request.options = options;

    const M3SaveReport report = SaveModelAsM3(request);
    ExportOutcome outcome;
    // What the merge and the retarget gave up, one line each.
    for (const wem::Diagnostic& lossy : report.diagnostics.all())
        outcome.notes.push_back(lossy.message);
    if (!report.ok) {
        outcome.error = report.error;
        return outcome;
    }
    outcome.ok = true;
    outcome.summary.push_back(Format("Saved M3 (MODL v%d%s%s): %s", report.version,
                                     report.retargeted ? ", retargeted for StarCraft II" : "",
                                     report.mergedFiles ? ", animations merged" : "",
                                     io::PathToUtf8(outPath).c_str()));
    if (report.mergedFiles)
        outcome.summary.push_back(Format("Merged %zu animation file(s), %zu sequence(s)", report.mergedFiles,
                                         report.mergedSequences));
    if (options.textures)
        outcome.summary.push_back(Format("Textures: %d exported, %d skipped, %d failed", report.textures.exported,
                                         report.textures.skipped, report.textures.failed));
    return outcome;
#else
    (void)outPath;
    (void)options;
    ExportOutcome nothing;
    nothing.refused = true;
    return nothing;
#endif
}

} // namespace whiteout::flakes
