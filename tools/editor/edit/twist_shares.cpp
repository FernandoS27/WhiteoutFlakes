#include "edit/twist_shares.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_sample.h"
#include "edit/edit_session.h"

#include <whiteout/models/wem/rigging/followers.h>
#include <whiteout/models/wem/rigging/limbs.h>

#include <algorithm>

namespace whiteout::flakes::edit {

namespace {

namespace wem = ::whiteout::models::wem;

/// How the clips are read: a sample a tenth of a second apart, and no more
/// poses than this over all of them.
constexpr u32 kStepMs = 100;
constexpr usize kMostPoses = 160;
/// A hand that turns less than this over every clip says nothing of a share:
/// three degrees, the floor the T-pose solve measures at.
constexpr f32 kSpreadRad = 3.0f * 3.14159265f / 180.0f;
/// Below this fit (r²) a measured line is noise, and the share is none.
constexpr f32 kSteady = 0.5f;

struct TwistShareCache {
    u32 revision = ~0u;
    u32 model = ~0u;
    std::vector<f32> shares;
};

} // namespace

std::vector<f32> TwistSharesOf(const wem::Document& document, u32 model) {
    if (model >= document.models.size())
        return {};
    const wem::NodeTree& tree = document.models[model].nodes;
    std::vector<f32> shares(tree.size(), 0.0f);
    const std::vector<Matrix44f> rest = wem::RestFrames(tree);
    // The limbs, and whether any bone of one waits on a measure.
    std::vector<wem::Limb> limbs;
    bool measure = false;
    for (u32 n = 0; n < tree.size(); ++n) {
        if (tree.nodes[n].removed || tree.nodes[n].rig.role != wem::RigRole::End)
            continue;
        const std::optional<wem::Limb> limb = wem::LimbOf(tree, n);
        if (!limb || limb->lower == wem::kInvalidNode)
            continue;
        const std::vector<u32> twists = wem::ForearmTwists(tree, *limb, rest);
        if (twists.empty())
            continue;
        limbs.push_back(*limb);
        for (const u32 bone : twists) {
            const f32 own = tree.nodes[bone].rig.twistShare;
            shares[bone] = own > 0.0f ? own : 0.0f;
            measure = measure || own == 0.0f;
        }
    }
    if (!measure)
        return shares;
    // The model's own animations, sampled; each limb measured over them.
    std::vector<std::vector<Matrix44f>> poses;
    for (u32 c = 0; c < document.clips.size() && poses.size() < kMostPoses; ++c) {
        if (!IsModelClip(document, model, c) || IsGlobalLoop(document.clips[c]))
            continue;
        const u32 duration = ClipMs(document.clips[c]);
        for (u32 t = 0; t <= duration && poses.size() < kMostPoses; t += kStepMs)
            poses.push_back(PoseNodes(document, model, PoseTime{c, t, static_cast<i32>(t)}).frame);
    }
    for (const wem::Limb& limb : limbs)
        for (const wem::TwistMeasure& one : wem::MeasureTwistShares(tree, limb, poses, rest, kSpreadRad))
            if (tree.nodes[one.node].rig.twistShare == 0.0f && one.measured && one.steadiness >= kSteady)
                shares[one.node] = std::clamp(one.share, 0.0f, 1.5f);
    return shares;
}

const std::vector<f32>& TwistShares(EditSession& session) {
    TwistShareCache& cache = session.State<TwistShareCache>();
    if (cache.revision != session.Revision() || cache.model != session.ModelIndex()) {
        cache.shares = TwistSharesOf(session.Document(), session.ModelIndex());
        cache.revision = session.Revision();
        cache.model = session.ModelIndex();
    }
    return cache.shares;
}

} // namespace whiteout::flakes::edit
