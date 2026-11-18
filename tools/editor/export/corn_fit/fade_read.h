#pragma once

// What the effect's stop does to a record's look (D§14.4).

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

/// What the effect's stop does to the records @p renderer draws (D§14.4): the
/// reading's factors as they show (the colour's sRGB-encoded, as the vertex
/// colour is; the coverage as the blend reads it, encoded where an additive
/// blend shows rgb·α, none where it never reads α), a key a step from the
/// stop, those a line through their neighbours draws within a byte's step
/// dropped.
Fade FadeOf(const corn_read::EffectModel& model, const corn_read::Layer& layer,
            const corn_read::Renderer& renderer, const std::string& field,
            const std::function<void(std::string)>& ledger);

} // namespace whiteout::flakes::corn_fit
