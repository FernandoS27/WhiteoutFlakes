#pragma once

// ============================================================================
// The Animations workspace's reading and editing of a model's clips
// (EDIT_MODE_ANIMATIONS_DESIGN.md §1, §6, §7): which clips the timeline lists,
// what a clip holds, and where a node's transform keys are.
//
// Device-free and UI-free, as node_edits.h is: everything here takes the
// `wem::Document`, which is the truth the actor is a cached view of (§1.3).
// ============================================================================

// The families, each a header of its own; a file that needs one of them includes that one.
#include "edit/anim_channels.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_clips.h"
#include "edit/anim_curve_keys.h"
#include "edit/anim_curves.h"
#include "edit/anim_entries.h"
#include "edit/anim_events.h"
#include "edit/anim_key_ops.h"
#include "edit/anim_key_write.h"
#include "edit/anim_keys.h"
#include "edit/anim_sample.h"
