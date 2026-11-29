#include "edit/anim_mix.h"

#include "edit/anim_channels.h"
#include "edit/anim_clip_read.h"
#include "edit/edit_session.h"
#include "edit/timeline_state.h"

#include <whiteout/models/wem/anim/crossing.h>

namespace whiteout::flakes::edit {

u32 MixClipOf(const wem::Document& document, u32 model, const MixPlay& play) {
    if (IsModelClip(document, model, play.clip) && document.clips[play.clip].name == play.name)
        return play.clip;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model && document.clips[c].name == play.name)
            return c;
    return wem::kInvalidIndex;
}

wem::Mix TimelineMix(const wem::Document& document, u32 model, const TimelineState& timeline,
                     u32 ms, i32 globalMs) {
    wem::Mix mix;
    for (auto it = timeline.extra.rbegin(); it != timeline.extra.rend(); ++it) {
        const u32 clip = MixClipOf(document, model, *it);
        if (clip == wem::kInvalidIndex)
            continue;
        const i32 at = std::max(static_cast<i32>(ms) + it->offsetMs, 0);
        mix.plays.push_back(wem::Play{clip, static_cast<f32>(at) / 1000.0f, it->weight, it->loop});
    }
    if (IsModelClip(document, model, timeline.clip))
        mix.plays.push_back(wem::Play{timeline.clip, static_cast<f32>(ms) / 1000.0f, 1.0f, true});
    mix.worldSeconds = static_cast<f32>(globalMs >= 0 ? globalMs : static_cast<i32>(ms)) / 1000.0f;
    return mix;
}

ClipAddEdit BakeMixClip(wem::Document& document, u32 model, const TimelineState& timeline,
                        const std::string& name, wem::Diagnostics* report) {
    ClipAddEdit edit;
    if (!IsModelClip(document, model, timeline.clip) || timeline.extra.empty())
        return edit;
    const wem::Mix mix = TimelineMix(document, model, timeline, 0, 0);
    wem::Diagnostics diagnostics;
    wem::Clip made = wem::BakeMix(document, model, mix, document.clips[timeline.clip].duration,
                                  wem::RuleOf(wem::GameOf(document.defaultProfile)), name, diagnostics);
    if (report)
        report->append(diagnostics);
    edit.clip = made;
    document.clips.push_back(std::move(made));
    return edit;
}

} // namespace whiteout::flakes::edit
