#pragma once

// ============================================================================
// A keyed effect value dragged as a whole track (EDIT_MODE_EFFECTS_DESIGN.md
// §5.2; PLAN §1.1 item 9): the payload's rest value, every key of the channel
// in every clip, and the channel's `initValue`, as one journal entry. Undo and
// redo are inline, as `scene_edits.h`'s are, so every target linking the
// journal need not link the effect edits.
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/document.h>

#include <vector>

namespace whiteout::flakes::edit {

/// A channel's `initValue` either side. `AnimEdit` does not journal it, and a
/// whole-track scale moves it with the keys.
struct ChannelInit {
    u32 channel = 0;
    std::vector<u8> before;
    std::vector<u8> after;
};

struct EffectValueEdit {
    NodePropsEdit props;
    AnimEdit keys;
    std::vector<ChannelInit> inits;

    bool empty() const {
        return props.empty() && keys.empty() && inits.empty();
    }
};

inline void Undo(wem::Document& document, const EffectValueEdit& edit, u32 model) {
    Undo(document, edit.keys, model);
    if (model < document.models.size())
        for (const ChannelInit& init : edit.inits)
            if (wem::AnimChannel* channel = document.models[model].animChannels.find(init.channel))
                channel->initValue = init.before;
    if (!edit.props.empty())
        Undo(document, edit.props, model);
}

inline void Redo(wem::Document& document, const EffectValueEdit& edit, u32 model) {
    if (!edit.props.empty())
        Redo(document, edit.props, model);
    if (model < document.models.size())
        for (const ChannelInit& init : edit.inits)
            if (wem::AnimChannel* channel = document.models[model].animChannels.find(init.channel))
                channel->initValue = init.after;
    Redo(document, edit.keys, model);
}

} // namespace whiteout::flakes::edit
