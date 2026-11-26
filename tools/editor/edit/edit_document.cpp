#include "edit/edit_document.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/repose_state.h"
#include "documents/workshop_state.h"
#include "edit/drawn_file.h"
#include "edit/edit_defaults.h"
#include "edit/edit_document_impl.h"
#include "edit/physics_edits.h"
#include "edit/physics_modes.h"
#include "edit/edit_units.h"
#include "edit/rig_repose.h"
#include "edit/effect_clock.h"
#include "edit/effect_edits.h"
#include "edit/effect_stage_doc.h"
#include "edit/extent_edits.h"
#include "edit/extents_tool.h"
#include "edit/element_selection.h"
#include "edit/facefx_edit.h"
#include "edit/anim_layers.h"
#include "edit/anim_layers_cache.h"
#include "edit/anim_mix.h"
#include "edit/mesh_edits.h"
#include "edit/mesh_pose.h"
#include "edit/portrait.h"
#include "edit/pose_feed.h"
#include "edit/skin_edits.h"
#include "edit/sc2_entry.h"
#include "edit/skin_pose.h"
#include "edit/soft_state.h"
#include "edit/game_stage_preview.h"
#include "edit/timeline_range.h"
#include "edit/timeline_state.h"
#include "edit/tpose_edits.h"
#include "edit/wheel_commands.h"
#include "edit/physics_tune.h"
#include "export/corn_effect_build.h"
#include "export/m3_export.h"
#include "export/pose_stage_physics.h"
#include "export/sc2_corn_build.h"
#include "export/wc3_to_sc2_export.h"
#include "edit/profile_edits.h"
#include "edit/workshop_donor.h"
#include "export/lod_simplify.h"
#include "io/load_task.h"
#include "io/mdx_model_adapter.h"
#include "io/storage/storage_paths.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "renderer/core/weight_slots.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/model/model_template.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "string_util.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/anim/m3_math.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/physics/cloth_bake.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/rigging/tpose.h>

#include <algorithm>
#include <unordered_map>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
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

/// The paused timeline's effects (EDIT_MODE_EFFECTS_DESIGN.md §3.9, §3.11):
/// the steps a second a replay takes, the longest it looks back, and the cost
/// — a frame — past which a scrub is replayed once the playhead rests.
constexpr u32 kTimelineEffectRate = 60;
constexpr f32 kTimelineEffectLookback = 5.0f;
constexpr f32 kTimelineEffectBudgetMs = 16.0f;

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

/// Behind by bodies, joints and rigs alone while the actor's rigid stage
/// waits: the feed shows them, and the rebuild is owed to the way out (K5).
bool BehindByBodies(DocumentState& state, const model::Actor* actor) {
    if (!actor || !NativeBodiesHeld(*actor) || state.workspace != Workspace::Physics)
        return false;
    edit::EditSession& session = *state.edit;
    return session.Stale() &&
           session.Revision() - session.PendingEdits() >= session.State<edit::BodiesRevision>().at;
}

/// @p v of the document's space in an `.m3` actor's own, as the feed's frames.
Vector3f M3Point(const Vector3f& v) {
    const Matrix44f m = wem::M3FrameOf(Matrix44f::translation(v));
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

bool MeshPosed(DocumentState& state) {
    return state.edit && state.mode == ViewerMode::Edit && state.workspace == Workspace::Mesh &&
           edit::PoseShown(*state.edit, state.edit->State<edit::MeshPose>());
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

/// The Workshop's Soft Body is the tool up.
bool SoftToolUp(const DocumentState& state) {
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop &&
           state.workshop->tool == WorkshopState::Tool::SoftBody;
}

/// It rests the model too, while its strip is on no clip: its lumps are
/// measured against the bind (EDIT_MODE_SOFTBODY_DESIGN.md §10).
bool SoftToolRests(const DocumentState& state) {
    return SoftToolUp(state) && state.edit &&
           !edit::IsModelClip(state.edit->Document(), state.edit->ModelIndex(), state.workshop->soft.clip);
}

/// When the Soft Body tool poses the model itself: at its strip's clip and
/// playhead, or at rest (`SoftToolRests`) with no global loop playing. Its
/// lumps are stepped from that pose, so a global loop stands at its first
/// frame, as the bake's soft pass has it (`SoftSourcePose`): at the playhead,
/// the step would read its motion against the poses round it as the body's own.
edit::PoseTime SoftToolTime(const DocumentState& state) {
    const WorkshopState::Soft& soft = state.workshop->soft;
    edit::PoseTime at;
    if (edit::IsModelClip(state.edit->Document(), state.edit->ModelIndex(), soft.clip))
        at = edit::PoseTime{soft.clip, soft.ms, 0};
    else
        at.globals = false;
    return at;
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

// ---- The Mesh workspace's pose (mesh_pose.h): what the bar chose, as the views see it ----

bool edit::PoseShown(edit::EditSession& session, const edit::MeshPose& pose) {
    const wem::Document& document = session.Document();
    return !pose.rest && pose.clip < document.clips.size() && document.clips[pose.clip].model == session.ModelIndex();
}

bool edit::SyncViewPose(edit::ViewPose& view, edit::EditSession& session, bool shown) {
    const edit::MeshPose& want = session.State<edit::MeshPose>();
    if (!shown || !PoseShown(session, want)) {
        const bool moved = !view.Rest();
        view = {};
        return moved;
    }
    // Moved by the time and by any edit, a bone's included; never 0, which is
    // rest.
    u64 key = 0xcbf29ce484222325ull;
    for (const u64 part : {u64{want.clip}, u64{want.ms}, u64{session.Generation()}, session.Serial()})
        key = (key ^ part) * 0x100000001B3ull;
    key |= 1;
    if (key == view.key && !view.Rest())
        return false;
    view.skin = edit::PoseAt(session.Document(), session.ModelIndex(),
                             edit::PoseTime{want.clip, want.ms, static_cast<i32>(want.ms)});
    view.key = view.skin.empty() ? 0 : key;
    return true;
}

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
    status_.clear();

    model::Actor* actor = playback_.FocusActor();
    wem::ProfileId profile = wem::ProfileId::Count;
    const edit::EditRefusal refusal = edit::EditRefusalForLoaded(state, actor, IsHd(), &profile);
    if (refusal != edit::EditRefusal::None) {
        status_ = i18n::tr(edit::EditRefusalKey(refusal));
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
            status_ = exported.error;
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
            status_ = i18n::tr(edit::EditRefusalKey(after));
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
        const std::filesystem::path beside = BesideFile(*session, doc->state);
        if (wem::IsWc3(profile)) {
            const Wc3SetCrossing crossed = CrossMaterialsToWc3(document, profile, doc->provider.get(),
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
                        AddSc2CornTwins(document, profile, context, doc->provider.get(), report));
            return true;
        }
        Wc3ToSc2Options options;
        options.bake = choices.textures;
        const Sc2SetCrossing crossed =
            CrossMaterialsToSc2(document, profile, doc->provider.get(), beside.parent_path(), report, options);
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
        const Sc2EffectsCrossing made = CrossWc3EffectsToSc2(document, profile, doc->provider.get(),
                                                             beside.parent_path(), io::PathToUtf8(beside.stem()),
                                                             effects, report);
        std::printf("[viewer] %d emitter twin(s), %d PopcornFX fitted, %d written in, %d child model(s), %d map(s)\n",
                    made.twins, made.popcorn, made.writtenIn, made.childFiles, made.maps);
        return true;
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

    status_ = EnteredLine(profile);
    std::printf("[viewer] %s\n", status_.c_str());
    if (!optimized.empty())
        status_ += "  " + optimized;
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
    status_.clear();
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
    status_ = line;
}

void EditService::ReportSaveFailed(const std::string& error) {
    char line[512];
    std::snprintf(line, sizeof(line), i18n::tr("edit.save_failed"), error.c_str());
    status_ = line;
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
            impl_->preview.playing = false;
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

// ---- The Animations workspace's timeline ----------------------------------------

i32 EditService::TimelineSequence(const DocumentState& state) const {
    const edit::EditSession* session = state.edit.get();
    if (!session)
        return -1;
    const wem::Document& document = session->Document();
    const u32 clip = session->Timeline().clip;
    if (!edit::IsModelClip(document, session->ModelIndex(), clip) ||
        edit::IsGlobalLoop(document.clips[clip]))
        return -1;
    return state.drawn->Sequence(document, session->ModelIndex(), session->DrawnProfile(), clip);
}

void EditService::ResolveTimelineClip(DocumentState& state) {
    edit::EditSession* session = state.edit.get();
    if (!session)
        return;
    edit::TimelineState& timeline = session->Timeline();
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    model::Actor* actor = playback_.FocusActor();
    const i32 active = actor ? actor->animation.ActiveSequenceIndex() : -1;

    const bool kept = edit::IsModelClip(document, model, timeline.clip) && active == timeline.sequence;
    if (!kept) {
        timeline.keys.clear();
        timeline.ms = 0;
        const u32 playing =
            edit::ClipOfSequence(state.drawn->Sequences(document, model, session->DrawnProfile()), active);
        if (playing != wem::kInvalidIndex) {
            // The model stops where it was, so the playhead starts there.
            timeline.clip = playing;
            const std::vector<SequenceInfo> seqs = actor->animation.Sequences();
            if (active < static_cast<i32>(seqs.size())) {
                const i32 frame = actor->animation.TimeMs() - seqs[static_cast<usize>(active)].startMs;
                timeline.ms = static_cast<u32>(std::max(frame, 0));
            }
        } else {
            const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
            timeline.clip = !clips.animations.empty()   ? clips.animations.front()
                            : !clips.globalLoops.empty() ? clips.globalLoops.front()
                                                         : wem::kInvalidIndex;
        }
    }
    if (edit::IsModelClip(document, model, timeline.clip))
        timeline.ms = std::min(timeline.ms, edit::ClipMs(document.clips[timeline.clip]));
    // The timeline's clip is the source and the active sequence follows it —
    // cut to, not blended into, as every timeline switch is: the pose on screen
    // is the one being keyed.
    const i32 sequence = TimelineSequence(state);
    if (actor && sequence >= 0)
        actor->animation.CutToSequenceIndex(sequence);
    timeline.sequence = actor ? actor->animation.ActiveSequenceIndex() : -1;
}

void EditService::SetTimelineClip(u32 clip) {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session || !edit::IsModelClip(session->Document(), session->ModelIndex(), clip))
        return;
    if (TimelinePlaying())
        StopTimeline();
    edit::TimelineState& timeline = session->Timeline();
    if (timeline.clip != clip) {
        timeline.keys.clear();
        timeline.container = 0;
        // A range is a stretch of one animation.
        timeline.ranged = false;
    }
    timeline.clip = clip;
    timeline.ms = 0;
    doc->state.timelinePose = {};
    model::Actor* actor = playback_.FocusActor();
    const i32 sequence = TimelineSequence(doc->state);
    if (actor && sequence >= 0)
        actor->animation.CutToSequenceIndex(sequence);
    timeline.sequence = actor ? actor->animation.ActiveSequenceIndex() : -1;
}

void EditService::SeekTimeline(u32 ms) {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session)
        return;
    if (TimelinePlaying())
        StopTimeline();
    edit::TimelineState& timeline = session->Timeline();
    const wem::Document& document = session->Document();
    timeline.ms = edit::IsModelClip(document, session->ModelIndex(), timeline.clip)
                      ? std::min(ms, edit::ClipMs(document.clips[timeline.clip]))
                      : 0;
}

bool EditService::TimelinePlaying() const {
    return ActiveWorkspace() == Workspace::Animations && !playback_.IsPaused();
}

void EditService::PlayTimeline() {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session || ActiveWorkspace() != Workspace::Animations || TimelinePlaying())
        return;
    // A posed model must come from the current buffer (EDIT_MODE_DESIGN.md §10).
    SyncIfStale();
    model::Actor* actor = playback_.FocusActor();
    if (!actor)
        return;
    edit::TimelineState& timeline = session->Timeline();
    const wem::Document& document = session->Document();
    // From the end, a play starts over rather than holding the last frame.
    if (edit::IsModelClip(document, session->ModelIndex(), timeline.clip) &&
        timeline.ms >= edit::ClipMs(document.clips[timeline.clip]))
        timeline.ms = 0;
    // And outside its range, from the range's start (T1).
    if (edit::HasRange(timeline))
        timeline.ms = edit::RangedStart(timeline.ms, timeline.rangeFrom, timeline.rangeTo);
    PoseAtPlayhead(doc->state, *actor);
    // The pose is a jump and the play it starts is not: what sits on the
    // playhead is still to come.
    actor->events.PlayFrom(actor->animation.TimeMs());
    actor->globalClockMs.reset();
    playback_.SetPaused(false);
}

void EditService::StopTimeline() {
    Document* doc = documents_.Active();
    if (!doc || !TimelinePlaying())
        return;
    // The playhead is where `Tick` last followed the play to; the next `Tick`
    // poses there and pins the global loops to it again.
    playback_.SetPaused(true);
    doc->state.timelinePose = {};
}

edit::PoseTime EditService::PlayheadTime() const {
    edit::PoseTime when;
    const edit::EditSession* session = Session();
    const model::Actor* actor = playback_.FocusActor();
    if (!session || !actor)
        return when;
    const edit::TimelineState& timeline = session->Timeline();
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    when.globalMs = actor->globalClockMs
                        ? *actor->globalClockMs
                        : service_.Scene().GetAnimationTime() - actor->animation.BirthTimeMs();
    // As the actor shows it: a paused playhead at a global loop's end.
    when.holdLoopEnds = actor->globalClockMs && actor->globalClockHoldsEnd;
    // The blocking preview (T2): pose to pose. Game preview plays the game's
    // own runtime, which has no such switch.
    when.held = timeline.stepped && !timeline.gamePreview;
    if (edit::IsModelClip(document, model, timeline.clip) &&
        !edit::IsGlobalLoop(document.clips[timeline.clip])) {
        when.clip = timeline.clip;
        when.ms = timeline.ms;
        return when;
    }
    // On a global loop's timeline the actor's own sequence stays where it
    // was, and the sequence channels are read there.
    const edit::PoseTime own = ActorTime(documents_.Active()->state, *actor);
    when.clip = own.clip;
    when.ms = own.ms;
    return when;
}

edit::PoseTime EditService::ActorTime(const DocumentState& state, const model::Actor& actor) const {
    const edit::EditSession& session = *state.edit;
    edit::PoseTime when;
    when.globalMs = actor.globalClockMs ? *actor.globalClockMs
                                        : service_.Scene().GetAnimationTime() - actor.animation.BirthTimeMs();
    when.holdLoopEnds = actor.globalClockMs && actor.globalClockHoldsEnd;
    Impl::SoftPreview& kept = impl_->soft;
    if (const u64 key = (session.Serial() << 32) ^ session.Revision() ^
                        (static_cast<u64>(session.DrawnProfile()) << 56);
        kept.sequencesFor != key) {
        kept.sequencesFor = key;
        kept.clipSequence = state.drawn->Sequences(session.Document(), session.ModelIndex(), session.DrawnProfile());
    }
    const i32 sequence = actor.animation.ActiveSequenceIndex();
    when.clip = edit::ClipOfSequence(kept.clipSequence, sequence);
    const std::vector<SequenceInfo> seqs = actor.animation.Sequences();
    if (sequence >= 0 && sequence < static_cast<i32>(seqs.size()))
        when.ms = static_cast<u32>(
            std::max(actor.animation.TimeMs() - seqs[static_cast<usize>(sequence)].startMs, 0));
    return when;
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

void EditService::PoseAtPlayhead(DocumentState& state, model::Actor& actor) {
    const edit::TimelineState& timeline = state.edit->Timeline();
    state.timelinePose = {actor.handle, timeline.clip, timeline.ms};
    // The steps themselves are `PoseActorAt`, which the Skin workspace's pose
    // strip calls too (EDIT_MODE_SKIN_DESIGN.md §11.1). A global loop's time IS
    // the global clock, which the callers here pin themselves, so the clock is
    // left alone: `TickTimeline` re-asserts it every frame whether or not the
    // pose was re-run.
    edit::PoseRequest request;
    request.sequence = TimelineSequence(state);
    request.ms = timeline.ms;
    request.clock = edit::PoseRequest::Clock::Leave;
    edit::PoseActorAt(actor, request);
}

void EditService::ReplayTimelineEffects(DocumentState& state, model::Actor& actor) {
    edit::EditSession& session = *state.edit;
    const edit::TimelineState& timeline = session.Timeline();
    TimelineEffects& effects = state.timelineEffects;
    // An edit moves what the effects ride as much as the playhead does.
    const bool moving = effects.seenMs != timeline.ms || effects.seenGeneration != session.Generation();
    effects.seenMs = timeline.ms;
    effects.seenGeneration = session.Generation();
    const bool same = effects.actor == actor.handle && effects.clip == timeline.clip &&
                      effects.generation == session.Generation();
    if (same && effects.ms == timeline.ms && !effects.dropped)
        return;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const auto settle = [&] {
        effects.actor = actor.handle;
        effects.clip = timeline.clip;
        effects.ms = timeline.ms;
        effects.generation = session.Generation();
        effects.dropped = false;
    };
    // What one particle or trail edge lives: nothing older is on screen at the
    // playhead, so no more than that is replayed.
    const wem::NodeTree& tree = document.models[model].nodes;
    f32 life = 0.0f;
    for (const u32 node : edit::EffectNodes(document, model, session.DrawnProfile()))
        life = std::max(life, edit::EffectLifespan(tree.nodes[node], kTimelineEffectLookback));
    const i32 sequence = TimelineSequence(state);
    const std::vector<SequenceInfo> seqs = actor.animation.Sequences();
    // A model with no effect has nothing to replay, and a global loop's
    // timeline leaves the actor's own sequence where it was.
    if (life <= 0.0f || sequence < 0 || sequence >= static_cast<i32>(seqs.size())) {
        settle();
        return;
    }
    const SequenceInfo& seq = seqs[static_cast<usize>(sequence)];
    const i32 duration = std::max(seq.endMs - seq.startMs, 0);
    const i32 now = std::min(static_cast<i32>(timeline.ms), duration);
    const i32 window = static_cast<i32>(std::ceil(std::min(life, kTimelineEffectLookback) * 1000.0f));
    const bool loops = duration > 0 && (actor.ignoreNonLooping || !seq.nonLooping);
    // A scrub onward continues what is there. Anything else starts over a
    // lifetime back — round the loop where the animation repeats, since the
    // game arrives at this moment with the last pass's particles in the air.
    const bool onward = same && !effects.dropped && effects.ms < timeline.ms &&
                        static_cast<i32>(timeline.ms - effects.ms) <= window;
    const renderer::SceneId id = documents_.ActiveScene();
    if (!onward && effects.replayMs > kTimelineEffectBudgetMs && moving) {
        // Past the budget the replay waits for the playhead to rest (§3.11),
        // and nothing of the moment it left is shown meanwhile.
        if (!effects.dropped) {
            service_.SetActiveScene(id);
            service_.DropTransientEffects();
            effects.dropped = true;
        }
        return;
    }
    i32 from = onward ? static_cast<i32>(effects.ms) : now - window;
    i32 span = now - from;
    if (from < 0 && loops) {
        from = ((from % duration) + duration) % duration;
    } else if (from < 0) {
        from = 0;
        span = now;
    }

    const auto started = std::chrono::steady_clock::now();
    renderer::SceneManager& scene = service_.SceneAt(id);
    service_.SetActiveScene(id);
    if (!onward)
        service_.DropTransientEffects();
    edit::PoseRequest request;
    request.sequence = sequence;
    request.ms = static_cast<u32>(from);
    request.clock = edit::PoseRequest::Clock::Leave;
    edit::PoseActorAt(actor, request);
    // A play from there: what sits on it is still to come.
    actor.events.PlayFrom(actor.animation.TimeMs());

    // The scene plays for the replay alone, and only this actor's clock runs.
    const PlaybackState wasState = scene.GetPlaybackState();
    const f32 wasScale = scene.GetTimeScale();
    std::vector<std::pair<u32, f32>> speeds;
    for (auto& [handle, other] : scene.Actors().All()) {
        if (other->role != model::ActorRole::Unit)
            continue;
        speeds.emplace_back(handle, other->playbackSpeed);
        other->playbackSpeed = other.get() == &actor ? 1.0f : 0.0f;
    }
    scene.SetPlaybackState(PlaybackState::Playing);
    scene.SetTimeScale(1.0f);

    // Fixed steps, as the stage takes them (effect_clock.h), the last one cut
    // to land on the playhead.
    std::vector<i32> steps;
    for (i32 left = span; left > 0;) {
        steps.push_back(std::min(edit::EffectStepMs(kTimelineEffectRate, steps.size()), left));
        left -= steps.back();
    }
    // The pose feed's bones for each step, where the actor's own tracks are
    // not what the timeline shows — keys it has not been rebuilt with, a
    // constraint, a mix — so a trail follows them. Otherwise it plays its own,
    // which is the same motion and the cheaper replay.
    const std::vector<wem::PoseStage>& stages = document.models[model].poseStages;
    const bool own = !session.Stale() && session.Generation() == state.builtGeneration && timeline.extra.empty() &&
                     std::none_of(stages.begin(), stages.end(), [](const wem::PoseStage& s) { return s.enabled; });
    const bool feeds = !own && !timeline.gamePreview && session.Numbering() == state.drawn->NodeNumbering();
    if (own)
        actor.hostOverrides.clear();
    const std::vector<i32> targets = feeds ? state.drawn->Targets(actor) : std::vector<i32>{};
    i32 elapsed = 0;
    renderer::RenderService::AdvanceOptions options;
    options.silent = true;
    options.beforeStep = [&](usize step) {
        elapsed += steps[step];
        const i32 at = loops ? (from + elapsed) % duration : std::min(from + elapsed, duration);
        // The global loops pinned to the moment, as the paused playhead pins them.
        actor.globalClockMs = at;
        if (!feeds)
            return;
        edit::PoseTime when{timeline.clip, static_cast<u32>(at), at};
        const wem::Mix mix = edit::TimelineMix(document, model, timeline, when.ms, when.globalMs);
        if (!timeline.extra.empty())
            when.mix = &mix;
        actor.hostOverrides =
            state.drawn->PoseOverrides(document, model, edit::PoseNodes(document, model, when), targets);
    };
    service_.AdvanceScene(id, steps, options);

    scene.SetPlaybackState(wasState);
    scene.SetTimeScale(wasScale);
    for (const auto& [handle, speed] : speeds)
        if (model::Actor* other = scene.Actors().Find(handle))
            other->playbackSpeed = speed;
    service_.SetActiveScene(id);
    // Exactly the playhead again, which the steps only arrive near on a wrap.
    actor.globalClockMs = static_cast<i32>(timeline.ms);
    PoseAtPlayhead(state, actor);
    settle();
    if (!onward)
        effects.replayMs = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - started).count();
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

void EditService::ApplyStagePreview(DocumentState& state, model::Actor& actor) {
    edit::EditSession* session = state.mode == ViewerMode::Edit ? state.edit.get() : nullptr;
    const edit::StagePreview* preview = session && wem::IsStarCraft(session->DrawnProfile())
                                            ? &session->State<edit::StagePreview>()
                                            : nullptr;
    const bool ground = preview && preview->ground;
    renderer::RenderSettings& settings = service_.Settings();
    if (ground && (!impl_->groundInstalled || impl_->groundHeight != preview->groundHeight ||
                   impl_->groundTilt != preview->groundTilt)) {
        const edit::StagePreview held = *preview;
        settings.SetGroundQuery([held](const Vector3f& pos, f32 up, f32 down, f32& outZ) {
            return edit::QueryPreviewGround(held, pos, up, down, outZ);
        });
        impl_->groundInstalled = true;
        impl_->groundHeight = held.groundHeight;
        impl_->groundTilt = held.groundTilt;
    } else if (!ground && impl_->groundInstalled) {
        settings.SetGroundQuery({});
        impl_->groundInstalled = false;
    }
    actor.aimTarget = preview && preview->aim && preview->aimPlaced ? std::optional<Vector3f>(preview->aimPoint)
                                                                    : std::nullopt;
}

void EditService::FeedPose(DocumentState& state, model::Actor& actor) {
    // The Fracture's draft is posed through its own copy's numbering.
    if (FeedFracture(state, actor))
        return;
    edit::EditSession& session = *state.edit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    std::optional<edit::NodePose> pose;
    if (state.mode == ViewerMode::Edit && model < document.models.size() && !session.Timeline().gamePreview &&
        session.Numbering() == state.drawn->NodeNumbering()) {
        if (state.workspace == Workspace::Animations) {
            // The mix beside the timeline's clip, when there is one (§7.4).
            edit::PoseTime at = PlayheadTime();
            const wem::Mix mix = edit::TimelineMix(document, model, session.Timeline(), at.ms, at.globalMs);
            if (!session.Timeline().extra.empty())
                at.mix = &mix;
            const bool physics = std::any_of(document.models[model].poseStages.begin(),
                                             document.models[model].poseStages.end(), [](const wem::PoseStage& s) {
                                                 return s.enabled && wem::IsPhysicsStage(s.kind);
                                             });
            pose = physics ? PoseWithPhysics(session, mix, at) : edit::PoseNodes(document, model, at);
        } else if (state.workspace == Workspace::Skin) {
            const edit::PoseStripState& strip = session.PoseStrip();
            const edit::PoseTime at = strip.rest ? edit::PoseTime{}
                                                 : edit::PoseTime{strip.clip, strip.ms, static_cast<i32>(strip.ms)};
            if (!strip.rest || !strip.deltas.empty())
                pose = edit::PoseNodes(document, model, at, strip.deltas);
        } else if (MeshPosed(state)) {
            // The bar's animation, by the document's own sampler: the pose the
            // element levels pick and map edits back through (mesh_pose.h).
            const edit::MeshPose& chosen = session.State<edit::MeshPose>();
            pose = edit::PoseNodes(document, model,
                                   edit::PoseTime{chosen.clip, chosen.ms, static_cast<i32>(chosen.ms)});
        } else if (state.workspace == Workspace::Workshop &&
                   state.workshop->tool == WorkshopState::Tool::AnimLayers) {
            // Anim Layers' output at its playhead, before it is baked.
            if (edit::IsLayerSource(document, model, state.workshop->layering.main.clip)) {
                const WorkshopState& ws = *state.workshop;
                edit::LayerPoseCache& kept = session.State<edit::LayerPoseCache>();
                kept.Match((session.Serial() << 32) ^ session.Generation(), model, ws.layering);
                pose = edit::PoseLayers(document, model, ws.layering, ws.layersMs, &kept);
            }
        } else if (SoftToolUp(state)) {
            pose = edit::PoseNodes(document, model, SoftToolTime(state));
        } else if (state.workspace == Workspace::Physics && !impl_->preview.pose.frame.empty()) {
            pose = impl_->preview.pose;
        } else if (state.workspace == Workspace::Physics && !impl_->preview.rest.frame.empty()) {
            pose = impl_->preview.rest;
        } else if (state.workspace == Workspace::Nodes) {
            // Armed, the pending repose: a test pose, so the sampler that shows
            // the Skin workspace's shows this one. Otherwise, and held for a
            // look at the rest, the rest with its constraints on: a constrained
            // node stands where they put it, as the markers draw it.
            const std::vector<edit::NodeDelta> deltas =
                state.repose->open && !state.repose->comparing
                    ? edit::TestPoseDeltas(document.models[model], edit::ReposeSlotOf(document.models[model]))
                    : std::vector<edit::NodeDelta>{};
            if (!deltas.empty() || edit::Constrained(document, model)) {
                // At rest, as `PoseRepose` reads it: no global loop plays.
                edit::PoseTime rest;
                rest.globals = false;
                pose = edit::PoseNodes(document, model, rest, deltas);
            }
        }
    }
    impl_->soft.positions.clear();
    impl_->soft.normals.clear();
    if (!pose) {
        if (!FeedSceneDrag(state, actor))
            actor.hostOverrides.clear();
        actor.hostDeforms.clear();
        // The actor plays the copy's own keys, and a soft body's lumps are no
        // bones of that copy (soft design §12): the host moves its points,
        // from the document's pose where the actor is and the clip's lump
        // tracks. Wherever the model plays, Preview first, so a bake is seen
        // where the model is looked at. Game preview is on the timeline's clock.
        const bool timed = state.workspace == Workspace::Animations && session.Timeline().gamePreview;
        if (state.mode == ViewerMode::Edit && model < document.models.size() && (timed || !actor.restPose) &&
            session.Numbering() == state.drawn->NodeNumbering() && !document.models[model].physics.soft.empty()) {
            edit::PoseTime at = timed ? PlayheadTime() : ActorTime(state, actor);
            if (!edit::IsModelClip(document, model, at.clip) || !SoftKeysIn(session, at.clip))
                return;
            at.ms = std::min(at.ms, edit::ClipMs(document.clips[at.clip]));
            // The copy plays a Spring or a ragdoll stage as its export baked
            // it. The document's pose runs them as Animations does, so a body
            // that rides one rides it here: without them its geosets would
            // part from the rest by all the stage moves.
            const bool physics = std::any_of(document.models[model].poseStages.begin(),
                                             document.models[model].poseStages.end(), [](const wem::PoseStage& s) {
                                                 return s.enabled && wem::IsPhysicsStage(s.kind);
                                             });
            wem::Mix mix;
            mix.plays.push_back(wem::Play{at.clip, static_cast<f32>(at.ms) / 1000.0f, 1.0f, true});
            mix.worldSeconds = static_cast<f32>(at.globalMs >= 0 ? at.globalMs : static_cast<i32>(at.ms)) / 1000.0f;
            FeedSoftDeforms(state, actor,
                            physics ? PoseWithPhysics(session, mix, at) : edit::PoseNodes(document, model, at),
                            at.clip, static_cast<f32>(at.ms) / 1000.0f);
        }
        return;
    }
    actor.hostOverrides =
        state.drawn->PoseOverrides(document, model, *pose, state.drawn->Targets(actor), NativeBodiesHeld(actor));
    FeedClothDeforms(state, actor, *pose);
    // Soft deforms only while something soft can show (soft plan P7): the
    // tool; a clip that holds a lump's baked track, in Animations and in
    // Simulate's view of the keys; or Simulate's recording, where the soft
    // pass ran over it. Otherwise the geosets are skinned as ever.
    if (SoftToolUp(state)) {
        FeedSoftDeforms(state, actor, *pose, wem::kInvalidIndex, 0.0f);
    } else {
        const edit::PhysicsViewOptions& view = session.PhysicsView();
        const bool animations = state.workspace == Workspace::Animations;
        const bool simulate = state.workspace == Workspace::Physics && view.mode == edit::PhysicsMode::Simulate;
        const bool simulated = simulate && view.sim.showBaked;
        const u32 clip = session.Timeline().clip;
        if (simulate && !view.sim.showBaked && !impl_->preview.softDepartures.empty()) {
            FeedSoftDeforms(state, actor, *pose, wem::kInvalidIndex, 0.0f, /*recorded=*/true);
        } else if ((animations || simulated) && edit::IsModelClip(document, model, clip) &&
                   !document.models[model].physics.soft.empty()) {
            const f32 seconds = simulated ? static_cast<f32>(view.sim.ms) / 1000.0f
                                          : static_cast<f32>(PlayheadTime().ms) / 1000.0f;
            FeedSoftDeforms(state, actor, *pose, clip, seconds);
        }
    }
}

void EditService::FeedNativeCloth(DocumentState& state, model::Actor& actor) {
    model::HostClothWorld& world = actor.hostClothWorld;
    std::vector<ClothWorld::Blast>& blasts = impl_->preview.clothBlasts;
    if (!HoldsNativeBodies(state) || !impl_->preview.playing ||
        state.edit->PhysicsView().mode == edit::PhysicsMode::Simulate) {
        world = {};
        blasts.clear();
        return;
    }
    world.set = true;
    world.wind = M3Point(impl_->preview.clothWorld.wind);
    // Kept until the actor's cloth steps: the ticker drops them once applied.
    for (const ClothWorld::Blast& blast : blasts)
        world.blasts.push_back({M3Point(blast.centre), blast.radius, blast.strength});
    blasts.clear();
}

void EditService::FeedClothDeforms(DocumentState& state, model::Actor& actor, const edit::NodePose& pose) {
    actor.hostDeforms.clear();
    if (!state.drawn->Live(edit::LiveKind::Deforms))
        return;
    edit::EditSession& session = *state.edit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size() || document.models[model].physics.cloths.empty() || pose.frame.empty())
        return;
    const wem::Model& owner = document.models[model];
    // The cloths moving: the Test's or Simulate's host in Physics; in
    // Animations, a clip baked in full detail, through its drivers.
    std::vector<ClothHost::Skinned> skinned;
    // Simulate shows a baked clip as its keys as Animations plays it.
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    const bool keys = state.workspace == Workspace::Animations ||
                      (state.workspace == Workspace::Physics && view.mode == edit::PhysicsMode::Simulate &&
                       view.sim.showBaked);
    if (state.workspace == Workspace::Physics && !keys) {
        if (!impl_->preview.cloth || impl_->preview.cloth->Empty() || impl_->preview.pose.frame.empty())
            return;
        // Where *Active* is off the cloth keeps stepping and stops drawing (§9.4).
        skinned = impl_->preview.cloth->Skin(document, model, impl_->preview.clothActive);
    } else if (keys && edit::IsModelClip(document, model, session.Timeline().clip)) {
        wem::Pose posed;
        posed.frame = pose.frame;
        posed.skinning = pose.skin;
        const f32 seconds = state.workspace == Workspace::Physics ? static_cast<f32>(view.sim.ms) / 1000.0f
                                                                   : static_cast<f32>(PlayheadTime().ms) / 1000.0f;
        for (const wem::Cloth& cloth : owner.physics.cloths) {
            std::vector<u32> particles;
            std::vector<Matrix44f> frames;
            if (!wem::BakesFullDetail(cloth) ||
                !wem::DriverParticlesAt(document, model, cloth, session.Timeline().clip, seconds, posed, particles,
                                        frames))
                continue;
            wem::ClothDrawn drawn = wem::SkinClothDrawn(owner, cloth, particles, frames);
            skinned.push_back({drawn.mesh, std::move(drawn.vertices), std::move(drawn.positions),
                               std::move(drawn.rotations)});
        }
    }
    if (skinned.empty())
        return;
    // The geosets the cloths' faces draw as, mapped once per build of the
    // actor: what the export slices them as.
    const std::vector<std::vector<u32>>& parts = state.drawn->Parts();
    const u64 key = (session.Serial() << 32) ^ session.Generation() ^ (static_cast<u64>(parts.size()) << 48);
    if (impl_->preview.clothMapsFor != key) {
        impl_->preview.clothMapsFor = key;
        impl_->preview.clothMaps.clear();
        const std::vector<wem::DrawnElements> drawn = state.drawn->ElementsOf(document, model, session.DrawnProfile());
        for (u32 m = 0; m < owner.meshes.size() && m < parts.size(); ++m)
            for (u32 s = 0; s < owner.meshes[m].sections.size() && s < parts[m].size(); ++s) {
                const u32 geoset = parts[m][s];
                if (!wem::hasFlag(owner.meshes[m].sections[s].flags, wem::SectionFlags::ClothInfluenced) ||
                    geoset >= drawn.size())
                    continue;
                impl_->preview.clothMaps.push_back(
                    {m, static_cast<i32>(geoset), drawn[geoset].vertices, drawn[geoset].halfedges});
            }
    }
    impl_->preview.clothDraw.resize(impl_->preview.clothMaps.size());
    for (usize i = 0; i < impl_->preview.clothMaps.size(); ++i) {
        const PhysicsPreview::ClothMap& map = impl_->preview.clothMaps[i];
        PhysicsPreview::ClothGeoset& out = impl_->preview.clothDraw[i];
        out.geoset = map.geoset;
        out.positions.clear();
        out.normals.clear();
        const wem::Mesh& mesh = owner.meshes[map.mesh];
        const auto positions = mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        const auto normals = mesh.attributes.get<Vector3f>(wem::geom::names::kNormal, wem::geom::Domain::Halfedge);
        // Each vertex the cloth moves, by its WEM vertex; the rest by its skin.
        std::unordered_map<u32, usize> moved;
        const ClothHost::Skinned* own = nullptr;
        for (const ClothHost::Skinned& s : skinned)
            if (s.mesh == map.mesh)
                own = &s;
        if (own == nullptr)
            continue;
        for (usize k = 0; k < own->vertices.size(); ++k)
            moved[own->vertices[k]] = k;
        for (usize v = 0; v < map.vertices.size(); ++v) {
            const u32 wv = map.vertices[v];
            const auto found = moved.find(wv);
            Vector3f normal{0, 0, 1};
            if (v < map.corners.size() && map.corners[v].valid() && map.corners[v].value() < normals.size())
                normal = normals[map.corners[v].value()];
            if (found != moved.end()) {
                const Matrix44f& turn = own->rotations[found->second];
                out.positions.push_back(own->positions[found->second]);
                out.normals.push_back(transform_normal(normal, turn).normalized());
                continue;
            }
            // A point the cloth does not reach: its own skin, as the actor
            // would have skinned it.
            const Vector3f at = wv < positions.size() ? positions[wv] : Vector3f{0, 0, 0};
            Vector3f sum{0, 0, 0}, turned{0, 0, 0};
            f32 weight = 0.0f;
            if (wv < mesh.skin.vertexCount())
                for (const wem::geom::Influence& influence : mesh.skin.forVertex(wv)) {
                    if (influence.bone >= pose.skin.size())
                        continue;
                    sum = sum + transform_point(at, pose.skin[influence.bone]) * influence.weight;
                    turned = turned + transform_normal(normal, pose.skin[influence.bone]) * influence.weight;
                    weight += influence.weight;
                }
            out.positions.push_back(weight > 0.0f ? sum / weight : at);
            out.normals.push_back(weight > 0.0f ? turned.normalized() : normal);
        }
        actor.hostDeforms.push_back({out.geoset, out.positions, out.normals});
    }
}

void EditService::RefreshSoftTool() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit || !SoftToolUp(doc->state))
        return;
    DocumentState& state = doc->state;
    edit::EditSession& session = *state.edit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size() || document.models[model].physics.soft.empty() ||
        session.Numbering() != state.drawn->NodeNumbering() ||
        session.State<edit::SoftState>().preview.Current(
            edit::SoftPreview::KeyOf(session.Serial(), session.Generation())))
        return;
    // The step alone, on the pose the next tick will feed: that tick finds it
    // done, so a write costs one step as it did, a frame sooner.
    const edit::NodePose pose = edit::PoseNodes(document, model, SoftToolTime(state));
    if (pose.skin.empty())
        return;
    std::vector<Matrix44f> source;
    std::span<const Matrix44f> skin = pose.skin;
    StepSoftTool(state, skin, source, /*swing=*/false);
}

void EditService::WaitSoftToolForShot() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit || !SoftToolUp(doc->state))
        return;
    DocumentState& state = doc->state;
    const edit::EditSession& session = *state.edit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size() || document.models[model].physics.soft.empty() ||
        session.Numbering() != state.drawn->NodeNumbering())
        return;
    const edit::NodePose pose = edit::PoseNodes(document, model, SoftToolTime(state));
    if (pose.skin.empty())
        return;
    std::vector<Matrix44f> source;
    std::span<const Matrix44f> skin = pose.skin;
    StepSoftTool(state, skin, source, /*swing=*/true, /*wait=*/true);
}

edit::NodePose EditService::PoseWithPhysics(const edit::EditSession& session, const wem::Mix& mix,
                                           const edit::PoseTime& at) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    // A physics state is only good for the document, clip and session it was
    // run on: anything else starts it again, warmed.
    if (!impl_->physics) {
        impl_->physics = std::make_unique<StagePhysics>();
        impl_->stageHooks = impl_->physics->Hooks();
    }
    if (!impl_->stages || impl_->stagesSession != session.Serial() || impl_->stagesGeneration != session.Generation() ||
        impl_->stagesClip != timeline.clip) {
        if (impl_->stages)
            impl_->stages->reset(&impl_->stageHooks);
        impl_->stages = std::make_unique<wem::StageRunner>(document, model);
        impl_->stagesSession = session.Serial();
        impl_->stagesGeneration = session.Generation();
        impl_->stagesClip = timeline.clip;
    }
    const wem::Animator animator(document, model);
    wem::Pose posed;
    animator.evaluate(mix, posed);
    const bool loops = edit::IsModelClip(document, model, timeline.clip) &&
                       (timeline.loop || document.clips[timeline.clip].looping);
    const f32 loop = loops ? document.clips[timeline.clip].duration : 0.0f;
    impl_->stages->run(animator, mix, posed, static_cast<f32>(at.ms) / 1000.0f, loop, &impl_->stageHooks);
    edit::NodePose out;
    out.skin = std::move(posed.skinning);
    out.frame = std::move(posed.frame);
    return out;
}

void EditService::SetPhysicsPreview(bool playing) {
    impl_->preview.playing = playing;
}

void EditService::ResetPhysicsPreview() {
    impl_->preview.Reset();
    impl_->preview.rest = {};
    impl_->preview.clothDraw.clear();
}

void EditService::BlastPhysics() {
    impl_->preview.blastAt = impl_->preview.time;
}

void EditService::MeasurePhysicsTest(f32 seconds) {
    const Document* doc = documents_.Active();
    const edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (session == nullptr || impl_->reportRun.valid())
        return;
    impl_->reportRunSession = session->Serial();
    impl_->reportRunGeneration = session->Generation();
    impl_->reportRun = std::async(std::launch::async, [document = session->Document(), model = session->ModelIndex(),
                                                       test = session->PhysicsView().test, seconds] {
        return edit::MeasureTest(document, model, test, seconds);
    });
}

EditService::PhysicsReport EditService::PhysicsTestReport() {
    if (impl_->reportRun.valid() &&
        impl_->reportRun.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        impl_->report = impl_->reportRun.get();
        impl_->reportSession = impl_->reportRunSession;
        impl_->reportGeneration = impl_->reportRunGeneration;
    }
    PhysicsReport out;
    out.running = impl_->reportRun.valid();
    const Document* doc = documents_.Active();
    const edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    // Another tab's answer is none of this one's.
    if (impl_->report && session != nullptr && session->Serial() == impl_->reportSession) {
        out.measure = &*impl_->report;
        out.current = session->Generation() == impl_->reportGeneration;
    }
    return out;
}

EditService::PhysicsGameLineNow EditService::PhysicsGameLine() {
    Impl& impl = *impl_;
    if (impl.gameLineRun.valid() &&
        impl.gameLineRun.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        impl.gameLine = impl.gameLineRun.get();
        impl.gameLineKey = impl.gameLineRunKey;
    }
    const Document* doc = documents_.Active();
    const edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (session == nullptr)
        return {};
    const Impl::GameLineKey now{session->Serial(), session->Generation(), session->Profile()};
    // Found again only when an edit or the profile moved it, one run at a time.
    if (!impl.gameLineRun.valid() && !(impl.gameLine && impl.gameLineKey == now)) {
        impl.gameLineRunKey = now;
        impl.gameLineRun = std::async(std::launch::async, [document = session->Document(),
                                                           model = session->ModelIndex(), profile = now.profile] {
            return edit::GameLineOf(document, model, profile);
        });
    }
    PhysicsGameLineNow out;
    // Another tab's answer is none of this one's.
    if (impl.gameLine && impl.gameLineKey.session == now.session) {
        out.line = &*impl.gameLine;
        out.current = impl.gameLineKey == now;
    }
    return out;
}

void EditService::KickPhysics(u32 node, const Vector3f& point, const Vector3f& velocity) {
    if (impl_->preview.solver)
        impl_->preview.solver->Kick(node, point, velocity);
}

std::pair<f32, f32> EditService::PhysicsTestTilt() const {
    const Document* doc = documents_.Active();
    const edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    return session ? edit::TestTilt(session->PhysicsView().test, impl_->preview.runs) : std::pair<f32, f32>{0.0f, 0.0f};
}

void EditService::AdvancePhysicsPreview(f32 seconds) {
    Document* doc = documents_.Active();
    constexpr f32 kStep = 1.0f / 60.0f;
    for (f32 t = 0.0f; doc && t < seconds; t += kStep)
        TickPhysicsPreview(doc->state, kStep);
}

void EditService::GrabPhysics(u32 node, const Vector3f& target) {
    if (impl_->preview.solver)
        impl_->preview.solver->Grab(node, target);
}

void EditService::ReleasePhysics() {
    if (impl_->preview.solver)
        impl_->preview.solver->Release();
}

void EditService::TickPhysicsPreview(DocumentState& state, f32 dt) {
    edit::EditSession* session = state.edit.get();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Physics || !session ||
        session->PhysicsView().mode == edit::PhysicsMode::Simulate)
        return;
    // Every edit, undo and tab starts it again from rest.
    if (impl_->preview.session != session->Serial() || impl_->preview.generation != session->Generation()) {
        ResetPhysicsPreview();
        impl_->preview.session = session->Serial();
        impl_->preview.generation = session->Generation();
    }
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    if (model >= document.models.size())
        return;
    if (!impl_->preview.playing) {
        // Before a run, the rest with its constraints on, as Nodes shows it.
        if (impl_->preview.rest.frame.empty() && edit::Constrained(document, model)) {
            edit::PoseTime rest;
            rest.globals = false;
            impl_->preview.rest = edit::PoseNodes(document, model, rest);
        }
        return;
    }
    const edit::PhysicsTestOptions& test = session->PhysicsView().test;
    // The floor is the rigs' as they are built: another one starts again.
    if (impl_->preview.solver && impl_->preview.floor != test.floor)
        ResetPhysicsPreview();
    impl_->preview.Step(document, model, test, dt);
}

// ---- Physics ▸ Simulate ----------------------------------------------------------------

bool EditService::PhysicsSimulating() const {
    const edit::EditSession* session = Session();
    const Document* doc = documents_.Active();
    return session && doc && doc->state.mode == ViewerMode::Edit && doc->state.workspace == Workspace::Physics &&
           session->PhysicsView().mode == edit::PhysicsMode::Simulate;
}

edit::PhysicsMode EditService::PhysicsModeNow() const {
    const edit::EditSession* session = Session();
    return session ? session->PhysicsView().mode : edit::PhysicsMode::Rig;
}

void EditService::SetPhysicsMode(edit::PhysicsMode mode) {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session || session->PhysicsView().mode == mode)
        return;
    edit::PhysicsViewOptions& view = session->PhysicsView();
    const edit::ModeChange change = edit::ModeChangeOf(view.mode, mode);
    view.mode = mode;
    // The brush paints a cloth's pins, which only Cloth shows.
    if (change.clothDown || change.endRun)
        view.brush = edit::PhysicsViewOptions::Brush::None;
    if (!change.endRun)
        return;
    session->Settle();
    impl_->preview.playing = false;
    ResetPhysicsPreview();
    ReleasePhysics();
    view.sim.playing = false;
    impl_->simulateRevision = ~0u;
    if (change.intoSimulate) {
        // The clip is the timeline's, as Animations resolves it (§3.1).
        ResolveTimelineClip(doc->state);
        view.sim.ms = static_cast<i32>(session->Timeline().ms);
    } else {
        impl_->preview.pose = {};
        impl_->simulateSwitches.clear();
    }
}

void EditService::SetSimulateClip(u32 clip) {
    edit::EditSession* session = Session();
    if (!session)
        return;
    SetTimelineClip(clip);
    session->PhysicsView().sim.ms = 0;
    session->PhysicsView().sim.playing = false;
}

void EditService::SeekSimulate(i32 ms) {
    edit::EditSession* session = Session();
    if (!session)
        return;
    edit::SimulateView& view = session->PhysicsView().sim;
    view.playing = false;
    const edit::TimelineState& timeline = session->Timeline();
    const wem::Document& document = session->Document();
    if (!edit::IsModelClip(document, session->ModelIndex(), timeline.clip))
        return;
    view.ms = std::clamp(ms, 0, static_cast<i32>(edit::ClipMs(document.clips[timeline.clip])));
    session->Timeline().ms = static_cast<u32>(view.ms);
}

void EditService::PlaySimulate(bool playing) {
    if (edit::EditSession* session = Session())
        session->PhysicsView().sim.playing = playing;
}

const wem::BakeRun* EditService::SimulateRecording() const {
    const edit::EditSession* session = Session();
    const wem::BakeRun* run = impl_->recorder.Recording();
    return session && run && run->clip == session->Timeline().clip ? run : nullptr;
}

std::shared_ptr<const wem::BakeRun> EditService::SharedSimulateRecording() const {
    return SimulateRecording() != nullptr ? impl_->recorder.Shared() : nullptr;
}

void EditService::WaitSimulateForShot() {
    Document* doc = documents_.Active();
    if (!doc)
        return;
    TickSimulate(doc->state, 0.0f);
    impl_->recorder.Wait();
    TickSimulate(doc->state, 0.0f);
}

void EditService::StartBake(std::vector<u32> clips) {
    edit::EditSession* session = Session();
    if (!session || clips.empty())
        return;
    session->Settle();
    impl_->lastBake = {};
    impl_->baker.Start(session->Document(), session->ModelIndex(), std::move(clips), session->Serial(),
                 SharedSimulateRecording());
}

void EditService::WaitBakeForShot() {
    while (impl_->baker.Running()) {
        PollBake();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

void EditService::PollBake() {
    if (!impl_->baker.Running())
        return;
    edit::EditSession* session = nullptr;
    for (i32 i = 0; i < documents_.Count(); ++i) {
        Document* doc = documents_.At(i);
        if (doc && doc->state.edit && doc->state.edit->Serial() == impl_->baker.Session())
            session = doc->state.edit.get();
    }
    if (!session) {
        impl_->baker.Cancel();
        impl_->lastBake = {};
        return;
    }
    if (session->HasLive())
        return;
    edit::BakeWorker::Outcome outcome = impl_->baker.Poll(session->Document());
    if (!outcome.done)
        return;
    impl_->lastBake = {};
    impl_->lastBake.session = session->Serial();
    impl_->lastBake.refused = outcome.refused;
    impl_->lastBake.error = outcome.error;
    for (const wem::BakeReport& report : outcome.reports) {
        ++impl_->lastBake.clips;
        impl_->lastBake.nodes += report.nodes;
        impl_->lastBake.keys += report.keys;
        impl_->lastBake.maxError = std::max(impl_->lastBake.maxError, report.maxError);
        impl_->lastBake.globalLoops += static_cast<u32>(report.globalLoops.size());
        for (const wem::BakeReport::ClothLine& line : report.cloths) {
            const auto same = std::find_if(impl_->lastBake.cloths.begin(), impl_->lastBake.cloths.end(),
                                           [&](const wem::BakeReport::ClothLine& had) { return had.cloth == line.cloth; });
            if (same == impl_->lastBake.cloths.end())
                impl_->lastBake.cloths.push_back(line);
            else
                same->fit = std::max(same->fit, line.fit);
        }
        for (const wem::BakeReport::SoftLine& line : report.soft) {
            const auto same = std::find_if(impl_->lastBake.soft.begin(), impl_->lastBake.soft.end(),
                                           [&](const wem::BakeReport::SoftLine& had) { return had.body == line.body; });
            if (same == impl_->lastBake.soft.end()) {
                impl_->lastBake.soft.push_back(line);
                continue;
            }
            same->lumps = std::max(same->lumps, line.lumps);
            same->keys += line.keys;
            same->within = std::max(same->within, line.within);
            same->follows = std::max(same->follows, line.follows);
            same->worst = std::max(same->worst, line.worst);
        }
    }
    if (!outcome.edit.empty())
        session->Commit(std::move(outcome.edit));
}

void EditService::TickSimulate(DocumentState& state, f32 dt) {
    edit::EditSession* session = state.edit.get();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Physics || !session ||
        session->PhysicsView().mode != edit::PhysicsMode::Simulate)
        return;
    edit::SimulateView& view = session->PhysicsView().sim;
    edit::TimelineState& timeline = session->Timeline();
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    if (!edit::IsModelClip(document, model, timeline.clip) || model >= document.models.size()) {
        impl_->preview.pose = {};
        impl_->preview.softDepartures.clear();
        impl_->simulateSwitches.clear();
        return;
    }
    // Recorded again once an edit is released: a drag writes the document
    // every frame and commits once (§6).
    // Spans are named within their clip.
    if (timeline.clip != impl_->simulateClip)
        session->PhysicsPicks().spans.clear();
    if (!session->HasLive() && (session->Serial() != impl_->simulateSession || session->Revision() != impl_->simulateRevision ||
                                timeline.clip != impl_->simulateClip)) {
        impl_->recorder.Want(document, model, timeline.clip, session->Serial(), /*soft=*/true);
        impl_->simulateSession = session->Serial();
        impl_->simulateRevision = session->Revision();
        impl_->simulateClip = timeline.clip;
    }
    impl_->recorder.Poll();
    const wem::BakeRun* run = SimulateRecording();
    const i32 end = static_cast<i32>(edit::ClipMs(document.clips[timeline.clip]));
    // Played on over the clip, looping, at the Test's speeds.
    if (view.playing && end > 0) {
        view.ms += static_cast<i32>(std::lround(dt * 1000.0f * view.speed));
        if (view.ms > end)
            view.ms = view.ms % end;
    }
    if (view.ms >= 0 && view.ms <= end)
        timeline.ms = static_cast<u32>(view.ms);

    // The pose at the playhead: the step's clip played there, with what the
    // run recorded laid over it; the clip alone before a run, or as its keys.
    const wem::Animator animator(document, model);
    wem::Pose pose;
    const bool recorded = run != nullptr && !view.showBaked && !run->times.empty();
    if (recorded) {
        const u32 step = run->stepAt(static_cast<f32>(view.ms) / 1000.0f);
        const u32 played = run->clipAt(step);
        const f32 local = step < run->localTimes.size() ? run->localTimes[step] : 0.0f;
        edit::RecordedStepPose(document, model, animator, *run, step, pose);
        // The soft bodies as the pass over the recording left them at this
        // step (soft design §10): fed with the pose, by `FeedSoftDeforms`.
        impl_->preview.softDepartures = impl_->recorder.SoftDepartures(document, model, step);
        const wem::BodySwitch* states = run->switchesAt(step);
        impl_->simulateSwitches.assign(states, states + run->bodies);
        // The cloths where the run left them (§9.5), drawn where *Active* is on.
        const u64 key = (session->Serial() << 32) ^ session->Generation();
        if (!run->cloths.empty() && (!impl_->preview.clothBuilt || impl_->preview.clothFor != key)) {
            impl_->preview.cloth = std::make_unique<ClothHost>();
            impl_->preview.cloth->Build(document, model);
            impl_->preview.clothBuilt = true;
            impl_->preview.clothFor = key;
        }
        if (impl_->preview.cloth && impl_->preview.cloth->Load(*run, step))
            impl_->preview.clothActive = edit::ClothActiveAt(document, model, played, local, wem::SwitchScope::Simulate,
                                                       impl_->preview.cloth->States(), played != run->clip);
        else
            impl_->preview.clothActive.assign(impl_->preview.cloth ? impl_->preview.cloth->States().size() : 0, 0);
    } else {
        // Before a run, or as its keys: the faces their own skin.
        impl_->preview.softDepartures.clear();
        impl_->preview.clothActive.assign(impl_->preview.cloth ? impl_->preview.cloth->States().size() : 0, 0);
        wem::Mix mix;
        const f32 at = static_cast<f32>(std::clamp(view.ms, 0, end)) / 1000.0f;
        mix.plays.push_back(wem::Play{timeline.clip, at, 1.0f, false});
        mix.globals = false;
        animator.evaluate(mix, pose);
        wem::StageRunner(document, model).constrain(animator, mix, pose);
        wem::PhysicsSwitches(document, model, timeline.clip, at,
                             view.showBaked ? wem::SwitchScope::Clip : wem::SwitchScope::Simulate, {},
                             impl_->simulateSwitches);
    }
    impl_->preview.pose.skin = std::move(pose.skinning);
    impl_->preview.pose.frame = std::move(pose.frame);
}

void EditService::SetGamePreview(bool on) {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session || session->Timeline().gamePreview == on)
        return;
    session->Settle();
    session->Timeline().gamePreview = on;
    RebuildActor(*doc, /*forced=*/true);
}

void EditService::TickTimeline(DocumentState& state, model::Actor& actor) {
    edit::EditSession& session = *state.edit;
    edit::TimelineState& timeline = session.Timeline();
    const wem::Document& document = session.Document();
    // Re-asserted per frame, as the rest pose is: every rebuild stamps the
    // persisted policy onto the new actor (§4.5).
    actor.ignoreNonLooping = timeline.loop;
    if (!edit::IsModelClip(document, session.ModelIndex(), timeline.clip))
        ResolveTimelineClip(state);
    if (!edit::IsModelClip(document, session.ModelIndex(), timeline.clip)) {
        actor.globalClockMs = 0;
        actor.globalClockHoldsEnd = false;
        return;
    }
    const wem::Clip& clip = document.clips[timeline.clip];
    const u32 duration = edit::ClipMs(clip);

    if (!playback_.IsPaused()) {
        // Playing: the global loops run on the scene clock and the playhead
        // follows the play (§4.5).
        actor.globalClockMs.reset();
        actor.globalClockHoldsEnd = false;
        state.timelinePose = {};
        // The play simulates them as it goes: a stop keeps what it left.
        TimelineEffects& effects = state.timelineEffects;
        effects.actor = actor.handle;
        effects.clip = timeline.clip;
        effects.generation = session.Generation();
        effects.dropped = false;
        const auto follow = [&] { effects.ms = effects.seenMs = timeline.ms; };
        const bool ranged = edit::HasRange(timeline) && timeline.rangeTo <= duration;
        if (edit::IsGlobalLoop(clip)) {
            const i32 now = service_.Scene().GetAnimationTime() - actor.animation.BirthTimeMs();
            if (ranged) {
                // A loop's own count, wrapped onto the range, pins the clock.
                timeline.ms = edit::RangedLoopMs(now, timeline.rangeFrom, timeline.rangeTo);
                actor.globalClockMs = static_cast<i32>(timeline.ms);
            } else {
                timeline.ms = duration > 0 ? static_cast<u32>(std::max(now, 0)) % duration : 0;
            }
            follow();
            return;
        }
        const i32 sequence = TimelineSequence(state);
        const std::vector<SequenceInfo> seqs = actor.animation.Sequences();
        if (sequence >= 0 && sequence < static_cast<i32>(seqs.size())) {
            const i32 frame = actor.animation.TimeMs() - seqs[static_cast<usize>(sequence)].startMs;
            timeline.ms = std::min(static_cast<u32>(std::max(frame, 0)), duration);
        }
        if (ranged) {
            // Out of the range: back to its start, or, with Loop off, held at
            // its end and stopped (T1).
            const edit::RangedStep step =
                edit::RangedPlayhead(timeline.ms, timeline.rangeFrom, timeline.rangeTo, timeline.loop);
            timeline.ms = step.ms;
            if (step.stop) {
                playback_.SetPaused(true);
                state.timelinePose = {};
            } else if (step.seek) {
                PoseAtPlayhead(state, actor);
                actor.events.PlayFrom(actor.animation.TimeMs());
            }
        }
        follow();
        return;
    }

    // Paused: every global loop is pinned to the playhead, so a moment on the
    // timeline is one picture however long the scene has run (§4.1).
    timeline.ms = std::min(timeline.ms, duration);
    actor.globalClockMs = static_cast<i32>(timeline.ms);
    // A loop's own timeline ends on its last frame: the game's wrap would show
    // the first there, and a key on the end could not be seen or dragged.
    actor.globalClockHoldsEnd = edit::IsGlobalLoop(clip);
    const TimelinePose& posed = state.timelinePose;
    if (posed.actor != actor.handle || posed.clip != timeline.clip || posed.ms != timeline.ms)
        PoseAtPlayhead(state, actor);
    ReplayTimelineEffects(state, actor);
}

// ---- Reposing, and its T-Pose tool (EDIT_MODE_REPOSING_DESIGN.md) ------------------

ReposeState& EditService::Repose() {
    if (Document* doc = documents_.Active())
        return *doc->state.repose;
    return *noDocument_;
}

const ReposeState& EditService::Repose() const {
    if (const Document* doc = documents_.Active())
        return *doc->state.repose;
    return *noDocument_;
}

void EditService::SetReposeOpen(bool open) {
    Document* doc = documents_.Active();
    ReposeState& repose = doc ? *doc->state.repose : *noDocument_;
    if (repose.open == open)
        return;
    if (open && doc && doc->state.edit && doc->state.edit->ModelIndex() < doc->state.edit->Document().models.size())
        if (const char* refused =
                edit::PivotRigRefusal(doc->state.edit->Document().models[doc->state.edit->ModelIndex()])) {
            status_ = i18n::tr(refused);
            return;
        }
    repose.open = open;
    if (open) {
        // Opening arms the mode (§3): the pending repose is worn and every
        // gesture writes into it. Arming writes nothing: the first gesture
        // makes the slot, inside its own entry.
        // The preview writes `Actor::hostOverrides`, which name RENDERER nodes:
        // the map across is the export map's node half, and it is built at a
        // rebuild rather than per frame (EDIT_MODE_SKIN_DESIGN.md §12.4). The
        // Skin workspace fills it on the way in; so does this, because opening
        // the section does not cause a rebuild.
        if (doc && doc->state.edit) {
            edit::EditSession& session = *doc->state.edit;
            doc->state.drawn->MapNodes(session.Document(), session.ModelIndex(), session.DrawnProfile());
            doc->state.drawn->SetNodeNumbering(session.Numbering());
            if (doc->state.lodPreview == 0)
                doc->state.unseenAtStand = edit::GeosetsUnseenAtStand(session.Document(), session.ModelIndex(),
                                                                      doc->state.drawn->Parts());
        }
    }
    if (!open) {
        // Closing takes the report with it: it describes a re-bind that was
        // never run, against a pose that may be edited before it opens again.
        repose.report.reset();
        repose.reportKey = {};
    }
}

bool EditService::SolveTPose() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::SkinSetupEdit step = StoreSolvedTPose();
    const bool changed = !step.empty();
    if (changed)
        doc->state.edit->Commit(std::move(step));
    // The rows are this solve's either way.
    ScoreTPose();
    return changed;
}

edit::SkinSetupEdit EditService::StoreSolvedTPose() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return {};
    edit::EditSession& session = *doc->state.edit;
    if (session.ModelIndex() >= session.Document().models.size() ||
        edit::PivotRigRefusal(session.Document().models[session.ModelIndex()]))
        return {};
    const u32 model = session.ModelIndex();
    if (model >= session.Document().models.size())
        return {};
    TPoseTool& tpose = doc->state.repose->tpose;
    // R§3.0: the twin's directions outrank the canon, role by role.
    FindTPoseTwin();
    edit::SkinSetupEdit step = edit::SolveAndStoreTPose(session.Document(), model, tpose.rules,
                                                        tpose.twin ? &*tpose.twin : nullptr, tpose.solved);
    tpose.solvedAt = {session.Serial(), session.StepSerial(), session.Numbering()};
    if (tpose.solved.joints.empty() && tpose.solved.limbs.empty())
        ScoreTPose();
    return step;
}

void EditService::ScoreTPose() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return;
    edit::EditSession& session = *doc->state.edit;
    const u32 model = session.ModelIndex();
    TPoseTool& tpose = doc->state.repose->tpose;
    if (model >= session.Document().models.size()) {
        tpose.score.reset();
        return;
    }
    // The rest the press would make, so the panel, the preview and the re-bind
    // read one pose (§5.2).
    const wem::Model& owner = session.Document().models[model];
    tpose.score = wem::MeasureTPose(owner, edit::RestOfPose(session.Document(), model), tpose.rules.canon,
                                    tpose.twin ? &*tpose.twin : nullptr);
    tpose.scoredAt = {session.Serial(), session.Revision(), session.StepSerial(), tpose.rules, tpose.twinSerial};
}

void EditService::RefreshTPoseTool() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return;
    edit::EditSession& session = *doc->state.edit;
    ReposeState& repose = *doc->state.repose;
    TPoseTool& tpose = repose.tpose;
    if (repose.clipNumbering != session.ClipNumbering()) {
        repose.clip = wem::kInvalidIndex;
        repose.clipMs = 0;
        repose.clipNumbering = session.ClipNumbering();
    }
    const TPoseTool::SolvedAt now{session.Serial(), session.StepSerial(), session.Numbering()};
    if (tpose.solvedAt != now)
        tpose.solved = {};
    // Never mid-gesture: the pose is half-way, and its end measures it.
    const TPoseTool::ScoredAt scored{session.Serial(), session.Revision(), session.StepSerial(), tpose.rules,
                                     tpose.twinSerial};
    if (tpose.score && !repose.gesturing && tpose.scoredAt != scored)
        ScoreTPose();
}

// ---- The twin (EDIT_MODE_TPOSE_REDESIGN.md §3.0; the PLAN's R2) -------------------

namespace {

/// A rig read for its directions alone: detected on a copy of @p nodes and
/// measured at the bind. Null when it names no limb.
std::optional<wem::RigDirections> TwinDirections(const wem::NodeTree& nodes) {
    wem::Model model;
    model.nodes = nodes;
    wem::EnsureRig(model);
    wem::RigDirections directions = wem::DirectionsAtBind(model);
    if (directions.limbs.empty())
        return std::nullopt;
    return directions;
}

} // namespace

bool EditService::FindTPoseTwin() {
    Document* doc = documents_.Active();
    if (!doc)
        return false;
    TPoseTool& tpose = doc->state.repose->tpose;
    if (tpose.twinFrom == TPoseTool::TwinFrom::Picked)
        return true;
    const std::string key = io::PathToUtf8(doc->state.modelPath);
    if (tpose.twinLookedUpFor == key)
        return tpose.twin.has_value();
    // An HD unit is correct as it stands (the user's rule): its own bind is the
    // pose, so it is its own twin and the solve turns nothing. HD by the tier
    // rule the loader reads a model's art by — where it lives and whether it
    // wears an HD material, which the session's profile says — so one opened
    // from disk is HD too.
    if (!doc->state.edit)
        return false;
    const Wc3ArtTier tier = io::Wc3TierForModel(key, io::WemProfileIsHd(doc->state.edit->DrawnProfile()));
    // A DE unit's twin is read from the install: no storage to read from yet
    // is not "no twin", and it is looked up again.
    io::IContentProvider* provider = service_.Scene().ActiveContentProvider();
    if (tier == Wc3ArtTier::Definitive && provider == nullptr)
        return false;
    tpose.twinLookedUpFor = key;
    tpose.twin.reset();
    tpose.twinName.clear();
    tpose.twinFrom = TPoseTool::TwinFrom::None;
    ++tpose.twinSerial;
    if (tier == Wc3ArtTier::Reforged) {
        edit::EditSession& session = *doc->state.edit;
        const u32 model = session.ModelIndex();
        if (model < session.Document().models.size()) {
            wem::RigDirections own = wem::DirectionsAtBind(session.Document().models[model]);
            if (!own.limbs.empty()) {
                tpose.twin = std::move(own);
                tpose.twinName = io::PathToUtf8(doc->state.modelPath.stem());
                tpose.twinFrom = TPoseTool::TwinFrom::Itself;
                return true;
            }
        }
    }
    // Only a DE unit out of the install has a twin by key: the same path one
    // layer down, under `_hd.w3mod:`, spelled however the key spells it — the
    // tier is read without regard to case, so the layer is too.
    if (tier != Wc3ArtTier::Definitive)
        return false;
    std::string folded = key;
    for (char& c : folded)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const std::string::size_type layer = folded.find("_de.w3mod:");
    if (layer == std::string::npos)
        return false;
    std::string twinKey = key;
    twinKey.replace(layer, 10, "_hd.w3mod:");
    const edit::DonorModel donor = edit::LoadStorageDonor(twinKey, *provider);
    if (!donor.ok())
        return false;
    tpose.twin = TwinDirections(donor.document->models[donor.model].nodes);
    if (!tpose.twin.has_value())
        return false;
    tpose.twinName = io::PathToUtf8(doc->state.modelPath.stem());
    tpose.twinFrom = TPoseTool::TwinFrom::Install;
    return true;
}

bool EditService::PickTPoseTwin(const std::filesystem::path& file) {
    Document* doc = documents_.Active();
    if (!doc)
        return false;
    // Any model the viewer opens, the way the Workshop reads a donor.
    const edit::DonorModel donor = edit::LoadDonorModel(file, service_.Scene().ActiveContentProvider());
    std::optional<wem::RigDirections> directions =
        donor.ok() ? TwinDirections(donor.document->models[donor.model].nodes) : std::nullopt;
    if (!directions.has_value()) {
        status_ = i18n::tr("edit.tpose.twin.refused");
        return false;
    }
    TPoseTool& tpose = doc->state.repose->tpose;
    tpose.twin = std::move(directions);
    tpose.twinName = io::PathToUtf8(file.stem());
    tpose.twinFrom = TPoseTool::TwinFrom::Picked;
    ++tpose.twinSerial;
    return true;
}

void EditService::ClearTPoseTwin(bool forGood) {
    Document* doc = documents_.Active();
    if (!doc)
        return;
    TPoseTool& tpose = doc->state.repose->tpose;
    tpose.twin.reset();
    tpose.twinName.clear();
    tpose.twinFrom = TPoseTool::TwinFrom::None;
    ++tpose.twinSerial;
    // The install's twin, if there is one, is found again on the next look —
    // unless a T was asked for, which no twin answers.
    if (forGood)
        tpose.twinLookedUpFor = io::PathToUtf8(doc->state.modelPath);
    else
        tpose.twinLookedUpFor.clear();
}

namespace {

/// The rest the press makes, and the dry run reports: one reading of the pose
/// (§5.2), with the grid lift on top when asked for.
std::vector<wem::Transform> ReposeRestFor(const wem::Document& document, u32 model, bool grid) {
    std::vector<wem::Transform> rest = edit::RestOfPose(document, model);
    if (grid && !rest.empty()) {
        // Q3, and it is one translation on every rest transform the pose
        // holds (a camera is not one): the figure where the re-bind is about to
        // leave it, dropped so its lowest point stands on z = 0. The clips are
        // not touched by it — a rest pose is where the model is WORKED on, not
        // where it plays.
        const wem::Extent stands = wem::RestExtent(document.models[model], rest);
        if (stands.valid()) {
            for (u32 n = 0; n < rest.size(); ++n)
                if (edit::ReposeHolds(document.models[model], n))
                    rest[n].translation.z -= stands.minimum.z;
        }
    }
    return rest;
}

} // namespace

bool EditService::MakeReposeRest() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    const u32 model = session.ModelIndex();
    if (model >= session.Document().models.size())
        return false;
    ReposeState& repose = *doc->state.repose;
    const std::vector<wem::Transform> rest = ReposeRestFor(session.Document(), model, repose.snapToGrid);
    // Take the change carries the pose's own deltas; the grid lift is on the
    // rest alone, so it plays as before either way.
    const std::vector<wem::PoseDelta> carry = repose.takeTheChange
                                                  ? edit::ReposeDeltas(session.Document().models[model])
                                                  : std::vector<wem::PoseDelta>{};
    wem::RebindOptions options;
    options.favourAnimations = repose.favourAnimations;
    options.carry = carry;
    edit::RebindOutcome bound = edit::MakeRestPose(session.Document(), model, rest, options,
                                                   edit::ReposeSlotOf(session.Document().models[model]));
    repose.report = bound.result;
    if (!bound.result.ok || bound.edit.empty())
        return false;
    session.Commit(std::move(bound.edit));
    // The pose is the rest now and the slot is empty: the mode stays armed
    // over it, ready for the next one.
    repose.tpose.solved = {};
    repose.tpose.score.reset();
    return true;
}

bool EditService::DiscardRepose() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    const u32 model = session.ModelIndex();
    if (model >= session.Document().models.size())
        return false;
    wem::Model& owner = session.Document().models[model];
    std::vector<u32> every(owner.nodes.size());
    for (u32 n = 0; n < every.size(); ++n)
        every[n] = n;
    edit::SkinSetupEdit step = edit::ZeroReposeJoints(owner, every);
    if (step.empty())
        return false;
    session.Commit(std::move(step));
    doc->state.repose->tpose.solved = {};
    ScoreTPose();
    return true;
}

bool EditService::TakeReposeClipFrame() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    const u32 model = session.ModelIndex();
    ReposeState& repose = *doc->state.repose;
    if (!edit::IsModelClip(session.Document(), model, repose.clip))
        return false;
    // The frame the slider shows: a clip shortened since keeps its old pick.
    const u32 ms = std::min(repose.clipMs, edit::ClipMs(session.Document().clips[repose.clip]));
    edit::ClipFrameTaken taken = edit::TakeClipFrame(session.Document(), model, repose.clip, ms);
    repose.clipScaled = std::move(taken.scaled);
    if (taken.edit.empty())
        return false;
    session.Commit(std::move(taken.edit));
    repose.tpose.solved = {};
    ScoreTPose();
    return true;
}

bool EditService::ReposeVerb(edit::wheel::ReposeCommand verb) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    const u32 model = session.ModelIndex();
    if (model >= session.Document().models.size())
        return false;
    wem::Model& owner = session.Document().models[model];
    const std::vector<u32> nodes = session.Selection().Nodes();
    edit::SkinSetupEdit step;
    switch (verb) {
    case edit::wheel::kReposeMatch: {
        // Give the limb back to the solve, then solve: the twin's, or the
        // canon's, directions again; every other joint set by hand stays.
        // One entry for both, and none when the solve finds nothing — which
        // is not a store that changed nothing after the zero: a limb the rule
        // leaves where it stands comes back to its bind that way.
        const std::vector<u32> joints = edit::TPoseLimbJoints(owner, nodes);
        if (joints.empty())
            return false;
        TPoseTool& tpose = doc->state.repose->tpose;
        const wem::TPoseResult was = tpose.solved;
        const TPoseTool::SolvedAt wasAt = tpose.solvedAt;
        edit::SkinSetupCapture capture;
        edit::CaptureSkinPoses(capture, owner);
        edit::CaptureSkinAllNodes(capture, owner);
        const edit::SkinSetupEdit zero = edit::ZeroReposeJoints(owner, joints);
        StoreSolvedTPose();
        if (tpose.solved.joints.empty() && tpose.solved.limbs.empty()) {
            if (!zero.empty())
                edit::Undo(session.Document(), zero, model);
            tpose.solved = was;
            tpose.solvedAt = wasAt;
            ScoreTPose();
            return false;
        }
        step = edit::MakeSkinSetupEdit(owner, std::move(capture));
        break;
    }
    case edit::wheel::kReposeMirror:
        step = edit::MirrorTPoseLimbs(session.Document(), model, nodes);
        break;
    case edit::wheel::kReposeStraighten:
        step = edit::StraightenTPoseLimbs(session.Document(), model, nodes);
        break;
    case edit::wheel::kReposeZero:
        step = edit::ZeroReposeJoints(owner, nodes);
        break;
    case edit::wheel::kReposeCommandCount:
        return false;
    }
    if (step.empty())
        return false;
    session.Commit(std::move(step));
    ScoreTPose();
    return true;
}

void EditService::RefreshReposeReport() {
    Document* doc = documents_.Active();
    // One at a time: a change while one runs is picked up when it lands.
    if (!doc || !doc->state.edit || reportRunning_)
        return;
    edit::EditSession& session = *doc->state.edit;
    const u32 model = session.ModelIndex();
    ReposeState& repose = *doc->state.repose;
    // Nothing is running, so a run this document still waits on landed while
    // another tab was up, and was dropped: it is measured again.
    if (repose.measuring) {
        repose.measuring = false;
        repose.reportKey = {};
    }
    if (repose.gesturing)
        return;
    const ReposeState::ReportKey key{session.Serial(), session.Revision(), session.StepSerial(),
                                    repose.snapToGrid, repose.favourAnimations, repose.takeTheChange};
    if (key == repose.reportKey || model >= session.Document().models.size())
        return;
    repose.reportKey = key;

    // The copy here, where the document is owned; the re-bind on the task
    // thread: 7.5 ms on the HD footman but 17.5 ms on the corpus model with
    // the most clips (340), past a frame's 16 ms (§0 row 14).
    struct Job {
        wem::Document scratch;
        std::vector<wem::Transform> rest;
        wem::RebindOptions options;
        std::vector<wem::PoseDelta> carry;
        wem::RebindResult result;
        ReposeState::ReportKey key;
    };
    auto job = std::make_shared<Job>();
    job->scratch = edit::ReposeScratch(session.Document(), model);
    job->rest = ReposeRestFor(session.Document(), model, repose.snapToGrid);
    job->options.favourAnimations = repose.favourAnimations;
    if (repose.takeTheChange) {
        job->carry = edit::ReposeDeltas(session.Document().models[model]);
        job->options.carry = job->carry;
    }
    job->key = key;
    reportRunning_ = true;
    repose.measuring = true;
    tasks_.Run(
        i18n::tr("edit.repose.report.measuring"),
        [job](io::ProgressMonitor&) {
            job->result = wem::Rebind(job->scratch, 0, job->rest, job->options);
            return io::TaskResult::Ok();
        },
        [this, job](const io::TaskOutcome& outcome) {
            reportRunning_ = false;
            // Another tab up: this document keeps `measuring`, and its next
            // refresh runs again.
            Document* doc = documents_.Active();
            if (!doc || !doc->state.edit || doc->state.edit->Serial() != job->key.session)
                return;
            ReposeState& repose = *doc->state.repose;
            repose.measuring = false;
            // Moved on while it ran: the next frame asks again.
            if (!outcome.ok || repose.reportKey != job->key)
                return;
            const edit::EditSession& session = *doc->state.edit;
            if (session.Revision() != job->key.revision || session.StepSerial() != job->key.steps) {
                repose.reportKey = {};
                return;
            }
            // A pose that moves nothing has nothing to report; a refusal does.
            if (!job->result.ok || job->result.nodesMoved > 0)
                repose.report = std::move(job->result);
            else
                repose.report.reset();
        },
        /*cancellable=*/false, /*modal=*/false);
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
    if (wem::IsStarCraft(session.DrawnProfile()))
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

// ---- The Profiles workspace ------------------------------------------------------

bool EditService::WritesBeside() const {
    const Document* doc = documents_.Active();
    return doc && doc->state.edit && !BesideFile(*doc->state.edit, doc->state).empty();
}

bool EditService::AddProfile(wem::ProfileId profile, wem::ProfileId from, const edit::CrossingChoices* choices) {
    edit::EditSession* session = Session();
    if (!session)
        return false;
    const edit::ProfileRefusal refusal = edit::CanAddProfile(session->Document(), profile, from);
    char line[256];
    if (refusal != edit::ProfileRefusal::None) {
        status_ = i18n::tr(edit::ProfileRefusalKey(refusal));
        return false;
    }
    wem::Diagnostics report;
    edit::ProfileEdit add = edit::AddProfile(session->Document(), profile, from, session->Profile(), &report,
                                             &session->State<edit::ProfileHooks>().crossing,
                                             choices ? *choices : edit::CrossingChoices{});
    if (add.empty()) {
        std::snprintf(line, sizeof(line), i18n::tr("profiles.status.add_failed"),
                      i18n::tr(edit::ProfileNameKey(profile)), i18n::tr(edit::ProfileNameKey(from)));
        status_ = line;
        std::fprintf(stderr, "[viewer] %s\n%s", status_.c_str(),
                     io::DescribeWemDiagnostics(report).c_str());
        return false;
    }
    session->Commit(std::move(add));
    // A derive is always lossy, and what it cost is worth saying where it can
    // be read in full: the count here, the rows in the log.
    std::snprintf(line, sizeof(line), i18n::tr("profiles.status.added"),
                  i18n::tr(edit::ProfileNameKey(profile)), i18n::tr(edit::ProfileNameKey(from)),
                  static_cast<int>(report.bySeverity(wem::Severity::Warning).size()));
    status_ = line;
    std::printf("[viewer] %s\n", status_.c_str());
    if (!report.empty())
        std::fprintf(stderr, "%s", io::DescribeWemDiagnostics(report).c_str());
    return true;
}

bool EditService::RemoveProfile(wem::ProfileId profile) {
    edit::EditSession* session = Session();
    if (!session)
        return false;
    const edit::ProfileRefusal refusal =
        edit::CanRemoveProfile(session->Document(), profile, session->Profile());
    if (refusal != edit::ProfileRefusal::None) {
        status_ = i18n::tr(edit::ProfileRefusalKey(refusal));
        return false;
    }
    wem::Diagnostics report;
    session->Commit(edit::RemoveProfile(session->Document(), profile, session->Profile(), &report));
    char line[256];
    std::snprintf(line, sizeof(line), i18n::tr("profiles.status.removed"),
                  i18n::tr(edit::ProfileNameKey(profile)));
    status_ = line;
    std::printf("[viewer] %s\n", status_.c_str());
    if (!report.empty())
        std::fprintf(stderr, "%s", io::DescribeWemDiagnostics(report).c_str());
    return true;
}

bool EditService::ActivateProfile(wem::ProfileId profile) {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session)
        return false;
    const edit::ProfileRefusal refusal =
        edit::CanActivateProfile(session->Document(), profile, session->Profile());
    if (refusal != edit::ProfileRefusal::None) {
        status_ = i18n::tr(edit::ProfileRefusalKey(refusal));
        return false;
    }
    session->Settle();
    wem::Diagnostics report;
    // Straight back across games is the undo of the move, exact where a
    // conversion back is not (WEM_ANIMATION_RUNTIME_DESIGN.md §3.7).
    if (const usize back = edit::CursorBeforeMove(*session, profile); back != edit::kNoMove) {
        while (session->JournalCursor() > back && session->Undo()) {
        }
    } else {
        // A move to another game converts the clips and the units, and says
        // what it did.
        session->Commit(edit::ActivateProfile(session->Document(), profile, session->Profile(), &report));
    }
    // Another profile is another file in another render mode: rebuilt now,
    // rather than a quarter-second behind the button.
    RebuildActor(*doc);
    status_ = EnteredLine(profile);
    std::printf("[viewer] %s\n", status_.c_str());
    if (!report.empty())
        std::fprintf(stderr, "%s", io::DescribeWemDiagnostics(report).c_str());
    return true;
}

bool EditService::ConvertProfile(wem::ProfileId profile) {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session)
        return false;
    const edit::ProfileRefusal refusal = edit::CanConvertProfile(session->Document(), profile);
    if (refusal != edit::ProfileRefusal::None) {
        status_ = i18n::tr(edit::ProfileRefusalKey(refusal));
        return false;
    }
    session->Settle();
    const wem::ProfileId from = edit::ConvertSource(session->Document(), profile);
    wem::Diagnostics report;
    session->Commit(edit::ConvertProfile(session->Document(), profile, session->Profile(), &report));
    // The edited profile renamed is the same file read from another art tier,
    // or written for the other StarCraft game.
    if (session->Profile() == profile)
        RebuildActor(*doc);
    char line[256];
    std::snprintf(line, sizeof(line), i18n::tr("profiles.status.converted"),
                  i18n::tr(edit::ProfileNameKey(from)), i18n::tr(edit::ProfileNameKey(profile)));
    status_ = line;
    std::printf("[viewer] %s\n", status_.c_str());
    if (!report.empty())
        std::fprintf(stderr, "%s", io::DescribeWemDiagnostics(report).c_str());
    return true;
}

bool EditService::RecomputeExtents() {
    edit::EditSession* session = Session();
    if (!session)
        return false;
    // Its builder measures the meshes: an open gesture is applied first, so
    // what is measured is what is journalled (plan C45).
    session->Settle();
    const auto started = std::chrono::steady_clock::now();
    const u32 model = session->ModelIndex();
    const bool changed = session->Commit(
        edit::RecomputeExtents(session->Document(), model, edit::SessionExtentOptions(*session)));
    const f32 ms = std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(
                       std::chrono::steady_clock::now() - started)
                       .count();
    char line[256];
    if (changed)
        std::snprintf(line, sizeof(line), i18n::tr("edit.extents.done"),
                      static_cast<int>(edit::ListTimelineClips(session->Document(), model).animations.size()));
    else
        std::snprintf(line, sizeof(line), "%s", i18n::tr("edit.extents.current"));
    status_ = line;
    std::printf("[viewer] %s (%.1f ms)\n", status_.c_str(), static_cast<double>(ms));
    return changed;
}

void EditService::PrepareExport() {
    edit::EditSession* session = Session();
    if (!session)
        return;
    // A saved file is what the screen shows (§5.4).
    session->Settle();
    RecomputeExtents();
    SyncIfStale();
}

void EditService::ApplyTimelineSpeed(const Document* doc) {
    const f32 want = doc && doc->state.edit && TimelinePlaying() ? doc->state.edit->Timeline().speed : 1.0f;
    if (want == timelineScale_)
        return;
    service_.Scene().SetTimeScale(want);
    timelineScale_ = want;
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
    if (state.lodPreview != 0 && !staged.document.models.empty() && !wem::IsStarCraft(drawn)) {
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
    // The formats whose conversion is the document's alone: an `.mdx` and an `.m3`.
    const char* format = wem::Profile(drawn).formatId;
    if (!format || (std::string_view(format) != "mdx" && std::string_view(format) != "m3"))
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
        if (wem::IsStarCraft(drawn))
            m3Elements = next.ElementsOf(session->Document(), modelIndex, drawn);
        for (const u32 mesh : *reshaped) {
            const std::vector<u32>& parts = state.drawn->Parts()[mesh];
            std::vector<wem::DrawnElements> elements =
                wem::IsStarCraft(drawn) ? std::vector<wem::DrawnElements>{}
                                        : wem::MdxMeshElements(session->Document(), modelIndex, mesh, drawn,
                                                               state.builtSecondUvSet);
            for (usize k = 0; k < parts.size(); ++k) {
                if (wem::IsStarCraft(drawn) && parts[k] < m3Elements.size())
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

// ---- What the header's callers ask about the preview, the recorders and the bake ----

bool EditService::PhysicsPreviewPlaying() const {
    return impl_->preview.playing;
}

std::span<const WorldForce> EditService::PhysicsWorldForces() const {
    return impl_->preview.world;
}

std::span<const Matrix44f> EditService::PhysicsPreviewFrames() const {
    return impl_->preview.pose.frame.empty() ? impl_->preview.rest.frame : impl_->preview.pose.frame;
}

bool EditService::PhysicsPreviewLive() const {
    return !impl_->preview.pose.frame.empty();
}

std::span<const ClothState> EditService::PhysicsClothStates() const {
    return impl_->preview.cloth && !impl_->preview.pose.frame.empty() ? impl_->preview.cloth->States()
                                                           : std::span<const ClothState>{};
}

bool EditService::SimulateRunning() const {
    return impl_->recorder.Running();
}

f32 EditService::SimulateProgress() const {
    return impl_->recorder.Progress();
}

bool EditService::Baking() const {
    return impl_->baker.Running();
}

bool EditService::BakingIn(u64 session) const {
    return impl_->baker.Running() && impl_->baker.Session() == session;
}

f32 EditService::BakeShareDone() const {
    return impl_->baker.Progress();
}

void EditService::CancelBake() {
    impl_->baker.Cancel();
}

const EditService::BakeStatus& EditService::LastBake() const {
    return impl_->lastBake;
}

bool EditService::SimulateOutOfDate() const {
    return impl_->recorder.OutOfDate() || impl_->recorder.Running();
}

std::span<const ::whiteout::models::wem::BodySwitch> EditService::SimulateSwitches() const {
    return impl_->simulateSwitches;
}

bool EditService::FractureBaking() const {
    return impl_->fractureBaker.Running();
}

f32 EditService::FractureBakeProgress() const {
    return impl_->fractureBaker.Progress();
}

bool EditService::FractureRecording() const {
    return impl_->fractureRecorder.Running();
}

const ConversionOptimize& EditService::Optimize() const {
    return impl_->optimize;
}

bool EditService::ReposeOpen() const {
    return Repose().open;
}

} // namespace whiteout::flakes
