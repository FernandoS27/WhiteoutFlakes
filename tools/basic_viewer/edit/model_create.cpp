#include "edit/model_create.h"

#include "edit/anim_edits.h"
#include "edit/edit_scope.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/materials/looks.h>
#include <whiteout/models/wem/nodes/tree.h>

namespace whiteout::flakes::edit {

namespace {

/// The first animation a new model has. Warcraft III finds a model's idle by
/// name, and "Stand" is the name; one second, looping, is what an idle is.
constexpr const char* kFirstClipName = "Stand";
constexpr f32 kFirstClipSeconds = 1.0f;

} // namespace

std::span<const wem::ProfileId> NewModelProfiles() {
    // Registry order, which is also the order they were asked for. The
    // prompt's default is `NewModelSpec`'s, not this list's first row.
    static constexpr wem::ProfileId kOffered[] = {
        wem::ProfileId::Generic,
        wem::ProfileId::Wc3Classic,
        wem::ProfileId::Wc3Reforged,
        wem::ProfileId::Wc3Definitive,
#if WDX_ENABLE_M3
        wem::ProfileId::Sc2,
        wem::ProfileId::Heroes,
#endif
    };
    return kOffered;
}

wem::Document NewModelDocument(const NewModelSpec& spec) {
    const std::string name = spec.name.empty() ? kDefaultName : spec.name;

    wem::Document document;
    document.name = name;
    document.declare(spec.profile);
    document.defaultProfile = spec.profile;

    wem::Model model;
    model.name = name;
    // The tree an import of the profile's game produces, which is the rig the
    // editor's gate names for it (`EditedRig`): Warcraft III's one bind-pose
    // row with pivots relative, or `.m3`'s IREF, an inverse model-space
    // matrix per bone, beside which `AddNode` seeds each new bone's value.
    wem::PoseSchema schema;
    if (EditedRig(spec.profile) == wem::RigConvention::ExplicitBind) {
        schema.name = "iref";
        schema.space = wem::PoseSpace::Model;
        schema.inverse = true;
        schema.storage = wem::PoseStorage::Matrix;
    }
    model.nodes.poseSchema.push_back(schema);
    model.nodes.authoritativePose = 0;
    model.nodes.rig = EditedRig(spec.profile);

    // The profile's set, present and empty. Declaring a profile and carrying no
    // set for it is the hole the coverage rule reports; carrying an empty one
    // over a model with no slots is a model nothing is bound in, which is what
    // an empty model is.
    wem::ProfileMaterialSet set;
    set.profile = spec.profile;
    set.looks = wem::LookTable::Single();
    set.defaultLook = 0;
    model.profileSets.push_back(std::move(set));

    document.models.push_back(std::move(model));
    wem::Model& made = document.models.front();

    // A root bone, and Create's own: the first mesh made in the Mesh workspace
    // binds every vertex to the model's first bone, and a geoset bound to none
    // has no matrix palette for the file to write and nothing for the game to
    // draw it with.
    AddNode(made.nodes, BeginDraft(CreateTool::Bone, made.nodes, wem::kInvalidNode, {}, spec.profile).node);
    // And the bind frame row entering Edit Mode gives a file's tree
    // (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO2): a turn is a frame here too.
    wem::SeedBindFrames(made.nodes);

    // And one animation, Sequences' own. A Warcraft III model with no
    // sequence at all is not a model the game can use, and an idle is the one
    // every model has; deleting it is one command in the Animations workspace.
    NewClip first;
    first.name = kFirstClipName;
    first.duration = kFirstClipSeconds;
    first.looping = true;
    AddClip(document, 0, first);

    return document;
}

} // namespace whiteout::flakes::edit
