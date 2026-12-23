#include "edit/key_reduce_tool.h"

#include "edit/anim_entries.h"
#include "edit/edit_session.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

bool CurrentRun(const KeyReduceRun& run, u64 session, u32 revision, u32 serial) {
    return run.reduced != nullptr && run.session == session && run.revision == revision &&
           run.serial == serial;
}

bool ShownRun(const KeyReduceRun& run, u64 session, u32 revision) {
    return run.reduced != nullptr && run.session == session && run.revision == revision;
}

std::vector<u32> KeyReduceClips(const KeyReduceState& state, const wem::Document& document, u32 model) {
    std::vector<u32> out;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        if (state.allClips || std::find(state.picked.begin(), state.picked.end(), c) != state.picked.end())
            out.push_back(c);
    }
    return out;
}

wem::KeyReduceOptions KeyReduceOptionsOf(const KeyReduceSettings& settings, const KeyReduceState& state,
                                         const wem::Document& document, u32 model,
                                         const std::vector<u32>& nodes) {
    wem::KeyReduceOptions options;
    const f32 height = model < document.models.size() ? wem::ModelHeight(document.models[model]) : 1.0f;
    options.tolerance = std::max(settings.percent, 0.001f) * 0.01f * height;
    options.search = settings.search == 1 ? wem::KeyReduceOptions::Search::Maximum
                                          : wem::KeyReduceOptions::Search::Balanced;
    options.measure = settings.measure == 1 ? wem::KeyReduceOptions::Measure::Mesh
                                            : wem::KeyReduceOptions::Measure::Skeleton;
    options.alignPoses = settings.align;
    options.refitTangents = settings.refit;
    options.clips = KeyReduceClips(state, document, model);
    if (state.selectedNodes && model < document.models.size()) {
        for (const wem::AnimChannel& channel : document.models[model].animChannels.channels) {
            if (channel.target.kind == wem::TrackTarget::Kind::Node &&
                std::find(nodes.begin(), nodes.end(), channel.target.node) != nodes.end())
                options.channels.push_back(channel.id);
        }
        // An id no channel has: a scope of nothing, not of everything.
        if (options.channels.empty())
            options.channels.push_back(document.models[model].animChannels.nextFreeId());
    }
    return options;
}

AnimEdit ApplyKeyReduction(wem::Document& document, u32 model, const KeyReduceRun& run) {
    const AnimCapture capture = CaptureClips(document, model, run.clips);
    for (const u32 c : run.clips) {
        if (c < document.clips.size() && c < run.reduced->clips.size())
            document.clips[c].containers = run.reduced->clips[c].containers;
    }
    return DiffClips(document, model, capture);
}

u32 KeyErrorRgba(f32 share) {
    const auto mix = [](u32 a, u32 b, f32 t) {
        u32 out = 0xFF000000u;
        for (u32 shift = 0; shift < 24; shift += 8) {
            const f32 x = static_cast<f32>((a >> shift) & 0xFFu);
            const f32 y = static_cast<f32>((b >> shift) & 0xFFu);
            out |= static_cast<u32>(std::lround(x + (y - x) * t)) << shift;
        }
        return out;
    };
    constexpr u32 kGreen = 0xFF50C850u;
    constexpr u32 kAmber = 0xFF3CB4FFu;
    constexpr u32 kRed = 0xFF4646FFu;
    const f32 t = std::clamp(share, 0.0f, 1.0f);
    return t < 0.5f ? mix(kGreen, kAmber, t * 2.0f) : mix(kAmber, kRed, (t - 0.5f) * 2.0f);
}

} // namespace whiteout::flakes::edit
