#include "edit/edit_document.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/repose_state.h"
#include "documents/workshop_state.h"
#include "edit/anim_clip_read.h"
#include "edit/drawn_file.h"
#include "edit/edit_defaults.h"
#include "edit/edit_units.h"
#include "edit/effect_edits.h"
#include "edit/element_selection.h"
#include "edit/extents_tool.h"
#include "edit/facefx_edit.h"
#include "edit/host/edit_document_impl.h"
#include "edit/host/feed_host.h"
#include "edit/host/fracture_host.h"
#include "edit/host/host_shared.h"
#include "edit/host/physics_host.h"
#include "edit/host/soft_host.h"
#include "edit/host/timeline_host.h"
#include "edit/mesh_edits.h"
#include "edit/mesh_pose.h"
#include "edit/physics_edits.h"
#include "edit/physics_tune.h"
#include "edit/portrait.h"
#include "edit/profile_edits.h"
#include "edit/sc2_entry.h"
#include "edit/skin_pose.h"
#include "edit/timeline_state.h"
#include "edit/tpose_edits.h"
#include "edit/workshop_donor.h"
#include "export/lod_simplify.h"
#include "export/pose_stage_physics.h"
#include "export/profile_crossing.h"
#include "export/sc2_corn_build.h"
#include "export/wc3_to_sc2_export.h"
#include "io/load_task.h"
#include "io/mdx_model_adapter.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "renderer/core/weight_slots.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "string_util.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/rigging/tpose.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

/// §10.5: the picture may lag the buffer by this long before it is rebuilt,
/// and only while a rebuild stays inside the budget below.
constexpr f32 kRebuildDelaySeconds = 0.25f;
constexpr f32 kRebuildBudgetMs = 50.0f;
/// What a frozen mesh's colour is multiplied by.
constexpr f32 kFrozenDim = 0.4f;

/// §2's tie-break. `Document::defaultProfile` is `profiles.front()`, which is
/// `Wc3Classic` for any file with a single classic layer — so taking the
/// default would flip a model that was being drawn in HD to SD at the moment
/// the user asked to edit it. Entering Edit Mode changes what the model *is*,
/// not what it looks like.
wem::ProfileId PickProfile(const wem::Document& document, bool hd) {
    // Never another game's: a document whose main profile is StarCraft II is
    // not opened as Warcraft III (WEM_ANIMATION_RUNTIME_DESIGN.md §3.7).
    // An HD model's set is Definitive's where its art is (`io::NameWc3ArtTier`).
    const wem::Game game = wem::GameOf(document.defaultProfile);
    for (const wem::ProfileId wanted : {wem::ProfileId::Wc3Definitive, wem::ProfileId::Wc3Reforged,
                                        wem::ProfileId::Wc3Classic})
        if (wem::IsWc3Hd(wanted) == hd && document.carries(wanted) && wem::GameOf(wanted) == game)
            return wanted;
    return document.defaultProfile;
}

/// The workspaces that pin the actor at its bind: Nodes, Mesh
/// (EDIT_MODE_MESH_DESIGN.md §2.2) and Skin, whose pose starts at Rest
/// (EDIT_MODE_SKIN_DESIGN.md §2.2) and is moved from there by the pose strip.
/// Asked by `Tick` and by `RebuildActor`, which stamps a rebuilt actor before
/// its first frame.
bool RestsTheModel(Workspace workspace) {
    return workspace == Workspace::Nodes || workspace == Workspace::Mesh ||
           workspace == Workspace::Skin || workspace == Workspace::Uv || workspace == Workspace::Physics ||
           workspace == Workspace::Normals;
}

/// Behind by bodies, joints and rigs alone while the actor's rigid stage
/// waits: the feed shows them, and the rebuild is owed to the way out (K5).
bool BehindByBodies(DocumentState& state, const model::Actor* actor) {
    if (!actor || !NativeBodiesHeld(*actor) || state.workspace != Workspace::Physics)
        return false;
    edit::EditSession& session = *state.edit;
    return session.Stale() &&
           session.Revision() - session.PendingEdits() >= session.State<edit::BodiesRevision>().at;
}

/// The buffer's cameras handed to the actor on screen, when they are all it is
/// behind by (`edit::DrawsNothing`): no rebuild, so the animation and the
/// effects play on. False when it is behind by more, or is not an actor that
/// takes them; the rebuild is still owed then.
bool SyncCameras(DocumentState& state, PlaybackController& playback) {
    if (!state.drawn->Live(edit::LiveKind::Cameras))
        return false;
    edit::EditSession& session = *state.edit;
    // Behind by cameras alone: built at or past the last step that was not one.
    if (!session.Stale() ||
        session.Revision() - session.PendingEdits() < session.State<edit::DrawnRevision>().at)
        return false;
    // Only a buffer drawn as the file it is: a derived copy's cameras are the
    // derive's. And only an actor that reads them off its own source.
    model::Actor* hero = playback.FocusActor();
    auto* source = hero && !hero->sourceTemplate && session.Profile() == session.DrawnProfile()
                       ? dynamic_cast<io::MdxModelAdapter*>(hero->animation.Source().get())
                       : nullptr;
    if (!source || session.ModelIndex() >= session.Document().models.size())
        return false;
    // In the export's order, which is the source's.
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    const std::vector<u32> cameras = edit::CameraNodes(tree, session.DrawnProfile());
    if (cameras.size() != source->SourceModel().cameras.size())
        return false;
    for (usize i = 0; i < cameras.size(); ++i) {
        // As the export writes one (`MdxConverter`).
        const wem::Node& node = tree.nodes[cameras[i]];
        ::whiteout::mdx::Camera camera;
        camera.name = node.name;
        camera.position = node.local.translation;
        if (const auto* payload = std::get_if<wem::CameraPayload>(&node.payload)) {
            camera.fieldOfView = payload->fov;
            camera.nearClippingPlane = payload->nearClip;
            camera.farClippingPlane = payload->farClip;
            camera.targetPosition = payload->target;
        }
        source->PlaceCamera(i, camera);
    }
    // The list is re-read as a rebuild re-reads it: the camera the view looks
    // through is found again by name, and moves with the edit.
    playback.RefreshCameraPresets(hero);
    session.MarkBuilt();
    state.sinceLastEdit = 0.0f;
    return true;
}

/// Whether the actor is built as clay: the Normals workspace's view of what
/// the vertex normals alone do.
bool WantsClay(const DocumentState& state) {
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Normals && state.clay;
}

/// The scratch copy with every PBR material's normal and ORM maps left out,
/// so the lit grey view shades by the vertex normals and nothing else. The
/// maps' slots then bind the renderer's flat and neutral fallbacks.
void StageClay(wem::Document& document) {
    for (wem::Model& model : document.models)
        for (wem::ProfileMaterialSet& set : model.profileSets)
            for (wem::Material& material : set.materials) {
                wem::PbrDeferredBody* pbr = material.InitCommon().pbr();
                if (!pbr)
                    continue;
                std::erase_if(pbr->slots, [](const auto& slot) {
                    return slot.first == wem::PbrSlot::Normal || slot.first == wem::PbrSlot::Orm ||
                           slot.first == wem::PbrSlot::AmbientOcclusion;
                });
            }
}

/// @p session's document's state, or null when no tab holds it.
DocumentState* StateOf(DocumentManager& documents, const edit::EditSession* session) {
    for (i32 i = 0; i < documents.Count(); ++i)
        if (Document* doc = documents.At(i); doc && doc->state.edit.get() == session)
            return &doc->state;
    return nullptr;
}

/// Whether the actor on screen stays through a step that takes mesh @p mesh
/// from @p from to @p to (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3, T0): it
/// draws the document, through elements mapped at the mesh's numbering, and
/// the file would cut the same vertices and triangles from @p to.
bool KeepsActor(const DocumentState& state, u32 mesh, const wem::Mesh& from, const wem::Mesh& to) {
    const edit::EditSession& session = *state.edit;
    // A view of other geometry than the document's -- a preview level, a game
    // preview's bake, the Workshop's draft -- or a rebuild already owed.
    if (state.lodPreview != 0 || session.Timeline().gamePreview || state.workshop->builtPreview != 0 ||
        state.focusActor == 0 || session.RebuildSerial() != state.builtRequest ||
        edit::DrawnProfile(session.BuiltProfile()) != session.DrawnProfile() ||
        !state.drawn->Live(edit::LiveKind::Geometry))
        return false;
    const edit::DrawnFile& drawn = *state.drawn;
    if (drawn.ElementsMeshNumbering() != session.MeshNumbering() || mesh >= drawn.ElementsTopology().size() ||
        drawn.ElementsTopology()[mesh] != session.TopologyNumbering(mesh) || mesh >= drawn.Parts().size() ||
        drawn.Parts()[mesh].empty())
        return false;
    for (const u32 part : drawn.Parts()[mesh])
        if (part >= drawn.Elements().size())
            return false;
    return edit::DrawnElementsStand(session.Document().models[session.ModelIndex()], mesh, session.DrawnProfile(),
                                    state.builtSecondUvSet, from, to);
}

/// The meshes a step kept the actor for, written onto it as they now stand.
/// False when one could not be: the actor is owed the rebuild then.
bool WriteKept(const DocumentState& state, renderer::RenderService& service, const model::Actor* actor,
               std::span<const u32> meshes) {
    const edit::EditSession& session = *state.edit;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!actor)
        return false;
    const u32 second = state.builtSecondUvSet.value_or(1);
    for (const u32 mesh : meshes) {
        if (mesh >= model.meshes.size() || mesh >= state.drawn->Parts().size())
            return false;
        for (const u32 part : state.drawn->Parts()[mesh])
            if (!state.drawn->WriteGeometry(service, actor->handle, part, model.meshes[mesh], second))
                return false;
    }
    return true;
}

/// Whether the actor plays the pose stages baked into its tracks: everywhere
/// but where the editor poses the model itself (`FeedPose`) or rests it.
bool BakesStages(const DocumentState& state) {
    return state.mode != ViewerMode::Edit ||
           (state.workspace != Workspace::Animations && !RestsTheModel(state.workspace));
}

/// The view's hidden, frozen and see-through geosets, carried from the old
/// actor's numbering to the new one's through the meshes they were: old geoset
/// -> its mesh then -> @p meshRemap -> that mesh's geoset now. An absorbed mesh
/// leaves the set; an id no mesh owned stays as it was. With no remap the
/// meshes kept their numbers, and a profile mask may still have moved their
/// geosets.
void FollowMeshNumbering(DocumentState& state, const std::vector<u32>& meshRemap,
                         const std::vector<std::vector<u32>>& now) {
    const std::vector<std::vector<u32>>& then = state.drawn->Parts();
    if (then.empty() || (state.hiddenGeosets.empty() && state.frozenGeosets.empty() && state.seeThroughGeosets.empty()))
        return;
    if (meshRemap.empty() && then == now)
        return;
    std::vector<u32> identity;
    if (meshRemap.empty()) {
        identity.resize(then.size());
        for (u32 m = 0; m < identity.size(); ++m)
            identity[m] = m;
    }
    const std::vector<u32>& remap = meshRemap.empty() ? identity : meshRemap;
    const auto follow = [&](std::vector<i32>& set) {
        std::vector<i32> followed;
        for (const i32 id : set) {
            bool owned = false;
            for (u32 mesh = 0; mesh < then.size() && !owned; ++mesh) {
                const std::vector<u32>& was = then[mesh];
                const auto at = std::find(was.begin(), was.end(), static_cast<u32>(id));
                if (at == was.end())
                    continue;
                owned = true;
                const u32 to = mesh < remap.size() ? remap[mesh] : wem::kInvalidIndex;
                if (to >= now.size() || now[to].empty())
                    continue;
                const usize k = std::min<usize>(static_cast<usize>(at - was.begin()), now[to].size() - 1);
                followed.push_back(static_cast<i32>(now[to][k]));
            }
            if (!owned)
                followed.push_back(id);
        }
        std::sort(followed.begin(), followed.end());
        followed.erase(std::unique(followed.begin(), followed.end()), followed.end());
        set = std::move(followed);
    };
    follow(state.hiddenGeosets);
    follow(state.frozenGeosets);
    follow(state.seeThroughGeosets);
    // The same sets, renumbered, and no Hide of the user's to undo.
    if (state.edit)
        state.edit->FollowGeosetView(state.hiddenGeosets, state.frozenGeosets, state.seeThroughGeosets);
}

/// The map's node half for the actor already up, which the pose feed names
/// renderer nodes through: entering a workspace does not always rebuild.
void StampNodeMap(DocumentState& state) {
    if (!state.edit)
        return;
    const edit::EditSession& session = *state.edit;
    state.drawn->MapNodes(session.Document(), session.ModelIndex(), session.DrawnProfile());
    state.drawn->SetNodeNumbering(session.Numbering());
}

} // namespace

// ---- What the groups' files share with the core (host/host_shared.h) ----

/// "Editing as …" — and for `Generic`, what it is drawn as too, since that set
/// names no game and the view is its Reforged derive.
std::string EnteredLine(wem::ProfileId profile) {
    char line[256];
    if (profile == wem::ProfileId::Generic)
        std::snprintf(line, sizeof(line), i18n::tr("edit.entered_generic"),
                      i18n::tr(edit::ProfileNameKey(edit::DrawnProfile(profile))));
    else
        std::snprintf(line, sizeof(line), i18n::tr("edit.entered"), i18n::tr(edit::ProfileNameKey(profile)));
    return line;
}

/// The file the session writes beside: the `.wem` it saves to, else the file
/// it was opened from, while its folder is there; empty for neither.
std::filesystem::path BesideFile(const edit::EditSession& session, const DocumentState& state) {
    std::error_code error;
    if (!session.SavePath().empty() && std::filesystem::is_directory(session.SavePath().parent_path(), error))
        return session.SavePath();
    const std::filesystem::path& model = state.modelPath;
    if (!model.empty() && model.is_absolute() && std::filesystem::is_directory(model.parent_path(), error))
        return model;
    return {};
}

/// The Mesh workspace is up with an animation's pose chosen in its bar
/// (mesh_pose.h): the model stands in that pose rather than at its bind.
/// The Physics workspace on an `.m3` actor: the editor simulates the bodies,
/// so the actor's own rigid stage waits and the pose feed hands the mesh
/// their bones (EDIT_MODE_SC2_PHYSICS_PLAN.md U2). Its cloth runs on. So do
/// the Fracture's preview, whose pieces are the editor's bodies, and the Soft
/// Body tool, whose deform reads the document's pose.
bool HoldsNativeBodies(const DocumentState& state) {
    if (!state.edit || state.mode != ViewerMode::Edit || state.drawn->Arm() != edit::DrawnArm::M3)
        return false;
    if (state.workspace == Workspace::Physics)
        return true;
    return state.workspace == Workspace::Workshop &&
           ((state.workshop->tool == WorkshopState::Tool::Fracture && state.workshop->builtPreview != 0) ||
            state.workshop->tool == WorkshopState::Tool::SoftBody);
}

bool NativeBodiesHeld(const model::Actor& actor) {
    return (actor.pausedNativeStages & static_cast<u8>(model::NativeStage::Rigid)) != 0;
}

bool MeshPosed(DocumentState& state) {
    return state.edit && state.mode == ViewerMode::Edit && state.workspace == Workspace::Mesh &&
           edit::PoseShown(*state.edit, state.edit->State<edit::MeshPose>());
}

EditService::Impl::Impl()
    : feed(std::make_unique<FeedHost>()), physics(std::make_unique<PhysicsHost>()), fracture(std::make_unique<FractureHost>()), timeline(std::make_unique<TimelineHost>()), soft(std::make_unique<SoftHost>()) {}
EditService::Impl::~Impl() = default;

EditService::EditService(renderer::RenderService& service, DocumentManager& documents,
                         PlaybackController& playback, DocumentLoader& loader, io::LoadTaskRunner& tasks)
    : service_(service), documents_(documents), playback_(playback), loader_(loader), tasks_(tasks),
      noDocument_(std::make_unique<ReposeState>()), noWorkshop_(std::make_unique<WorkshopState>()),
      noMaterialColor_(LoadNoMaterialColor()),
      defaults_(std::make_unique<edit::EditDefaults>(edit::LoadEditDefaults())), impl_(std::make_unique<Impl>()) {
    impl_->optimize = LoadConversionOptimize();
    impl_->sc2Entry = LoadSc2EntryChoices();
}

EditService::~EditService() = default;

void EditService::UseBuiltInDefaults() {
    *defaults_ = {};
    keepDefaults_ = false;
    impl_->optimize = {};
    impl_->optimize.meshes = impl_->optimize.nodes = impl_->optimize.materials = impl_->optimize.keys = false;
    impl_->optimize.ask = false;
    impl_->sc2Entry = {};
    impl_->sc2Entry.dropHelpers = impl_->sc2Entry.exactKeys = impl_->sc2Entry.reduceKeys = false;
    impl_->sc2Entry.rebuildLimbs = impl_->sc2Entry.ask = false;
}

void EditService::SetOptimize(const ConversionOptimize& optimize, bool save) {
    impl_->optimize = optimize;
    if (save)
        SaveConversionOptimize(optimize);
}

std::optional<wem::OptimizeOptions> EditService::ConversionOptions() const {
    return edit::OptimizeOptionsOf(impl_->optimize, false);
}

bool EditService::EnterConverts() const {
    const Document* doc = documents_.Active();
    return doc && !doc->state.edit && !doc->state.interchangeDocument;
}

bool EditService::EntersStarCraft() const {
    if (!EnterConverts())
        return false;
    wem::ProfileId profile = wem::ProfileId::Count;
    Refusal(&profile);
    return wem::IsStarCraft(profile);
}

const Sc2EntryChoices& EditService::Sc2Entry() const {
    return impl_->sc2Entry;
}

void EditService::SetSc2Entry(const Sc2EntryChoices& choices, bool save) {
    impl_->sc2Entry = choices;
    if (save)
        SaveSc2EntryChoices(choices);
}

void EditService::KeepDefaults(bool settled) {
    if (!keepDefaults_)
        return;
    if (const edit::EditSession* session = Session())
        defaultsUnsaved_ |= edit::TakeFromSession(*defaults_, *session);
    if (defaultsUnsaved_ && settled) {
        edit::SaveEditDefaults(*defaults_);
        defaultsUnsaved_ = false;
    }
}

void EditService::SetNoMaterialColor(const Vector3f& color, bool save) {
    noMaterialColor_ = color;
    if (save)
        SaveNoMaterialColor(color);
    const DocumentState& state = documents_.ActiveState();
    if (state.edit)
        if (model::Actor* actor = playback_.FocusActor())
            PaintNoMaterial(state, *actor);
}

void EditService::PaintNoMaterial(const DocumentState& state, model::Actor& actor) const {
    actor.geosetColorScales.clear();
    for (const u32 geoset : state.geosetsWithoutMaterial)
        actor.geosetColorScales.push_back({static_cast<i32>(geoset), noMaterialColor_});
    // A frozen mesh is drawn dim, as 3ds Max greys one: still there to model
    // against, plainly not what a click takes. The scales multiply, so one
    // without a material is its colour dimmed.
    for (const i32 geoset : state.frozenGeosets)
        actor.geosetColorScales.push_back({geoset, Vector3f{kFrozenDim, kFrozenDim, kFrozenDim}});
}

void EditService::RepaintGeosets() {
    const DocumentState& state = documents_.ActiveState();
    if (state.edit)
        if (model::Actor* actor = playback_.FocusActor())
            PaintNoMaterial(state, *actor);
}

bool EditService::IsHd() const {
    return service_.EffectiveRenderMode(service_.SceneAt(documents_.ActiveScene())) == RenderMode::HD;
}

edit::EditRefusal EditService::Refusal(wem::ProfileId* profile) const {
    const DocumentState& state = documents_.ActiveState();
    // Already open: the gate has been passed and the button says so.
    if (state.edit) {
        if (profile)
            *profile = state.edit->Profile();
        return edit::EditRefusal::None;
    }
    return edit::EditRefusalForLoaded(state, playback_.FocusActor(), IsHd(), profile);
}

edit::EditSession* EditService::Session() {
    Document* doc = documents_.Active();
    return doc ? doc->state.edit.get() : nullptr;
}

const edit::EditSession* EditService::Session() const {
    const Document* doc = documents_.Active();
    return doc ? doc->state.edit.get() : nullptr;
}

Workspace EditService::ActiveWorkspace() const {
    // A Preview document has one workspace whatever the field says, so a tab
    // switched away from mid-edit cannot report a workspace it is not showing.
    const DocumentState& state = documents_.ActiveState();
    return state.mode == ViewerMode::Edit ? state.workspace : Workspace::Preview;
}

bool EditService::Enter(const ConversionOptimize& optimize) {
    const ConversionOptimize saved = impl_->optimize;
    impl_->optimize = optimize;
    const bool entered = Enter();
    impl_->optimize = saved;
    return entered;
}

bool EditService::Enter() {
    Document* doc = documents_.Active();
    if (!doc)
        return false;
    DocumentState& state = doc->state;
    // Already in, which a `.wem` is from the moment it opened: the line that
    // said so stands.
    if (state.edit)
        return true;
    SetStatus({});

    model::Actor* actor = playback_.FocusActor();
    wem::ProfileId profile = wem::ProfileId::Count;
    const edit::EditRefusal refusal = edit::EditRefusalForLoaded(state, actor, IsHd(), &profile);
    if (refusal != edit::EditRefusal::None) {
        SetStatus(i18n::tr(edit::EditRefusalKey(refusal)));
        std::fprintf(stderr, "[viewer] Edit Mode refused: %s\n", status_.c_str());
        return false;
    }

    std::optional<wem::Document> buffer;
    std::string optimized;
    if (state.interchangeDocument) {
        // A `.wem` already IS a document, so the buffer is a copy of the one
        // the tab was opened from: every profile and every name in it.
        // Converting the actor back would go through the `toMdx` it was drawn
        // by — one profile, and none of what MDX has no field for.
        buffer = state.interchangeDocument->document;
    } else {
        auto* source = dynamic_cast<model::IModelSource*>(actor->animation.Source().get());
        if (!source)
            return false;

        // Synchronous, unlike a file open: a Warcraft III conversion is
        // milliseconds, and running it on the task thread would have the converter
        // reading the very adapter the render thread is drawing.
        io::WemExportOptions options;
        options.documentName = io::PathToUtf8(state.modelPath.stem());
        // A shipped `.m3` is not optimized: its rig and its regions are what the
        // game reads back, and what an export must write as they were (S3.1).
        // It is laid out to be edited, which the export writes back as the file.
        if (!wem::IsStarCraft(profile))
            options.optimize = edit::OptimizeOptionsOf(impl_->optimize, true);
        options.m3ForEditing = true;
        // The tier the model is being read from: a Definitive model enters as
        // the Definitive profile, and keeps its art when it is saved.
        options.artTier = service_.EffectiveArtTier();
        // A `.m3` enters as the game of the install it came out of; a loose
        // one goes by its version (EDIT_MODE_SC2_PROFILE_PLAN.md P8).
        if (state.sourceGame != wem::ProfileId::Count)
            options.m3Profile = state.sourceGame;
        io::WemExportResult exported =
            io::ExportModelToWem(*source, service_.Scene().ActiveContentProvider(), options);
        if (!exported.ok()) {
            SetStatus(exported.error);
            std::fprintf(stderr, "[viewer] Edit Mode: conversion FAILED: %s\n", exported.error.c_str());
            return false;
        }
        // Said even when nothing went: a model whose FaceFX actor could not be
        // read keeps every node, and that is the line that says why.
        if (const std::string said = exported.optimized ? io::DescribeOptimizeReport(*exported.optimized)
                                                         : std::string();
            !said.empty())
            std::printf("[viewer] Edit Mode: optimized: %s\n", said.c_str());
        if (exported.optimized && exported.optimized->changed()) {
            const wem::OptimizeReport& report = *exported.optimized;
            char line[256];
            std::snprintf(line, sizeof(line), i18n::tr("edit.optimized"), report.meshesMerged,
                          report.meshesRemoved, report.nodesRemoved, report.slotsMerged + report.slotsRemoved,
                          report.keysRemoved);
            optimized = line;
        }
        // A lossy conversion that succeeded and one that failed are different
        // states, and this is the one the user can act on. Said at the moment the
        // conversion was asked for, which is the only moment it can be explained.
        if (!exported.diagnostics.empty())
            std::fprintf(stderr, "[viewer] Edit Mode: %zu conversion diagnostic(s)\n%s",
                         exported.diagnostics.size(),
                         io::DescribeWemDiagnostics(exported.diagnostics).c_str());

        profile = PickProfile(*exported.document, IsHd());
        // The predicate again, now against what the converter actually produced.
        // It can only fail if `fromMdx` stopped declaring what it drew, which is
        // worth reporting rather than drawing a model from a document nobody holds.
        const edit::EditRefusal after = edit::EditRefusalFor(*exported.document, profile);
        if (after != edit::EditRefusal::None) {
            SetStatus(i18n::tr(edit::EditRefusalKey(after)));
            std::fprintf(stderr, "[viewer] Edit Mode refused after conversion: %s\n", status_.c_str());
            return false;
        }
        buffer = std::move(*exported.document);
        // A shipped `.m3` is prepared by its own set instead: Max's dead
        // helpers, its keys, and the limbs Max held by IK
        // (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R5, R6). Still before anything
        // journals, as the optimize above.
        if (wem::IsStarCraft(profile) && impl_->sc2Entry.any()) {
            edit::Sc2EntryReport sum;
            for (u32 m = 0; m < buffer->models.size(); ++m) {
                const edit::Sc2EntryReport one = edit::PrepareSc2Entry(*buffer, m, impl_->sc2Entry);
                sum.helpersDropped += one.helpersDropped;
                sum.keysBefore += one.keysBefore;
                sum.keysAfter += one.keysAfter;
                sum.limbs.rebuilt += one.limbs.rebuilt;
                for (const edit::IkRebuiltLimb& limb : one.limbs.limbs)
                    std::printf("[viewer] Edit Mode: limb '%s': %s\n", limb.name.c_str(),
                                limb.skipped.empty() ? "rebuilt" : limb.skipped.c_str());
            }
            if (sum.helpersDropped + sum.limbs.rebuilt != 0 || sum.keysAfter != sum.keysBefore) {
                char line[256];
                std::snprintf(line, sizeof(line), i18n::tr("edit.sc2_prepared"), sum.helpersDropped,
                              sum.limbs.rebuilt,
                              static_cast<u32>(sum.keysBefore > sum.keysAfter ? sum.keysBefore - sum.keysAfter : 0));
                optimized = line;
            }
        }
    }

    // A `.wem` shown as a profile the editor does not edit — opened as
    // StarCraft II beside a Warcraft III set — is drawn as another file from
    // here on, so the mode follows it as it would a `.wem` opened as that one.
    if (state.interchangeDocument &&
        edit::DrawnProfile(profile) != edit::DrawnProfile(state.interchangeProfile))
        loader_.ApplyRenderMode(loader_.ForceHd() || io::WemProfileIsHd(edit::DrawnProfile(profile))
                                    ? RenderMode::HD
                                    : RenderMode::SD);

    // Named the document's default, as Make Active names it, so a saved `.wem`
    // opens as what was being edited. Always within one game: nothing converts.
    buffer->defaultProfile = profile;
    // One bind frame per node, and no rest turn left in `local.rotation`,
    // which no pivot rig writer reads (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO2).
    // The buffer conformed, before the session journals anything.
    for (wem::Model& model : buffer->models) {
        wem::SeedBindFrames(model.nodes);
        wem::FoldPivotRotations(model.nodes);
        // And the frames the model's own FaceFX actor fits at (BO7): its bind,
        // until a re-bind in Nodes moves one under it.
        edit::SeedFaceFxFit(model.nodes);
    }
    state.edit = std::make_unique<edit::EditSession>(std::move(*buffer), profile);
    edit::SeedSession(*state.edit, *defaults_);
    // A shape the Mesh tools make starts at its size in the document's units
    // (EDIT_MODE_SC2_PROFILE_PLAN.md S3.7).
    edit::ElementTools& tools = state.edit->ElementToolState();
    tools.primitiveSize = tools.primitiveSize * edit::EditSize(state.edit->Document(), 1.0f);
    state.edit->SetPhysicsCommit(&edit::SymmetricCommit);
    // By the session, not the state: the tabs' vector moves its documents.
    state.edit->SetDrawnStands([documents = &documents_, session = state.edit.get()](
                                   u32 mesh, const wem::Mesh& from, const wem::Mesh& to) {
        const DocumentState* owner = StateOf(*documents, session);
        return owner && KeepsActor(*owner, mesh, from, to);
    });
    // A set added from the other game's is made as that game's export makes
    // it, its baked maps and effects written beside the model.
    state.edit->State<edit::ProfileHooks>().crossing = [documents = &documents_, session = state.edit.get()](
                                                          wem::Document& document, wem::ProfileId profile,
                                                          const edit::CrossingChoices& choices,
                                                          wem::Diagnostics& report) {
        Document* doc = nullptr;
        for (i32 i = 0; i < documents->Count() && !doc; ++i)
            if (Document* at = documents->At(i); at && at->state.edit.get() == session)
                doc = at;
        if (!doc)
            return false;
        return CrossMaterialSet(document, profile, choices, doc->provider.get(),
                                BesideFile(*session, doc->state), report);
    };
    // The rig the model's actor fits, before any edit moves a bone under it.
    edit::NoteFaceFxRig(*state.edit);
    // A `.wem` on disk is what the buffer is a copy of, so Save writes back to
    // it. Anything else — an `.mdx`, a `.wem` out of a storage — has no file
    // that holds all of the buffer, and the first Save asks for one.
    std::error_code ec;
    if (state.interchangeDocument &&
        tools::ToLowerAscii(io::PathToUtf8(state.modelPath.extension())) == ".wem" &&
        std::filesystem::is_regular_file(state.modelPath, ec))
        state.edit->MarkSaved(state.modelPath);
    state.mode = ViewerMode::Edit;
    state.workspace = Workspace::Preview;
    state.autoRebuild = true;
    state.sinceLastEdit = 0.0f;
    if (!RebuildActor(*doc)) {
        state.edit.reset();
        state.mode = ViewerMode::Preview;
        return false;
    }

    SetStatus(EnteredLine(profile));
    std::printf("[viewer] %s\n", status_.c_str());
    if (!optimized.empty())
        SetStatus(status_ + "  " + optimized);
    return true;
}

bool EditService::EnterOpened() {
    const DocumentState& state = documents_.ActiveState();
    if (state.edit || !state.interchangeDocument)
        return false;
    wem::ProfileId profile = wem::ProfileId::Count;
    if (Refusal(&profile) != edit::EditRefusal::None ||
        edit::DrawnProfile(profile) != edit::DrawnProfile(state.interchangeProfile))
        return false;
    return Enter();
}

void EditService::CloseEditor() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return;
    // FIRST, while the workspace field still says where we are: leaving Nodes is
    // what restarts the transport, and clearing the field by hand would make
    // that a no-op and leave the model paused.
    SetWorkspace(Workspace::Preview);
    // What Reposing shows is of this buffer; its rules and its twin are the
    // document's and stay.
    SetReposeOpen(false);
    ReposeState& repose = *doc->state.repose;
    repose.measuring = false;
    repose.gesturing = false;
    repose.clip = wem::kInvalidIndex;
    repose.clipMs = 0;
    repose.clipScaled.clear();
    repose.tpose.solved = {};
    repose.tpose.score.reset();
    // A level left up in Preview was this buffer's ladder.
    doc->state.lodPreview = 0;
    // A tier the edited profile stated was the session's; the reload states
    // the file's own.
    if (io::WemProfileArtTier(doc->state.edit->DrawnProfile()))
        service_.Scene().ClearArtTier();
    doc->state.edit.reset();
    doc->state.mode = ViewerMode::Preview;
    SetStatus({});
    loader_.ReloadActiveModel();
}

bool EditService::Unsaved(i32 index) const {
    const Document* doc = documents_.At(index);
    return doc && doc->state.edit && doc->state.edit->Unsaved();
}

bool EditService::AnyUnsaved() const {
    for (i32 i = 0; i < documents_.Count(); ++i)
        if (Unsaved(i))
            return true;
    return false;
}

void EditService::MarkSaved(const std::filesystem::path& path) {
    edit::EditSession* session = Session();
    if (!session)
        return;
    session->MarkSaved(path);
    char line[512];
    std::snprintf(line, sizeof(line), i18n::tr("edit.saved"), io::PathToUtf8(path.filename()).c_str());
    SetStatus(line);
}

void EditService::ReportSaveFailed(const std::string& error) {
    char line[512];
    std::snprintf(line, sizeof(line), i18n::tr("edit.save_failed"), error.c_str());
    SetStatus(line);
}

void EditService::SetWorkspace(Workspace workspace) {
    Document* doc = documents_.Active();
    if (!doc)
        return;
    DocumentState& state = doc->state;
    const Workspace previous = state.workspace;
    if (previous == workspace)
        return;
    // Every way in -- a tab, a key, a shot -- asks the one predicate the rail
    // draws its tabs by.
    if (state.edit && !WorkspaceOffered(state.edit->Profile(), workspace))
        return;
    // A workspace switch applies an open gesture (§5.4); so does CloseEditor,
    // which switches to Preview first.
    if (state.edit)
        state.edit->Settle();
    LeaveWorkspace(state, previous);
    state.workspace = workspace;
    EnterWorkspace(*doc, workspace);
}

void EditService::LeaveWorkspace(DocumentState& state, Workspace workspace) {
    model::Actor* actor = playback_.FocusActor();
    switch (workspace) {
    case Workspace::Nodes:
    case Workspace::Mesh:
    case Workspace::Uv:
    case Workspace::Normals:
    case Workspace::Skin:
    case Workspace::Physics:
        // The preview goes back to rest with the workspace.
        if (workspace == Workspace::Physics) {
            impl_->physics->preview.Stop();
            ResetPhysicsPreview();
            ReleasePhysics();
            // The actor's own physics again, from the bones; the rebuild a body
            // edit owed is the one below.
            if (actor) {
                actor->pausedNativeStages = 0;
                actor->hostClothWorld = {};
            }
        }
        // The set the UV workspace was drawing goes back to 0: an authoring
        // set drawn in another workspace would be drawing the wrong thing
        // (EDIT_MODE_UV_DESIGN.md §9.1).
        if (workspace == Workspace::Uv && state.edit && state.edit->UvView().set != 0) {
            state.edit->UvView().set = 0;
            state.edit->RequestRebuild();
        }
        if (workspace == Workspace::Uv && actor)
            service_.ClearMeshElementFlags(actor->handle, renderer::core::kMeshElementSelected |
                                                              renderer::core::kMeshElementHovered |
                                                              renderer::core::kMeshElementSeam |
                                                              renderer::core::kMeshElementMark |
                                                              renderer::core::kMeshElementFlagged);
        if (actor) {
            actor->restPose = false;
            actor->holdClothDeform = false;
            // The weight view and the element states are this workspace's, and
            // every other one draws the model as it is
            // (EDIT_MODE_SKIN_DESIGN.md §2.2).
            if (workspace == Workspace::Skin) {
                service_.SetWeightView(actor->handle, renderer::core::WeightView{});
                service_.ClearMeshElementFlags(
                    actor->handle, renderer::core::kMeshElementSelected |
                                       renderer::core::kMeshElementHovered |
                                       renderer::core::kMeshElementLocked |
                                       renderer::core::kMeshElementFlagged);
            }
        }
        // A render view per mesh is not worth holding for a workspace that is
        // not up (§12.4).
        if (workspace == Workspace::Skin) {
            state.drawn->ClearVertices();
            state.drawn->SetNodes({});
            // The hand pose was this workspace's and the actor carries it; so
            // was Written as ▸ Classic, which built the actor from the classic
            // file (§11.2, §12.6). Both go with the workspace, and the rebuild
            // is what puts the session's own file back on screen.
            if (state.edit) {
                edit::PoseStripState& pose = state.edit->PoseStrip();
                const bool posed = !pose.deltas.empty();
                // A stress test running as the workspace goes put Stretch up;
                // the view the user had goes back with it, as its Stop does.
                if (pose.stress.restore)
                    state.edit->SkinView().view = pose.stress.viewBefore;
                pose.stress = {};
                edit::SetTestPose(pose, edit::TestPoseState{});
                // The overrides themselves are the overlay's to take back: its
                // next `Build` sees the workspace is gone and removes ITS
                // entries, which is not the same as emptying the vector (C23).
                if (posed || state.edit->SkinView().writtenAsClassic)
                    state.edit->MarkWritten();
            }
        }
        // The element levels' map is this workspace's (§4.2).
        if (workspace == Workspace::Mesh && !state.drawn->Elements().empty()) {
            state.drawn->ClearElements();
            state.drawn->TouchElements();
        }
        if (state.restorePlaying)
            playback_.SetPaused(false);
        break;
    case Workspace::Animations:
        if (actor) {
            actor->globalClockMs.reset();
            actor->globalClockHoldsEnd = false;
            actor->holdClothDeform = false;
            // The timeline's Loop was the actor's while the workspace was up; the
            // persisted policy is the user's, and every rebuild stamps it (§4.5).
            actor->ignoreNonLooping = playback_.LoopNonLooping();
        }
        state.timelinePose = {};
        if (state.edit)
            state.edit->Timeline().sequence = actor ? actor->animation.ActiveSequenceIndex() : -1;
        // Game preview is the timeline's: every other workspace poses the
        // document, and the rebuild puts it back on screen.
        if (state.edit && state.edit->Timeline().gamePreview) {
            state.edit->Timeline().gamePreview = false;
            state.edit->RequestRebuild();
        }
        if (state.restorePlaying)
            playback_.SetPaused(false);
        break;
    // The stage stops with the workspace; the model plays again, and the
    // rebuild below catches it up with every edit made there (§2.3).
    case Workspace::Effects:
        if (actor)
            actor->holdClothDeform = false;
        if (state.restorePlaying)
            playback_.SetPaused(false);
        break;
    case Workspace::Materials:
    case Workspace::Profiles:
    // The preview a Workshop left up goes at the next tick, which sees it is
    // no longer wanted (`WantedWorkshopPreview`).
    case Workspace::Workshop:
    case Workspace::Preview:
        break;
    }
    // Leaving an editing workspace is one of §10's rebuild moments. Materials
    // neither pauses nor rests the model — materials animate, and an edit is
    // judged in motion (EDIT_MODE_MATERIALS_DESIGN.md §2.2) — but leaving it is
    // a rebuild moment all the same.
    if (workspace != Workspace::Preview)
        SyncIfStale();
}

void EditService::EnsureGeosetElements() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit || !doc->state.drawn->Elements().empty())
        return;
    const edit::EditSession& session = *doc->state.edit;
    edit::DrawnFile& drawn = *doc->state.drawn;
    drawn.MapElements(session.Document(), session.ModelIndex(), session.DrawnProfile());
    drawn.TouchElements();
    // Of the actor on screen, which is the document's only while it is not
    // stale; else it is the rebuild's to make.
    if (session.Stale()) {
        drawn.ClearElements();
        return;
    }
    drawn.StampElements(session);
}

void EditService::EnterSkin(DocumentState& state) {
    edit::EditSession& session = *state.edit;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    session.SkinPicks().Resize(static_cast<u32>(model.meshes.size()));
    // At rest, whatever an undo stepped in another workspace put back.
    edit::SetTestPose(session.PoseStrip(), edit::TestPoseState{});
    // The Bone view needs a bone, and the first one is as good an opening as
    // the list's own first row (EDIT_MODE_SKIN_DESIGN.md §5.2).
    if (session.PrimaryBone() == wem::kInvalidNode) {
        for (u32 n = 0; n < model.nodes.nodes.size(); ++n) {
            if (model.nodes.nodes[n].kind == wem::NodeKind::Bone) {
                session.SetPrimaryBone(n);
                break;
            }
        }
    }
    // The map's vertex and node halves, for the actor that is already up: a
    // rebuild fills them again, and entering does not always cause one.
    state.drawn->MapVertices(session.Document(), session.ModelIndex(), session.DrawnProfile());
    state.drawn->MapNodes(session.Document(), session.ModelIndex(), session.DrawnProfile());
    // And the actor's bone streams become writable, so a command shows before
    // its rebuild (§11.6). A refusal is not an error: the picture then simply
    // waits the rebuild out, which is what every other workspace does.
    if (const model::Actor* hero = playback_.FocusActor())
        service_.EnableLiveSkin(hero->handle);
}

void EditService::EnterWorkspace(Document& doc, Workspace workspace) {
    DocumentState& state = doc.state;
    // Preview level is Mesh's and Preview's, which look at the model: every
    // other workspace edits the document, and so draws it (§8.3).
    if (workspace != Workspace::Mesh && workspace != Workspace::Preview && state.lodPreview != 0 && state.edit) {
        state.lodPreview = 0;
        state.edit->RequestRebuild();
    }
    switch (workspace) {
    case Workspace::Nodes:
    // Mesh stands still for Nodes' reason and two of its own: at rest a pivot
    // rig is drawn at its stored positions, which is what the pick is cast
    // against, and every surface shows the static values the form edits
    // (EDIT_MODE_MESH_DESIGN.md §2.2).
    case Workspace::Mesh:
    // UV picks on the same cast as Mesh does, so it stands still for the same
    // reason (EDIT_MODE_UV_PLAN.md §13.1).
    case Workspace::Uv:
    // And Normals, which picks as both do and shows shading at rest.
    case Workspace::Normals:
    // Skin opens at Rest, where every skin matrix of a pivot rig is the
    // identity and the posed cast is the stored positions; the pose strip
    // moves it from there (EDIT_MODE_SKIN_DESIGN.md §2.2, §11.1).
    case Workspace::Skin:
    // Physics fits and previews from rest (WEM_PHYSICS_DESIGN.md §9).
    case Workspace::Physics:
        // The rig Skin draws is its own (`SkinViewOptions::bones`, `depth`):
        // bones in x-ray, with the node view Nodes and Animations share left
        // as they have it.
        if (workspace == Workspace::Skin && state.edit)
            EnterSkin(state);
        // Nodes poses its constraints at rest through the pose feed, and
        // Physics its preview.
        if (workspace == Workspace::Nodes || workspace == Workspace::Physics)
            StampNodeMap(state);
        // The rest pose is the whole point of the workspace: the clock stops,
        // the actor is pinned at its bind, and `Tick` holds its cloth — a solver
        // keeps stepping while the clock is paused, and a cape drooping under a
        // skeleton meant to be at rest is not a rest pose. Held on the actor, not
        // through the global setting, which is the user's: saved to the ini,
        // shared by every tab, and never restored for a tab closed from here.
        state.restorePlaying = !playback_.IsPaused();
        playback_.SetPaused(true);
        service_.SetActiveScene(doc.scene);
        service_.RewindScene();
        service_.SceneAt(doc.scene).SetPlaybackState(PlaybackState::Paused);
        break;
    case Workspace::Animations:
        // The model stops at the playhead (EDIT_MODE_ANIMATIONS_DESIGN.md
        // §2.2): the transport is recorded as Nodes records it and paused, and
        // `Tick` poses the actor and holds its cloth and global clock.
        state.restorePlaying = !playback_.IsPaused();
        playback_.SetPaused(true);
        ResolveTimelineClip(state);
        state.timelinePose = {};
        state.timelineEffects = {};
        StampNodeMap(state);
        break;
    // The view shows the stage, not the model (EDIT_MODE_EFFECTS_DESIGN.md
    // §2.2): the model's clock stops and its cloth holds, its rebuilds wait
    // for the way out (`Tick`), and the selection resolves to an effect.
    case Workspace::Effects:
        state.restorePlaying = !playback_.IsPaused();
        playback_.SetPaused(true);
        if (model::Actor* actor = playback_.FocusActor())
            actor->holdClothDeform = true;
        if (state.edit) {
            edit::EditSession& session = *state.edit;
            const u32 primary = session.Selection().Primary();
            const u32 effect = edit::ResolveEffect(session.Document(), session.ModelIndex(), session.DrawnProfile(),
                                                   primary);
            if (effect != wem::kInvalidNode && effect != primary)
                session.FollowSelection(effect);
        }
        break;
    // Profiles neither stops nor rests the model: a set is judged the way it
    // draws, animated.
    case Workspace::Materials:
    case Workspace::Profiles:
    case Workspace::Preview:
        break;
    // The Workshop plays too: its preview is a donor animation in motion.
    case Workspace::Workshop:
        TouchWorkshop();
        break;
    }
}

std::optional<wem::ProfileId> EditService::SkinAs(const DocumentState& state) const {
    // Only in the Skin workspace, and only where the session is not already
    // showing the classic file: a Classic session's item is greyed (§12.6).
    if (state.workspace != Workspace::Skin || !state.edit)
        return std::nullopt;
    if (state.edit->DrawnProfile() == wem::ProfileId::Wc3Classic)
        return std::nullopt;
    if (!state.edit->SkinView().writtenAsClassic)
        return std::nullopt;
    return wem::ProfileId::Wc3Classic;
}

/// The Skin workspace's pose (§11.1): Rest, or an animation at a time. Rest is
/// the actor's own `restPose`, which `Tick` asserts, so there is nothing to do
/// for it; Animation is the same recipe Animations uses.
void EditService::TickSkinPose(DocumentState& state, model::Actor& actor) {
    edit::EditSession& session = *state.edit;
    edit::PoseStripState& pose = session.PoseStrip();
    const wem::Document& document = session.Document();
    // The strip owns the clock in this workspace: entering it paused playback
    // (the rest pose is the point), and ▶ is what starts it again.
    const bool wantPlaying = !pose.rest && pose.playing;
    if (playback_.IsPaused() == wantPlaying)
        playback_.SetPaused(!wantPlaying);
    if (pose.rest) {
        actor.globalClockMs = 0;
        return;
    }
    if (!edit::IsModelClip(document, session.ModelIndex(), pose.clip)) {
        // A clip deleted since is no clip: the strip falls back to Rest rather
        // than to a pose nobody asked for.
        pose.rest = true;
        pose.playing = false;
        return;
    }
    const wem::Clip& clip = document.clips[pose.clip];
    const u32 duration = edit::ClipMs(clip);
    const i32 sequence =
        edit::IsGlobalLoop(clip)
            ? -1
            : state.drawn->Sequence(document, session.ModelIndex(), session.DrawnProfile(), pose.clip);

    edit::PoseRequest request;
    request.sequence = sequence;
    request.globalLoop = edit::IsGlobalLoop(clip);
    if (pose.playing) {
        // Playing: the scene's clock drives it, and the strip's slider follows
        // the play rather than driving it.
        request.clock = edit::PoseRequest::Clock::Free;
        actor.globalClockMs.reset();
        if (request.globalLoop) {
            const i32 now = service_.Scene().GetAnimationTime() - actor.animation.BirthTimeMs();
            pose.ms = duration > 0 ? static_cast<u32>(std::max(now, 0)) % duration : 0;
            return;
        }
        const std::vector<SequenceInfo> seqs = actor.animation.Sequences();
        if (sequence >= 0 && sequence < static_cast<i32>(seqs.size())) {
            const i32 frame = actor.animation.TimeMs() - seqs[static_cast<usize>(sequence)].startMs;
            pose.ms = std::min(static_cast<u32>(std::max(frame, 0)), duration);
        }
        return;
    }
    pose.ms = std::min(pose.ms, duration);
    request.ms = pose.ms;
    request.clock = edit::PoseRequest::Clock::Pin;
    edit::PoseActorAt(actor, request);
}

/// The Mesh workspace's pose (mesh_pose.h): an animation at a time, pinned as
/// the Skin strip pins a still one. Rest is the actor's `restPose`, which
/// `Tick` asserts; only a chosen pose comes here.
void EditService::TickMeshPose(DocumentState& state, model::Actor& actor) {
    edit::EditSession& session = *state.edit;
    edit::MeshPose& pose = session.State<edit::MeshPose>();
    const wem::Document& document = session.Document();
    // The pose feed names renderer nodes through the build's map, which the
    // last rebuild may not have kept for this workspace.
    if (state.drawn->NodeNumbering() != session.Numbering() || state.drawn->NodeHandles().empty())
        StampNodeMap(state);
    // A still picture: the clock stays where the bar put it.
    if (!playback_.IsPaused())
        playback_.SetPaused(true);
    const wem::Clip& clip = document.clips[pose.clip];
    pose.ms = std::min(pose.ms, edit::ClipMs(clip));
    edit::PoseRequest request;
    request.sequence = edit::IsGlobalLoop(clip) ? -1
                                                : state.drawn->Sequence(document, session.ModelIndex(),
                                                                        session.DrawnProfile(), pose.clip);
    request.globalLoop = edit::IsGlobalLoop(clip);
    request.ms = pose.ms;
    request.clock = edit::PoseRequest::Clock::Pin;
    edit::PoseActorAt(actor, request);
    pose.pinned = true;
}

bool EditService::Apply() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    doc->state.edit->Settle();
    return RebuildActor(*doc);
}

u32 EditService::LodPreview() const {
    const Document* doc = documents_.Active();
    return doc && doc->state.edit ? doc->state.lodPreview : 0;
}

const char* EditService::LodPreviewBlocked() const {
    const Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return nullptr;
    const edit::EditSession& session = *doc->state.edit;
    if (!edit::WritesLevelLadder(session.DrawnProfile()))
        return "edit.mesh.lods.m3";
    if (io::MdxVersionForWemProfile(session.DrawnProfile()) <= 800)
        return "edit.mesh.lods.classic";
    if (!LodSimplifierAvailable())
        return "edit.mesh.lods.nomeshopt";
    const std::vector<wem::Model>& models = session.Document().models;
    if (session.ModelIndex() >= models.size() || !models[session.ModelIndex()].lodExport.generate)
        return "viewport.lod.generate_off";
    return nullptr;
}

void EditService::SetLodPreview(u32 level) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit || doc->state.lodPreview == level)
        return;
    edit::EditSession& session = *doc->state.edit;
    // The element levels are off while the drawn meshes are not the
    // document's; an open gesture is applied first, as a level switch does.
    session.Settle();
    session.SetLevel(edit::MeshLevel::Mesh);
    doc->state.lodPreview = std::min<u32>(level, 3);
    RebuildActor(*doc, /*forced=*/true);
}

bool EditService::RebuildNow() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    return RebuildActor(*doc, /*forced=*/true);
}

void EditService::SettleSwitchedAway() {
    const edit::EditSession* active = Session();
    const u64 now = active ? active->Serial() : 0;
    if (now == activeSession_)
        return;
    // Applied into the gesture's own session; that document is left with a
    // rebuild request past the one it was built at, and rebuilds when it is
    // active again.
    for (i32 i = 0; i < documents_.Count() && activeSession_ != 0; ++i) {
        Document* doc = documents_.At(i);
        if (doc && doc->state.edit && doc->state.edit->Serial() == activeSession_)
            doc->state.edit->Settle();
    }
    activeSession_ = now;
}

void EditService::SyncIfStale() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit || !doc->state.edit->Stale())
        return;
    if (SyncCameras(doc->state, playback_))
        return;
    RebuildActor(*doc);
}

void EditService::Tick(f32 dt) {
    SettleSwitchedAway();
    PollBake();
    Document* doc = documents_.Active();
    ApplyTimelineSpeed(doc);
    if (!doc)
        return;
    DocumentState& state = doc->state;
    if (!state.edit)
        return;
    // What a step kept the actor for, onto it before anything below reads it
    // (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3); the rebuild, where it cannot be.
    if (const std::vector<u32> kept = state.edit->TakeKeptWrites(); !kept.empty())
        if (!WriteKept(state, service_, playback_.FocusActor(), kept))
            state.edit->RequestRebuild();

    // Re-asserted per frame rather than stamped once: a rebuild hands back a
    // new actor, and a document switched away from and back keeps its workspace.
    // Animations holds the cloth as Nodes does: a solver keeps stepping while
    // the clock is paused (EDIT_MODE_ANIMATIONS_DESIGN.md §2.2).
    if (model::Actor* actor = playback_.FocusActor()) {
        // Skin rests the model only while its strip says Rest: the Animation
        // pose is the whole point of the other radio (§11.1).
        // So does Mesh, while its bar names an animation.
        const bool posed =
            (state.workspace == Workspace::Skin && !state.edit->PoseStrip().rest) || MeshPosed(state);
        actor->restPose = (RestsTheModel(state.workspace) && !posed) || SoftToolRests(state);
        // A host's own deforms -- the Test's cloths -- are what the view is for.
        actor->holdClothDeform =
            (RestsTheModel(state.workspace) || state.workspace == Workspace::Animations) && actor->hostDeforms.empty();
        actor->pausedNativeStages = HoldsNativeBodies(state) ? static_cast<u8>(model::NativeStage::Rigid) : u8{0};
        // Anim Layers owns the actor's sequence and global clock while it is
        // up; left, the scene's clock has them back. First, so a workspace
        // that pins them itself below has the last word.
        const bool layering = state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop &&
                              state.workshop->tool == WorkshopState::Tool::AnimLayers;
        if (layering) {
            TickWorkshopLayers(state, *actor, dt);
        } else if (state.workshop->layersPinned) {
            actor->globalClockMs.reset();
            state.workshop->layersPinned = false;
        }
        // The Soft Body tool pins them too while it is up, and gives them back
        // the same way.
        if (!SoftToolUp(state) && state.workshop->soft.pinned) {
            actor->globalClockMs.reset();
            state.workshop->soft.pinned = false;
        }
        // The Mesh bar's pose gives the clock back the same way, before a
        // workspace below pins it for itself.
        if (edit::MeshPose& left = state.edit->State<edit::MeshPose>(); left.pinned && !MeshPosed(state)) {
            actor->globalClockMs.reset();
            left.pinned = false;
        }
        if (state.mode == ViewerMode::Edit && state.workspace == Workspace::Animations)
            TickTimeline(state, *actor);
        if (state.mode == ViewerMode::Edit && state.workspace == Workspace::Skin)
            TickSkinPose(state, *actor);
        if (MeshPosed(state))
            TickMeshPose(state, *actor);
        TickPhysicsPreview(state, dt);
        TickSimulate(state, dt);
        TickFracture(state, dt);
        if (SoftToolUp(state)) {
            TickSoftTool(state, *actor, dt);
            state.workshop->soft.pinned = true;
        }
        FeedPose(state, *actor);
        FeedNativeCloth(state, *actor);
        ApplyStagePreview(state, *actor);
    }
    if (state.mode == ViewerMode::Edit && state.workspace == Workspace::Nodes && state.repose->open) {
        RefreshTPoseTool();
        RefreshReposeReport();
    }

    // The stage is what the view shows in Effects: the model's rebuilds, all
    // five of them, wait for the way out (EDIT_MODE_EFFECTS_PLAN.md C1).
    if (state.mode == ViewerMode::Edit && state.workspace == Workspace::Effects)
        return;
    // The Workshop's preview is a view too: built when it changes, dropped
    // when the workspace goes.
    if (WantedWorkshopPreview(state) != state.workshop->builtPreview) {
        // A spawn that fails is not retried every frame.
        if (!RebuildActor(*doc, /*forced=*/true))
            state.workshop->builtPreview = WantedWorkshopPreview(state);
        return;
    }
    // Written as ▸ Classic is a view, not an edit, so it moves no revision:
    // the actor is rebuilt from the file it asks for as soon as it differs
    // from the one the actor was built from (§12.6) -- the toggle either way,
    // and leaving the workspace with it on.
    if (state.mode == ViewerMode::Edit && SkinAs(state) != state.builtSkinAs) {
        RebuildActor(*doc);
        return;
    }
    // Clay is a view too: on or off, or left behind with the workspace.
    if (WantsClay(state) != state.builtClay) {
        RebuildActor(*doc);
        return;
    }
    // The same for the pose stages, on a model that has one.
    const wem::Document& document = state.edit->Document();
    const u32 model = state.edit->ModelIndex();
    if (BakesStages(state) != state.builtStagesBaked && model < document.models.size() &&
        std::any_of(document.models[model].poseStages.begin(), document.models[model].poseStages.end(),
                    [](const wem::PoseStage& s) { return s.enabled; })) {
        RebuildActor(*doc);
        return;
    }
    // A geometry change's rebuild, at once (§6.4), and one a document left
    // with when it was switched away from. Where it reshaped meshes and
    // nothing else, they are drawn again in the actor on screen
    // (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3, T1).
    // A full rebuild out off the frame lands when it is done (§4.7); until
    // then the actor on screen plays on.
    if (LandOffFrame(*doc))
        return;
    if (state.edit->RebuildSerial() != state.builtRequest) {
        if (!RedrawReshaped(*doc) && !StartOffFrame(*doc, /*forced=*/true))
            RebuildActor(*doc, /*forced=*/true);
        return;
    }
    if (!state.edit->Stale()) {
        state.sinceLastEdit = 0.0f;
        return;
    }
    if (BehindByBodies(state, playback_.FocusActor()))
        return;
    // A camera moved, and nothing the actor draws: it is handed the cameras at
    // once and plays on, where a rebuild would restart it.
    if (SyncCameras(state, playback_))
        return;
    if (!state.autoRebuild)
        return;
    state.sinceLastEdit += dt;
    if (state.sinceLastEdit >= kRebuildDelaySeconds && !StartOffFrame(*doc, /*forced=*/false))
        RebuildActor(*doc);
}

bool EditService::StageBuild(DocumentState& state, io::WemDocument& staged, io::WemMdxOptions& mdx,
                             const wem::StageHooks& hooks) {
    edit::EditSession* session = state.edit.get();
    const wem::ProfileId drawn = session->DrawnProfile();
    staged.document = session->Document();
    // A model made in the editor has no file to be named after, so it is named
    // by what it calls itself — the only name it has until the first Save.
    staged.name = state.modelPath.empty() ? staged.document.name
                                          : io::PathToUtf8(state.modelPath.filename());
    // `Generic` is drawn as its own set derived to Reforged, in the copy and
    // never in the buffer (§1.1).
    if (!edit::StageDrawnSet(staged.document, session->Profile())) {
        std::fprintf(stderr, "[viewer] Edit Mode: %s could not be derived as %s\n",
                     wem::Profile(session->Profile()).displayName, wem::Profile(drawn).displayName);
        return false;
    }
    // Written as ▸ Classic reaches the renderer here and nowhere else: the
    // actor is built from the classic file, so the viewport, every weight view
    // and the live skin all show it (§12.6).
    // Preview level (§8.3): the copy with the ladder made, as the export
    // makes it. A ladder that cannot be made says why and draws the document.
    // An `.m3` has no ladder to preview (EDIT_MODE_SC2_PROFILE_PLAN.md S3.5).
    if (state.lodPreview != 0 && !staged.document.models.empty() && edit::WritesLevelLadder(drawn)) {
        const u32 version = io::MdxVersionForWemProfile(drawn);
        const io::MdxLodResult ladder = io::GenerateLodLadder(
            staged.document, staged.document.models.front().lodExport, MakeLodSimplifier(), version);
        std::printf("[viewer] Mesh: preview level %u: %s\n", state.lodPreview, ladder.line.c_str());
        if (ladder.perLevel == 0)
            state.lodPreview = 0;
    }
    // Clay: the copy without the maps that hide what the normals do. Stamped
    // before the spawn, so a failed one is not retried every frame.
    state.builtClay = WantsClay(state);
    if (state.builtClay)
        StageClay(staged.document);
    // The Workshop's preview: a donor animation transferred into the copy.
    StageWorkshopPreview(state, staged.document);
    // Game preview (WEM_ANIMATION_RUNTIME_DESIGN.md §7.3): the copy baked as
    // its export bakes it, so the viewport shows what the game will play.
    if (session->Timeline().gamePreview) {
        io::WemStagingOptions options;
        options.oneSet = false;
        // A soft body is drawn by the host's deform here too, on the
        // document's own nodes (soft design §12).
        options.expandSoft = false;
        wem::Document baked;
        // Physics as the export runs it: afresh, from rest.
        StagePhysics bakePhysics;
        const wem::StageHooks bakeHooks = bakePhysics.Hooks();
        const io::WemStagingResult prepared =
            io::PrepareWemExport(staged.document, drawn, baked, options, &bakeHooks);
        if (prepared.ok() && prepared.document != &staged.document)
            staged.document = *prepared.document;
    }
    mdx.skinAs = SkinAs(state);
    mdx.bakeStages = BakesStages(state);
    mdx.stageHooks = &hooks;
    // The host skins a soft body's geosets itself, through its lumps.
    mdx.expandSoft = false;
    mdx.liveGeometry = true;
    state.builtStagesBaked = mdx.bakeStages;
    // The UV workspace draws the set it is working on, whatever the profile
    // writes (EDIT_MODE_UV_DESIGN.md §9.1): set 0 is already the first slot,
    // so only a set past it asks for anything. An `.m3` writes every set, and
    // its layers say which they read.
    if (session->UvView().set >= 1 && !wem::IsStarCraft(drawn))
        mdx.secondUvSet = session->UvView().set;
    state.builtSecondUvSet = mdx.secondUvSet;
    // Before the spawn, so a failed one is not retried every frame by `Tick`.
    state.builtSkinAs = mdx.skinAs;
    return true;
}

bool EditService::RebuildActor(Document& doc, bool forced) {
    DocumentState& state = doc.state;
    edit::EditSession* session = state.edit.get();
    if (!session)
        return false;

    service_.SetActiveScene(doc.scene);
    // Another profile is another file (Make Active, or its undo), and the mode
    // follows it as it would a `.wem` opened as that profile
    // (DocumentLoader::LoadModelInto). Only then: the entry keeps the mode the
    // model was being looked at in (§2).
    const wem::ProfileId drawn = session->DrawnProfile();
    if (const wem::ProfileId built = edit::DrawnProfile(session->BuiltProfile()); drawn != built) {
        loader_.ApplyRenderMode(loader_.ForceHd() || io::WemProfileIsHd(drawn) ? RenderMode::HD
                                                                               : RenderMode::SD);
        // The spawn states a Definitive profile's art tier; a profile that
        // states none gives up the one the last did.
        if (io::WemProfileArtTier(built) && !io::WemProfileArtTier(drawn))
            service_.Scene().ClearArtTier();
    }

    // What survives a rebuild, because a rebuild is not a reload (§10). The
    // free camera, the selection, the tracks and the workspace are not touched
    // at all (a model camera is the model's, re-read below); these two live on
    // the actor, which is about to be replaced.
    const model::Actor* previous = playback_.FocusActor();
    const u32 team = previous ? previous->teamColor : 0x000000FFu;
    const i32 sequence = previous ? previous->animation.ActiveSequenceIndex() : 0;
    // Only a rebuild that is CATCHING UP to an edit is measured against the
    // budget. The one on entry is the cold spawn — first mesh upload, empty
    // texture cache — and judging the incremental path by it would switch
    // auto-rebuild off for every document before a single edit was made.
    const bool catchingUp = session->Stale() && !forced;

    const auto started = std::chrono::steady_clock::now();
    // One out off the frame is older than this, and the next may try again.
    if (impl_->offFrame)
        impl_->offFrame->voided = true;
    impl_->offFrameDropped = 0;
    service_.Loader().RequestClearAll();

    // SpawnWemDocument takes the host's parsed document, which is what every
    // host with a profile dialog already has. The copy is the price of the
    // buffer staying the truth: the spawn converts it to a native model and
    // keeps nothing.
    io::WemDocument staged;
    io::WemMdxOptions mdx;
    StagePhysics spawnPhysics;
    const wem::StageHooks spawnHooks = spawnPhysics.Hooks();
    if (!StageBuild(state, staged, mdx, spawnHooks))
        return false;
    // Every mesh of the buffer, every skin profile of a World of Warcraft
    // document included: the picture is the buffer (EDIT_MODE §1.1). Its
    // export still writes the one the dialog names.
    model::Actor* hero = service_.Loader().SpawnWemDocument(staged, drawn, Matrix44f::identity(), mdx,
                                                            /*oneSet=*/false);
    const f32 earlierMs = std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(
                              std::chrono::steady_clock::now() - started)
                              .count();
    return LandActor(doc, hero, staged.document, team, sequence, catchingUp, session->RebuildSerial(), earlierMs);
}

bool EditService::LandActor(Document& doc, model::Actor* hero, const wem::Document& stagedDocument, u32 team,
                            i32 sequence, bool catchingUp, u32 request, f32 earlierMs) {
    const auto started = std::chrono::steady_clock::now();
    DocumentState& state = doc.state;
    edit::EditSession* session = state.edit.get();
    const wem::ProfileId drawn = session->DrawnProfile();
    if (!hero) {
        std::fprintf(stderr, "[viewer] Edit Mode: rebuild FAILED for %s\n",
                     io::PathToUtf8(state.modelPath).c_str());
        return false;
    }

    state.focusActor = hero->handle;
    // Where the walk drift had pushed the old actor, under the camera it pushed
    // along too; at the origin, the camera would look at where it no longer is.
    hero->worldTransform.data[3][0] += state.walkDrift.accumulated;
    hero->lodPin = state.lodPreview != 0 ? static_cast<i32>(state.lodPreview) : -1;
    hero->ignoreNonLooping = playback_.LoopNonLooping();
    hero->SetTeamColor(static_cast<u8>(team & 0xFFu), static_cast<u8>((team >> 8) & 0xFFu),
                       static_cast<u8>((team >> 16) & 0xFFu));
    playback_.RefreshSequences(state, hero, /*resetSelection=*/false);
    // In Animations the sequence is the timeline clip's, through the export's
    // own map: an animation added or deleted since the last build renumbers the
    // renderer's list, so the old actor's index can name another one (§4.4).
    const bool animating =
        state.mode == ViewerMode::Edit && state.workspace == Workspace::Animations;
    const i32 timelineSequence = animating ? TimelineSequence(state) : -1;
    const i32 restored = timelineSequence >= 0 ? timelineSequence : sequence;
    if (restored >= 0 && restored < static_cast<i32>(state.sequences.size()))
        hero->animation.SetActiveSequenceIndex(restored);
    const i32 previewed = state.workshop->previewSequence;
    if (previewed >= 0 && previewed < static_cast<i32>(state.sequences.size()))
        hero->animation.SetActiveSequenceIndex(previewed);
    // After the sequence: an animated camera samples the one now playing.
    playback_.RefreshCameraPresets(hero);
    // Skin rests the model only while its strip says Rest, as `Tick` asserts:
    // set here too, or the frame between the rebuild and the next tick drops a
    // posed model back to its bind (§11.1).
    const bool skinPosed =
        (state.workspace == Workspace::Skin && !session->PoseStrip().rest) || MeshPosed(state);
    hero->restPose = (RestsTheModel(state.workspace) && !skinPosed) || SoftToolRests(state);
    hero->holdClothDeform = RestsTheModel(state.workspace) || animating;
    // The new actor takes the old one's place and plays nothing for arriving
    // there, the frame before `Tick` poses it included.
    hero->events.Seek();
    // A rebuild would otherwise drop the model to frame 0 under a playhead that
    // says otherwise: the next `Tick` poses the new actor there (§4.4).
    state.timelinePose = {};
    if (animating && !playback_.IsPaused())
        PoseAtPlayhead(state, *hero);

    // The new actor's numbering, and what was keyed by the old one's carried
    // across: the view's hidden set is by geoset id, and a merge since the last
    // build renumbered the meshes those ids were (EDIT_MODE_MESH_DESIGN.md §8).
    edit::DrawnFile built;
    built.Map(session->Document(), session->ModelIndex(), drawn, hero);
    // A preview with nodes and meshes of its own (the Fracture's draft) is
    // posed and marked through the staged copy's numbering.
    if (state.workshop->builtPreview != 0 && state.workshop->tool == WorkshopState::Tool::Fracture)
        state.workshop->previewDrawn.Map(stagedDocument, session->ModelIndex(), drawn, hero);
    else
        state.workshop->previewDrawn.Clear();
    FollowMeshNumbering(state, session->MeshRemapSinceBuild(), built.Parts());
    state.drawn->SetParts(built.Parts(), built.PartSections());
    state.drawn->AdoptArm(built);
    // A preview level draws the ladder's geosets, which this map does not number.
    state.geosetsWithoutMaterial =
        state.lodPreview == 0
            ? edit::GeosetsWithoutMaterial(session->Document().models[session->ModelIndex()], built.Parts(),
                                           built.PartSections())
            : std::vector<u32>{};
    state.unseenAtStand = state.lodPreview == 0 ? edit::GeosetsUnseenAtStand(session->Document(),
                                                                               session->ModelIndex(), built.Parts())
                                                : std::vector<i32>{};
    PaintNoMaterial(state, *hero);
    // The Skin workspace's half of the map, which builds every mesh's render
    // view: asked for at a rebuild, never per frame, and only where it is read
    // (EDIT_MODE_SKIN_DESIGN.md §12.4).
    const bool skinning = state.workspace == Workspace::Skin;
    // A rebuild replaces the actor, and the new one is baked like any other
    // until it is told otherwise (§11.6).
    if (skinning)
        service_.EnableLiveSkin(hero->handle);
    if (skinning)
        state.drawn->MapVertices(session->Document(), session->ModelIndex(), drawn);
    else
        state.drawn->ClearVertices();
    // Reposing's preview reads the same map, in Nodes
    // (EDIT_MODE_REPOSING_DESIGN.md §3), so a rebuild while it is armed keeps
    // it; so does Anim Layers' preview, in the Workshop.
    const bool layering =
        state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::AnimLayers;
    const bool posing = skinning || state.repose->open || state.workspace == Workspace::Animations ||
                        state.workspace == Workspace::Nodes || state.workspace == Workspace::Physics || layering ||
                        MeshPosed(state);
    state.drawn->SetNodes(posing ? std::vector<u32>(built.NodeHandles().begin(), built.NodeHandles().end())
                                 : std::vector<u32>{});
    state.drawn->SetNodeNumbering(session->Numbering());
    // The element levels' map, for the same reason and only at a level
    // (EDIT_MODE_MODELLING_DESIGN.md §4.2): the new actor's drawn elements.
    const bool atLevel =
        (state.workspace == Workspace::Mesh && session->Level() != edit::MeshLevel::Mesh) ||
        state.workspace == Workspace::Uv || state.workspace == Workspace::Normals;
    // The same option the actor was built with, or the map would be the map of
    // geosets that were not drawn (EDIT_MODE_UV_PLAN.md C5).
    if (atLevel)
        state.drawn->MapElements(session->Document(), session->ModelIndex(), drawn, state.builtSecondUvSet);
    else
        state.drawn->ClearElements();
    state.drawn->TouchElements();
    state.drawn->StampElements(*session);
    ++state.rebuildSerial;

    const auto elapsed = std::chrono::steady_clock::now() - started;
    state.lastRebuildMs =
        std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(elapsed).count() + earlierMs;
    state.sinceLastEdit = 0.0f;
    // Before the budget check below: a request stands answered either way.
    state.builtRequest = request;
    state.builtGeneration = session->Generation();
    session->MarkBuilt();

    // The budget is measured, not assumed: above it the viewer stops rebuilding
    // this document on its own and the Apply button lights instead.
    if (catchingUp && state.lastRebuildMs > kRebuildBudgetMs && state.autoRebuild) {
        state.autoRebuild = false;
        std::fprintf(stderr, "[viewer] Edit Mode: rebuild took %.1f ms, past the %.0f ms budget — "
                             "auto-rebuild off for this document\n",
                     static_cast<double>(state.lastRebuildMs),
                     static_cast<double>(kRebuildBudgetMs));
    }
    return true;
}

bool EditService::StartOffFrame(Document& doc, bool forced) {
    DocumentState& state = doc.state;
    edit::EditSession* session = state.edit.get();
    // One at a time: until it lands or is dropped, the actor on screen plays on.
    if (impl_->offFrame)
        return true;
    // An actor to keep drawing, as the file it was drawn as; no gesture whose
    // live writes are its; edits that have not outrun the last two builds.
    const wem::ProfileId drawn = session ? session->DrawnProfile() : wem::ProfileId::Count;
    if (!session || !playback_.FocusActor() || session->HasLive() || impl_->offFrameDropped >= 2 ||
        edit::DrawnProfile(session->BuiltProfile()) != drawn)
        return false;
    if (!edit::ConvertsOffFrame(drawn))
        return false;
    const auto started = std::chrono::steady_clock::now();
    service_.SetActiveScene(doc.scene);
    auto staged = std::make_shared<io::WemDocument>();
    io::WemMdxOptions mdx;
    StagePhysics physics;
    const wem::StageHooks hooks = physics.Hooks();
    if (!StageBuild(state, *staged, mdx, hooks))
        return false;
    // What reads through the provider as it converts (a Generic document's
    // derived maps), or steps physics (a pose stage baked), stays on the frame.
    const bool baking = mdx.bakeStages && std::any_of(staged->document.models.begin(), staged->document.models.end(),
                                                      [](const wem::Model& model) {
                                                          return std::any_of(model.poseStages.begin(),
                                                                             model.poseStages.end(),
                                                                             [](const wem::PoseStage& stage) {
                                                                                 return stage.enabled;
                                                                             });
                                                      });
    if (baking || staged->document.defaultProfile == wem::ProfileId::Generic)
        return false;
    mdx.stageHooks = nullptr;
    const wem::ProfileId chosen = service_.Loader().SettleWemProfile(*staged, drawn);
    io::IContentProvider* provider = service_.Scene().ActiveContentProvider();
    Impl::OffFrameBuild job;
    job.session = session->Serial();
    job.generation = session->Generation();
    job.request = session->RebuildSerial();
    job.forced = forced;
    job.staged = staged;
    job.stagedMs = std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(
                       std::chrono::steady_clock::now() - started)
                       .count();
    job.built = std::async(std::launch::async, [staged, chosen, provider, mdx] {
        return io::BuildWemSource(*staged, chosen, {}, provider, nullptr, mdx, /*oneSet=*/false);
    });
    impl_->offFrame = std::move(job);
    return true;
}

bool EditService::LandOffFrame(Document& doc) {
    if (!impl_->offFrame)
        return false;
    if (impl_->offFrame->built.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return true;
    Impl::OffFrameBuild job = std::move(*impl_->offFrame);
    impl_->offFrame.reset();
    const io::WemSourceResult built = job.built.get();
    DocumentState& state = doc.state;
    edit::EditSession* session = state.edit.get();
    // Built from what the document no longer is, or under a rebuild made at
    // once since: dropped, and the next frame asks again.
    if (job.voided || !session || session->Serial() != job.session || session->Generation() != job.generation ||
        !built.ok()) {
        impl_->offFrameDropped += job.voided ? 0u : 1u;
        return false;
    }
    impl_->offFrameDropped = 0;
    service_.SetActiveScene(doc.scene);
    // What survives a rebuild (§10), off the actor it replaces.
    const model::Actor* previous = playback_.FocusActor();
    const u32 team = previous ? previous->teamColor : 0x000000FFu;
    const i32 sequence = previous ? previous->animation.ActiveSequenceIndex() : 0;
    const bool catchingUp = session->Stale() && !job.forced;
    const auto started = std::chrono::steady_clock::now();
    service_.Loader().RequestClearAll();
    model::Actor* hero = service_.Loader().SpawnWemSource(*job.staged, built, Matrix44f::identity());
    const f32 spawnMs = std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(
                            std::chrono::steady_clock::now() - started)
                            .count();
    if (LandActor(doc, hero, job.staged->document, team, sequence, catchingUp, job.request, job.stagedMs + spawnMs))
        std::printf("[viewer] Edit Mode: rebuilt off the frame, %.1f ms of it on the frame\n",
                    static_cast<double>(state.lastRebuildMs));
    return true;
}

bool EditService::RedrawReshaped(Document& doc) {
    DocumentState& state = doc.state;
    edit::EditSession* session = state.edit.get();
    model::Actor* actor = playback_.FocusActor();
    const std::optional<std::vector<u32>> reshaped = session ? session->ReshapedSinceBuild() : std::nullopt;
    // A view of other geometry than the document's is the rebuild's, as is an
    // actor drawn as another file or through no map of its own.
    const wem::ProfileId drawn = session ? session->DrawnProfile() : wem::ProfileId::Count;
    if (!actor || !reshaped || reshaped->empty() || state.lodPreview != 0 || session->Timeline().gamePreview ||
        state.workshop->builtPreview != 0 || edit::DrawnProfile(session->BuiltProfile()) != drawn ||
        !state.drawn->Live(edit::LiveKind::Geometry) || state.drawn->ElementsMeshNumbering() != session->MeshNumbering())
        return false;
    const u32 modelIndex = session->ModelIndex();
    const wem::Model& model = session->Document().models[modelIndex];
    for (const u32 mesh : *reshaped)
        if (mesh >= model.meshes.size() || mesh >= state.drawn->Parts().size() || edit::MeshFeedsTheSpawn(model, mesh))
            return false;

    const auto started = std::chrono::steady_clock::now();
    service_.SetActiveScene(doc.scene);
    // The document converted as a rebuild converts it, and nothing spawned.
    io::WemDocument staged;
    io::WemMdxOptions mdx;
    StagePhysics physics;
    const wem::StageHooks hooks = physics.Hooks();
    if (!StageBuild(state, staged, mdx, hooks))
        return false;
    const io::WemSourceResult built = io::BuildWemSource(staged, drawn, {}, service_.Scene().ActiveContentProvider(),
                                                         nullptr, mdx, /*oneSet=*/false);
    if (!built.ok() || !built.source)
        return false;
    // The parts must be the actor's: the same geosets of each mesh, as the
    // same regions.
    edit::DrawnFile next;
    next.MapSource(session->Document(), modelIndex, drawn, built.source.get());
    if (!state.drawn->SameParts(next))
        return false;
    std::vector<model::MeshData> meshes = built.source->GetMeshes();
    std::vector<model::SkinWeightData> skins = built.source->GetSkinWeights();
    const auto meshOf = [&](u32 part) -> const model::MeshData* {
        for (const model::MeshData& mesh : meshes)
            if (mesh.geosetId == static_cast<i32>(part))
                return &mesh;
        return nullptr;
    };
    const auto skinOf = [&](u32 part) -> const model::SkinWeightData* {
        for (const model::SkinWeightData& skin : skins)
            if (skin.geosetId == static_cast<i32>(part))
                return &skin;
        return nullptr;
    };
    for (const u32 mesh : *reshaped) {
        for (const u32 part : state.drawn->Parts()[mesh]) {
            const model::MeshData* replacement = meshOf(part);
            // A geoset half replaced is no picture at all: the rebuild then
            // draws every one again.
            if (!replacement || !service_.ReplaceGeoset(actor->handle, *replacement, skinOf(part)))
                return false;
        }
    }
    // The maps of what is drawn now, where they were made.
    if (!state.drawn->Elements().empty() || !state.drawn->Vertices().empty()) {
        std::vector<wem::DrawnElements> m3Elements;
        if (!edit::MapsElementsPerMesh(drawn))
            m3Elements = next.ElementsOf(session->Document(), modelIndex, drawn);
        for (const u32 mesh : *reshaped) {
            const std::vector<u32>& parts = state.drawn->Parts()[mesh];
            std::vector<wem::DrawnElements> elements =
                edit::MapsElementsPerMesh(drawn)
                    ? wem::MdxMeshElements(session->Document(), modelIndex, mesh, drawn, state.builtSecondUvSet)
                    : std::vector<wem::DrawnElements>{};
            for (usize k = 0; k < parts.size(); ++k) {
                if (!edit::MapsElementsPerMesh(drawn) && parts[k] < m3Elements.size())
                    state.drawn->ReplacePart(parts[k], std::move(m3Elements[parts[k]]));
                else if (k < elements.size())
                    state.drawn->ReplacePart(parts[k], std::move(elements[k]));
            }
        }
    }
    state.drawn->AdoptArm(next);
    state.drawn->TouchElements();
    state.drawn->StampElements(*session);
    ++state.rebuildSerial;
    const auto elapsed = std::chrono::steady_clock::now() - started;
    state.lastRebuildMs = std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(elapsed).count();
    std::printf("[viewer] Edit Mode: %zu mesh(es) redrawn in place on actor %u in %.1f ms\n", reshaped->size(),
                actor->handle, static_cast<double>(state.lastRebuildMs));
    state.sinceLastEdit = 0.0f;
    state.builtRequest = session->RebuildSerial();
    state.builtGeneration = session->Generation();
    session->MarkBuilt();
    return true;
}

const ConversionOptimize& EditService::Optimize() const {
    return impl_->optimize;
}

} // namespace whiteout::flakes
