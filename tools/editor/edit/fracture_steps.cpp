#include "edit/fracture_steps.h"

#include "edit/edit_session.h"

namespace whiteout::flakes::edit {

namespace {

std::vector<IndexRef> RefsOf(FractureSettings& settings) {
    std::vector<IndexRef> refs;
    refs.reserve(settings.targets.size() + 3);
    for (FractureTargetRow& row : settings.targets)
        refs.push_back({HandleKind::Mesh, &row.mesh});
    refs.push_back({HandleKind::Clip, &settings.clip});
    refs.push_back({HandleKind::Material, &settings.inside});
    refs.push_back({HandleKind::Texture, &settings.fillingTexture});
    return refs;
}

} // namespace

std::vector<std::string> FollowFracture(const EditSession& session, FractureStep& step) {
    FractureSettings& settings = step.settings;
    const std::vector<IndexRef> refs = RefsOf(settings);
    std::vector<std::string> gone = step.follow.Follow(session, refs);
    if (gone.empty())
        return gone;
    std::erase_if(settings.targets, [](const FractureTargetRow& row) { return row.mesh == wem::kInvalidIndex; });
    if (settings.inside == wem::kInvalidIndex)
        settings.insideMade = false;
    // One made over a texture that is gone is made of the outside's again.
    if (settings.filling == 2 && settings.fillingTexture == wem::kInvalidIndex)
        settings.filling = 0;
    AnchorFracture(session, step);
    return gone;
}

void AnchorFracture(const EditSession& session, FractureStep& step) {
    const std::vector<IndexRef> refs = RefsOf(step.settings);
    step.follow.Anchor(session, refs);
}

} // namespace whiteout::flakes::edit
