#include "features/face_files.h"

#include "app/viewer_app.h"
#include "documents/document.h"
#include "documents/document_manager.h"
#include "edit/edit_session.h"
#include "export/model_export_service.h"
#include "whiteout/flakes/util/path_utf8.h"

#if WDX_HAVE_FACE
#include "documents/playback_controller.h"
#include "edit/facefx_edit.h"
#include "export/texture_io.h"
#include "face/face_fit.h"
#include "face/face_library.h"
#include "features/face_preview.h"
#include "features/game_features.h"
#include "renderer/model/model_instance.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/converters.h>
#if WDX_ENABLE_M3
#include "io/m3/m3_model_adapter.h"

#include <whiteout/models/m3/parser.h>
#endif

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <span>
#endif

#include <system_error>

namespace whiteout::flakes {

std::filesystem::path FaceFolderOf(const DocumentState& state) {
    if (state.edit && !state.edit->SavePath().empty())
        return state.edit->SavePath().parent_path();
    // A model read out of storage names an archive path, not a file on disk.
    const std::filesystem::path& model = state.modelPath;
    std::error_code ec;
    if (model.empty() || !model.is_absolute() || !std::filesystem::is_directory(model.parent_path(), ec))
        return {};
    return model.parent_path();
}

std::string FaceStemOf(const DocumentState& state) {
    if (state.edit && !state.edit->SavePath().empty())
        return io::PathToUtf8(state.edit->SavePath().stem());
    return io::PathToUtf8(state.modelPath.stem());
}

std::string GameFaceActorName(const std::filesystem::path& model) {
    return io::PathToUtf8(model.stem()) + ".facefx";
}

#if WDX_HAVE_FACE

namespace {

namespace mdx = ::whiteout::mdx;
namespace wem = ::whiteout::models::wem;
using face::BindFrame;
using face::BindModel;
using face::BindNode;
using face::FrameGame;

/// A StarCraft II model is a hundredth of Warcraft III's size, as the exports
/// scale it (`ConversionReport::scale`).
constexpr f32 kStarCraftUnit = 100.0f;

bool HasExtension(const std::filesystem::path& path, std::string_view ext) {
    const std::string have = io::PathToUtf8(path.extension());
    return have.size() == ext.size() && std::equal(have.begin(), have.end(), ext.begin(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == b;
           });
}

std::optional<FrameGame> GameOfModel(const std::filesystem::path& path) {
    if (HasExtension(path, ".mdx") || HasExtension(path, ".mdl"))
        return FrameGame::Warcraft3;
    if (HasExtension(path, ".m3"))
        return FrameGame::StarCraft2;
    return std::nullopt;
}

std::vector<u8> ReadDisk(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return {};
    return std::vector<u8>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/// The model file @p path: on disk when it is a drive path, else through @p provider.
std::vector<u8> ReadModelBytes(io::IContentProvider* provider, const std::filesystem::path& path) {
    if (path.is_absolute())
        return ReadDisk(path);
    if (!provider)
        return {};
    std::optional<std::vector<u8>> bytes = provider->ReadFile(io::PathToUtf8(path));
    return bytes ? std::move(*bytes) : std::vector<u8>{};
}

/// Row-vector composition: @p local, then @p parent.
BindFrame Compose(const BindFrame& local, const BindFrame& parent) {
    BindFrame out{};
    for (usize r = 0; r < 4; ++r)
        for (usize c = 0; c < 3; ++c)
            out[r * 3 + c] = local[r * 3] * parent[c] + local[r * 3 + 1] * parent[3 + c] +
                             local[r * 3 + 2] * parent[6 + c] + (r == 3 ? parent[9 + c] : 0.0f);
    return out;
}

/// The nodes of a Warcraft III model in object-id order, framed as `BPOS`
/// frames them: the identity at the pivot where it states none.
BindModel Warcraft3Model(const mdx::Model& model) {
    std::vector<const mdx::Node*> nodes;
    const auto add = [&](const auto& records) {
        for (const auto& record : records)
            nodes.push_back(&record.node);
    };
    add(model.bones);
    add(model.helpers);
    add(model.attachments);
    add(model.lights);
    add(model.particleEmitters);
    add(model.particleEmitters2);
    add(model.ribbonEmitters);
    add(model.cornEmitters);
    add(model.eventObjects);
    add(model.collisionShapes);
    std::sort(nodes.begin(), nodes.end(), [](const mdx::Node* a, const mdx::Node* b) { return a->objectId < b->objectId; });
    std::set<u32> ids;
    for (const mdx::Node* node : nodes)
        ids.insert(node->objectId);
    std::map<u32, u32> indexOf;
    BindModel out;
    // Parents first: a node waits for its parent, where the file has it.
    std::vector<bool> placed(nodes.size(), false);
    for (bool progressed = true; progressed;) {
        progressed = false;
        for (usize i = 0; i < nodes.size(); ++i) {
            const mdx::Node& node = *nodes[i];
            const bool rooted = !ids.contains(node.parentId);
            if (placed[i] || (!rooted && !indexOf.contains(node.parentId)))
                continue;
            BindNode bind;
            bind.name = node.name;
            bind.parent = rooted ? face::kNoNode : indexOf.at(node.parentId);
            bind.id = node.objectId;
            if (node.objectId < model.bindPoses.size()) {
                std::copy(model.bindPoses[node.objectId].begin(), model.bindPoses[node.objectId].end(),
                          bind.bind.begin());
            } else if (node.objectId < model.pivotPoints.size()) {
                const Vector3f& pivot = model.pivotPoints[node.objectId];
                bind.bind[9] = pivot.x;
                bind.bind[10] = pivot.y;
                bind.bind[11] = pivot.z;
            }
            indexOf[node.objectId] = static_cast<u32>(out.nodes.size());
            out.nodes.push_back(std::move(bind));
            placed[i] = progressed = true;
        }
    }
    return out;
}

#if WDX_ENABLE_M3
namespace wm3 = ::whiteout::m3;

/// A bone's rest as a frame: each row its scaled axis's image, then its place.
BindFrame RestFrame(const wm3::Bone& bone) {
    const Quaternion& q = bone.rotation.initValue;
    const Vector3f& s = bone.scale.initValue;
    const Vector3f& t = bone.position.initValue;
    const f32 xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const f32 xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const f32 wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    return {s.x * (1 - 2 * (yy + zz)), s.x * 2 * (xy + wz),       s.x * 2 * (xz - wy),
            s.y * 2 * (xy - wz),       s.y * (1 - 2 * (xx + zz)), s.y * 2 * (yz + wx),
            s.z * 2 * (xz + wy),       s.z * 2 * (yz - wx),       s.z * (1 - 2 * (xx + yy)),
            t.x,                       t.y,                       t.z};
}

/// The bones of a StarCraft II model at rest, in its own frames: each local
/// rest composed down its chain.
BindModel StarCraft2Model(const wm3::Model& model) {
    BindModel out;
    constexpr u16 kRoot = 0xFFFF;
    const usize count = model.bones.size();
    std::vector<u32> indexOf(count, face::kNoNode);
    // Parents first, whatever order the file keeps.
    for (bool progressed = true; progressed;) {
        progressed = false;
        for (usize i = 0; i < count; ++i) {
            const wm3::Bone& bone = model.bones[i];
            const bool rooted = bone.parentIndex == kRoot || bone.parentIndex >= count;
            if (indexOf[i] != face::kNoNode || (!rooted && indexOf[bone.parentIndex] == face::kNoNode))
                continue;
            BindNode node;
            node.name = bone.name.substr(0, bone.name.find('\0'));
            node.parent = rooted ? face::kNoNode : indexOf[bone.parentIndex];
            node.bind = rooted ? RestFrame(bone) : Compose(RestFrame(bone), out.nodes[node.parent].bind);
            node.id = static_cast<i64>(i);
            indexOf[i] = static_cast<u32>(out.nodes.size());
            out.nodes.push_back(std::move(node));
            progressed = true;
        }
    }
    return out;
}

const io::M3ModelAdapter* M3SourceOf(const renderer::model::Actor* actor) {
    return actor && actor->animation.HasSource()
               ? dynamic_cast<const io::M3ModelAdapter*>(actor->animation.Source().get())
               : nullptr;
}
#endif

/// The model in @p bytes in its own game's frames, by @p path's format.
std::optional<BindModel> FileModel(std::span<const u8> bytes, const std::filesystem::path& path) {
    if (bytes.empty())
        return std::nullopt;
    if (HasExtension(path, ".mdx") || HasExtension(path, ".mdl")) {
        mdx::Parser parser;
        const mdx::Model model =
            parser.parse(bytes, HasExtension(path, ".mdl") ? mdx::MDLXFormat::MDL : mdx::MDLXFormat::MDX);
        if (parser.lastParseFailed())
            return std::nullopt;
        return Warcraft3Model(model);
    }
#if WDX_ENABLE_M3
    if (HasExtension(path, ".m3")) {
        wm3::Parser parser;
        const wm3::Model model = parser.parse(bytes);
        if (parser.lastParseFailed())
            return std::nullopt;
        return StarCraft2Model(model);
    }
#endif
    return std::nullopt;
}

/// The active model's file as it was read, in the common space at its own unit.
BindModel FileFaceModel(ViewerApp& app) {
    const Document* doc = app.Documents().Active();
    if (!doc)
        return {};
    const std::filesystem::path& path = doc->state.modelPath;
    const std::optional<FrameGame> game = GameOfModel(path);
    if (!game)
        return {};
    const std::optional<BindModel> model = FileModel(ReadModelBytes(doc->provider.get(), path), path);
    return model ? face::ModelSpaceOf(*model, *game, 1.0f) : BindModel{};
}

/// The active model as it stands, in the frames of a rig of @p frames: the
/// edit buffer or held document for Warcraft III's, the actor's own `.m3` for
/// StarCraft II's (in Edit Mode, the buffer's), else the file.
BindModel ModelAsItStands(ViewerApp& app, FrameGame frames) {
    DocumentState& state = app.Documents().ActiveState();
    if (frames == FrameGame::Warcraft3) {
        if (state.edit)
            return edit::FaceFxRigOf(*state.edit);
        if (const wem::Document* held = app.Exports().HeldDocument(); held && !held->models.empty())
            return edit::FaceFxRigOf(held->models.front().nodes);
    }
#if WDX_ENABLE_M3
    else if (const io::M3ModelAdapter* m3 = M3SourceOf(app.Playback().FocusActor())) {
        return face::ModelSpaceOf(StarCraft2Model(m3->SourceModel()), FrameGame::StarCraft2, 1.0f);
    }
#endif
    return FileFaceModel(app);
}

std::string LabelOf(const face::FaceRigFile& rig) {
    const usize slash = rig.path.find_last_of("/\\");
    const std::string leaf = slash == std::string::npos ? rig.path : rig.path.substr(slash + 1);
    const std::string name = rig.RigName();
    return name.empty() || name == leaf ? leaf : name + " (" + leaf + ")";
}

/// @p files written into @p folder, each named in the outcome.
ExportOutcome WriteFiles(const face::WrittenFace& face, const std::filesystem::path& folder) {
    ExportOutcome outcome;
    outcome.notes = face.notes;
    for (const face::FaceFile& file : face.files) {
        const std::filesystem::path path = folder / io::FsPathFromUtf8(file.name);
        if (!WriteFileCreatingDirs(path, file.bytes)) {
            outcome.error = "could not write " + io::PathToUtf8(path);
            return outcome;
        }
        outcome.summary.push_back("Wrote " + io::PathToUtf8(path));
    }
    outcome.ok = true;
    return outcome;
}

} // namespace

std::optional<ModelFace> ActiveModelFace(ViewerApp& app) {
    Document* doc = app.Documents().Active();
    if (!doc)
        return std::nullopt;
    DocumentState& state = doc->state;
    const wem::Document* held = app.Exports().HeldDocument();
    const wem::Model* model = nullptr;
    if (state.edit && state.edit->ModelIndex() < state.edit->Document().models.size())
        model = &state.edit->Document().models[state.edit->ModelIndex()];
    else if (held && !held->models.empty())
        model = &held->models.front();

    // The FaceFX node's file, where the model has one that opens.
    if (const std::string path = model ? wem::FaceFxActorPath(*model) : std::string(); !path.empty()) {
        ModelFace face;
        face.nodePath = path;
        std::string why;
        if (face::IsWfdPath(path)) {
            if (const std::filesystem::path folder = FaceFolderOf(state); !folder.empty())
                face.rig = face::ReadWfdRig(folder / io::FsPathFromUtf8(path), &why);
        } else if (doc->provider) {
            const std::vector<std::string> candidates = face::Warcraft3RigCandidates(path);
            face.rig = face::ReadRig(*doc->provider, face::FaceGame::Warcraft3, candidates, &why);
        }
        if (face.rig) {
            face.own = edit::IsOwnFaceFxActor(io::PathToUtf8(state.modelPath.stem()), path);
            face.before = state.edit ? edit::FaceFxFitModelsOf(*state.edit, path).before
                                     : edit::FaceFxRigOf(model->nodes);
            face.label = LabelOf(*face.rig);
            return face;
        }
    }

    // Else what the Face group plays on it, made for the model as it was read.
    FacePreview* preview = app.Features().Face();
    std::shared_ptr<const face::FaceRigFile> rig = preview ? preview->BoundRig() : nullptr;
    if (!rig)
        return std::nullopt;
    ModelFace face;
    face.rig = rig;
    face.own = rig->game == face::FaceGame::Wfd;
    face.before = FileFaceModel(app);
    face.label = LabelOf(*rig);
    return face;
}

ExportOutcome SaveFaceWfd(ViewerApp& app, const ModelFace& face, const std::filesystem::path& folder,
                          std::string_view stem, bool* refitted) {
    ExportOutcome outcome;
    if (!face.rig) {
        outcome.refused = true;
        outcome.error = "no face";
        return outcome;
    }
    BindModel after = ModelAsItStands(app, face::FramesOf(*face.rig));
    // A model not known on one side is the other: the face as it is.
    const BindModel& before = face.before.nodes.empty() ? after : face.before;
    if (after.nodes.empty())
        after = before;
    std::string why;
    const std::optional<face::WrittenFace> written =
        face::WriteFace(*face.rig, before, after, face.own, face::FaceTarget::Wfd, stem, &why);
    if (!written) {
        outcome.error = why;
        return outcome;
    }
    if (refitted)
        *refitted = !written->fit.Fits();
    return WriteFiles(*written, folder);
}

ExportOutcome WriteGameFace(const ModelFace& face, const std::filesystem::path& model, std::string_view subfolder) {
    ExportOutcome outcome;
    const std::optional<FrameGame> target = GameOfModel(model);
    if (!face.rig || !target) {
        outcome.refused = true;
        outcome.error = "no face, or not a Warcraft III or StarCraft II model";
        return outcome;
    }
    // The model as it was written: what the export kept of the bones, and
    // where it put them.
    const std::optional<BindModel> written = FileModel(ReadDisk(model), model);
    if (!written) {
        outcome.error = io::PathToUtf8(model.filename()) + " did not read back";
        return outcome;
    }
    // Into the other game the model shrank or grew with its axes turned; the
    // face crosses with it.
    const FrameGame frames = face::FramesOf(*face.rig);
    const f32 unit = frames == *target                  ? 1.0f
                     : *target == FrameGame::StarCraft2 ? kStarCraftUnit
                                                        : 1.0f / kStarCraftUnit;
    const BindModel after = face::ModelSpaceOf(*written, *target, unit);
    const BindModel& before = face.before.nodes.empty() ? after : face.before;
    std::string why;
    const std::optional<face::WrittenFace> made = face::WriteFace(
        *face.rig, before, after, face.own,
        *target == FrameGame::Warcraft3 ? face::FaceTarget::Warcraft3 : face::FaceTarget::StarCraft2,
        io::PathToUtf8(model.stem()), &why);
    if (!made) {
        outcome.error = why;
        return outcome;
    }
    std::string under(subfolder);
    std::replace(under.begin(), under.end(), '\\', '/');
    return WriteFiles(*made, model.parent_path() / io::FsPathFromUtf8(under));
}

#else

std::optional<ModelFace> ActiveModelFace(ViewerApp&) {
    return std::nullopt;
}

ExportOutcome SaveFaceWfd(ViewerApp&, const ModelFace&, const std::filesystem::path&, std::string_view, bool*) {
    ExportOutcome outcome;
    outcome.refused = true;
    outcome.error = "built without faces";
    return outcome;
}

ExportOutcome WriteGameFace(const ModelFace&, const std::filesystem::path&, std::string_view) {
    ExportOutcome outcome;
    outcome.refused = true;
    outcome.error = "built without faces";
    return outcome;
}

#endif // WDX_HAVE_FACE

} // namespace whiteout::flakes
