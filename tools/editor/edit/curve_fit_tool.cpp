#include "edit/curve_fit_tool.h"

#include "edit/anim_entries.h"
#include "edit/ik_rebuild.h"

#include <whiteout/models/wem/anim/curve_bake.h>
#include <whiteout/models/wem/anim/key_reduce.h>

#include <algorithm>
#include <thread>

namespace whiteout::flakes::edit {

bool CurrentRun(const CurveFitRun& run, u64 session, u32 revision, u32 serial) {
    return run.fitted != nullptr && run.session == session && run.revision == revision && run.serial == serial;
}

std::vector<u32> CurveFitClips(const CurveFitState& state, const wem::Document& document, u32 model) {
    const bool every = LiftsEveryClip(document, model);
    std::vector<u32> out;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        if (state.allClips || every || std::find(state.picked.begin(), state.picked.end(), c) != state.picked.end())
            out.push_back(c);
    }
    return out;
}

bool ShownRun(const CurveFitRun& run, u64 session, u32 revision) {
    return run.fitted != nullptr && run.session == session && run.revision == revision;
}

bool LiftsEveryClip(const wem::Document& document, u32 model) {
    return std::any_of(document.clips.begin(), document.clips.end(), [model](const wem::Clip& clip) {
        return clip.model == model && clip.readRule == wem::ReadRule::Wc3;
    });
}

std::vector<u32> NodeChannels(const wem::Document& document, u32 model, const std::vector<u32>& nodes) {
    std::vector<u32> out;
    if (model >= document.models.size())
        return out;
    for (const wem::AnimChannel& channel : document.models[model].animChannels.channels) {
        if (channel.target.kind == wem::TrackTarget::Kind::Node &&
            std::find(nodes.begin(), nodes.end(), channel.target.node) != nodes.end())
            out.push_back(channel.id);
    }
    // An id no channel has: a scope of nothing, not of everything.
    if (out.empty())
        out.push_back(document.models[model].animChannels.nextFreeId());
    return out;
}

wem::CurveFitOptions CurveFitOptionsOf(const CurveFitSettings& settings, const CurveFitState& state,
                                       const wem::Document& document, u32 model, const std::vector<u32>& nodes) {
    wem::CurveFitOptions options;
    const f32 height = model < document.models.size() ? wem::ModelHeight(document.models[model]) : 1.0f;
    options.tolerance = std::max(settings.percent, 0.001f) * 0.01f * height;
    options.vectors = settings.bezier ? wem::Interpolation::Bezier : wem::Interpolation::Hermite;
    options.refine = settings.refine;
    // Off: whatever fits, which never stores more than three values a key.
    options.worthShare = settings.onlyWherePays ? std::clamp(settings.worthPercent, 1.0f, 300.0f) * 0.01f : 3.0f;
    options.clips = CurveFitClips(state, document, model);
    // It runs behind a window that goes on drawing.
    options.threads = std::max(3u, std::thread::hardware_concurrency()) - 2;
    if (state.selectedNodes)
        options.channels = NodeChannels(document, model, nodes);
    return options;
}

AnimEdit ApplyCurveFit(wem::Document& document, u32 model, const CurveFitRun& run) {
    const AnimCapture capture = CaptureClips(document, model, run.clips);
    for (const u32 c : run.clips) {
        if (c < document.clips.size() && c < run.fitted->clips.size())
            document.clips[c].containers = run.fitted->clips[c].containers;
    }
    return DiffClips(document, model, capture);
}

AnimEdit FitRebuiltLimbs(wem::Document& document, u32 model, const IkRebuildReport& report,
                         const CurveFitSettings& settings) {
    const wem::Model& m = document.models[model];
    std::vector<u32> nodes;
    for (const IkRebuiltLimb& limb : report.limbs) {
        if (!limb.skipped.empty())
            continue;
        for (const u32 n : {limb.upper, limb.lower, limb.end})
            nodes.push_back(n);
        if (limb.stage < m.poseStages.size())
            nodes.insert(nodes.end(), m.poseStages[limb.stage].targets.begin(),
                         m.poseStages[limb.stage].targets.end());
    }
    std::erase_if(nodes, [&m](u32 n) { return n >= m.nodes.size(); });
    if (nodes.empty())
        return {};
    CurveFitState scope;
    scope.selectedNodes = true;
    auto fitted = std::make_shared<wem::Document>(document);
    const wem::CurveFitOptions options = CurveFitOptionsOf(settings, scope, *fitted, model, nodes);
    CurveFitRun run;
    run.clips = options.clips;
    run.report = wem::FitCurves(*fitted, model, options);
    if (run.report.tracksLifted == 0)
        return {};
    run.fitted = std::move(fitted);
    return ApplyCurveFit(document, model, run);
}

namespace {

u64 KeysIn(const wem::Document& document, const std::vector<u32>& clips) {
    u64 count = 0;
    for (const u32 c : clips)
        if (c < document.clips.size())
            for (const wem::SubTrackContainer& container : document.clips[c].containers)
                for (const wem::SubTrack& track : container.subTracks)
                    count += track.times.size();
    return count;
}

} // namespace

AnimEdit BakeToLinear(wem::Document& document, u32 model, const std::vector<u32>& clips,
                      const std::vector<u32>& channels, std::pair<u64, u64>* keys) {
    // Under Warcraft III a channel bakes in every clip, as it lifted.
    const std::vector<u32> scope = LiftsEveryClip(document, model) && !clips.empty()
                                       ? CurveFitClips(CurveFitState{}, document, model)
                                       : clips;
    const AnimCapture capture = CaptureClips(document, model, scope);
    const u64 before = KeysIn(document, scope);
    wem::CurveBakeOptions bake;
    bake.clips = scope;
    bake.warcraft = true;
    bake.channels = channels;
    wem::Diagnostics diagnostics;
    // An empty list is every clip to the bake.
    const std::vector<wem::ClipChannels> baked =
        scope.empty() ? std::vector<wem::ClipChannels>{} : wem::BakeCurves(document, model, bake, diagnostics);
    if (!baked.empty()) {
        // What the bake put on the grid, and nothing else, thinned as an
        // export thins it (0.1% of the height, the reducer's default).
        wem::KeyReduceOptions thin;
        thin.clipChannels = baked;
        for (const wem::ClipChannels& scoped : baked)
            thin.clips.push_back(scoped.clip);
        wem::ReduceKeys(document, model, thin);
    }
    if (keys)
        *keys = {before, KeysIn(document, scope)};
    return DiffClips(document, model, capture);
}

} // namespace whiteout::flakes::edit
