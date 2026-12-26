// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "export_clips.h"

#include "io/wem/wem_export.h"
#include "m3_export.h"
#if WDX_ENABLE_D4
#include "io/d4/d4_names.h"
#endif

#include <whiteout/models/cross/m2_wc3_sequences.h>
#include <whiteout/models/wem/anim/track_read.h>

#include <algorithm>
#include <optional>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
namespace cross = ::whiteout::models::cross;

namespace {

ClipKind WowKind(const wem::Clip& clip) {
    const wem::NativeBag::Entry* id = clip.native.find("animationId");
    if (id == nullptr || id->value < 0 || id->value > 0xFFFF)
        return ClipKind::Other;
    const std::optional<cross::M2Wc3Sequence> named = cross::M2Wc3SequenceFor(static_cast<u16>(id->value));
    if (!named)
        return ClipKind::Other;
    return named->name.starts_with("Cinematic") ? ClipKind::Cinematic : ClipKind::Basic;
}

} // namespace

std::vector<ClipKind> ClipKindsOf(const wem::Document& document) {
    std::vector<ClipKind> out;
    for (const wem::Clip& clip : document.clips)
        out.push_back(WowKind(clip));
    if (io::HasDiabloClips(document)) {
        const std::vector<io::DiabloClipIntent> intents = io::DiabloClipIntents(document);
        for (usize c = 0; c < out.size() && c < intents.size(); ++c)
            if (intents[c] != io::DiabloClipIntent::None)
                out[c] = ClipKind::Basic;
    } else if (document.defaultProfile == wem::ProfileId::Generic) {
        // An Overwatch hero's rest; its others have no names.
        for (usize c = 0; c < out.size(); ++c)
            if (document.clips[c].name == "Stand")
                out[c] = ClipKind::Basic;
    }
    return out;
}

std::vector<bool> StartingClips(const wem::Document& clips) {
    std::vector<bool> out(clips.clips.size(), true);
#if WDX_ENABLE_D4
    // `AnimKey_Run (bar_skills_2HM)`: another stance's has its set after it.
    const auto starts = [](const wem::Clip& clip) {
        return io::IsD4AnimKey(clip.name) && clip.name.find('(') == std::string::npos;
    };
    if (std::any_of(clips.clips.begin(), clips.clips.end(), starts))
        std::transform(clips.clips.begin(), clips.clips.end(), out.begin(), starts);
#endif
    return out;
}

bool ListsClip(const wem::Clip& clip) {
    return !wem::IsGlobalLoop(clip);
}

wem::Document ClipsOf(const wem::Document& document) {
    wem::Document out;
    out.defaultProfile = document.defaultProfile;
    // A Diablo III clip is renamed by the tag its actor plays it on.
    out.animSets = document.animSets;
    out.clips.reserve(document.clips.size());
    for (const wem::Clip& clip : document.clips) {
        wem::Clip bare;
        bare.name = clip.name;
        bare.model = clip.model;
        bare.duration = clip.duration;
        bare.looping = clip.looping;
        bare.flags = clip.flags;
        bare.native = clip.native;
        bare.readRule = clip.readRule;
        out.clips.push_back(std::move(bare));
    }
    return out;
}

std::vector<std::string> ExportedClipNames(const wem::Document& clips, const std::vector<bool>& keep,
                                           ClipNaming naming) {
    wem::Document named;
    named.defaultProfile = clips.defaultProfile;
    std::vector<usize> from;
    std::vector<u32> moved(clips.clips.size(), wem::kInvalidIndex);
    for (usize c = 0; c < clips.clips.size(); ++c) {
        if (c < keep.size() && !keep[c])
            continue;
        moved[c] = static_cast<u32>(named.clips.size());
        named.clips.push_back(clips.clips[c]);
        from.push_back(c);
    }
    // The tags follow their clips, as `PickExportClips` moves them.
    named.animSets = clips.animSets;
    for (wem::AnimSet& set : named.animSets) {
        std::erase_if(set.byTag,
                      [&](const wem::AnimTag& row) { return row.clip >= moved.size() || moved[row.clip] == wem::kInvalidIndex; });
        for (wem::AnimTag& row : set.byTag)
            row.clip = moved[row.clip];
    }
    wem::Diagnostics unread;
    switch (naming) {
    case ClipNaming::Mdx:
        cross::CrossM2Sequences(named);
        io::CrossDiabloSequenceNames(named, unread);
        break;
    case ClipNaming::M3:
        RestateClipNamesForM3(named, unread);
        break;
    case ClipNaming::Own:
        break;
    }
    std::vector<std::string> out(clips.clips.size());
    for (usize k = 0; k < from.size(); ++k)
        out[from[k]] = std::move(named.clips[k].name);
    return out;
}

std::vector<std::string> WrittenClipNames(const wem::Document& staged) {
    std::vector<std::string> out = ExportedClipNames(ClipsOf(staged), {}, ClipNaming::Mdx);
    for (usize c = 0; c < out.size(); ++c)
        if (const wem::NativeBag::Entry* given = staged.clips[c].native.find(io::kExportClipName);
            given != nullptr && !given->text.empty())
            out[c] = given->text;
    return out;
}

} // namespace whiteout::flakes
