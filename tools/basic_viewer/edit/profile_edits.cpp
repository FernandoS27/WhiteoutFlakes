#include "edit/profile_edits.h"

#include "edit/edit_scope.h"

#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/retarget.h>

#include <algorithm>
#include <unordered_set>

namespace whiteout::flakes::edit {

namespace {

bool IsMaterialChannel(const wem::AnimChannelTable& table, u32 id) {
    const wem::AnimChannel* channel = table.find(id);
    return channel && wem::IsMaterialTarget(channel->target.kind);
}

ProfileAxisState Capture(const wem::Document& document) {
    ProfileAxisState state;
    state.profiles = document.profiles;
    state.defaultProfile = document.defaultProfile;
    state.models.reserve(document.models.size());
    for (const wem::Model& model : document.models) {
        ProfileAxisState::ModelState& out = state.models.emplace_back();
        out.sets = model.profileSets;
        out.channels = model.animChannels;
        out.masks.reserve(model.meshes.size());
        for (const wem::Mesh& mesh : model.meshes) {
            std::vector<wem::ProfileMask>& masks = out.masks.emplace_back();
            for (const wem::MeshSection& section : mesh.sections)
                masks.push_back(section.profiles);
        }
    }
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model >= document.models.size())
            continue;
        const wem::AnimChannelTable& table = document.models[clip.model].animChannels;
        for (u32 k = 0; k < clip.containers.size(); ++k) {
            const std::vector<wem::SubTrack>& tracks = clip.containers[k].subTracks;
            ProfileAxisState::Tracks kept{c, k, {}};
            for (u32 t = 0; t < tracks.size(); ++t)
                if (IsMaterialChannel(table, tracks[t].channel))
                    kept.tracks.emplace_back(t, tracks[t]);
            if (!kept.tracks.empty())
                state.tracks.push_back(std::move(kept));
        }
    }
    return state;
}

/// Put @p state back. Runs only on the state the journal left next to it, so
/// every node sub-track is where the state had it: the material ones are taken
/// out by the CURRENT table, and the state's are put back at their places.
void Restore(wem::Document& document, const ProfileAxisState& state) {
    document.profiles = state.profiles;
    document.defaultProfile = state.defaultProfile;
    if (state.models.empty())
        return;
    for (wem::Clip& clip : document.clips) {
        if (clip.model >= document.models.size())
            continue;
        const wem::AnimChannelTable& table = document.models[clip.model].animChannels;
        for (wem::SubTrackContainer& container : clip.containers)
            std::erase_if(container.subTracks, [&](const wem::SubTrack& track) {
                return IsMaterialChannel(table, track.channel);
            });
    }
    for (const ProfileAxisState::Tracks& kept : state.tracks) {
        std::vector<wem::SubTrack>& tracks = document.clips[kept.clip].containers[kept.container].subTracks;
        // Ascending, so each lands where it was among the ones before it.
        for (const auto& [at, track] : kept.tracks)
            tracks.insert(tracks.begin() + static_cast<std::ptrdiff_t>(std::min<usize>(at, tracks.size())),
                          track);
    }
    for (usize m = 0; m < document.models.size() && m < state.models.size(); ++m) {
        wem::Model& model = document.models[m];
        const ProfileAxisState::ModelState& saved = state.models[m];
        model.profileSets = saved.sets;
        model.animChannels = saved.channels;
        for (usize mesh = 0; mesh < model.meshes.size() && mesh < saved.masks.size(); ++mesh) {
            std::vector<wem::MeshSection>& sections = model.meshes[mesh].sections;
            for (usize s = 0; s < sections.size() && s < saved.masks[mesh].size(); ++s)
                sections[s].profiles = saved.masks[mesh][s];
        }
    }
}

/// Take @p profile's material channels out of @p model's table and their keys
/// out of its clips: nothing is left to animate once the set is gone.
void RemoveMaterialChannels(wem::Document& document, u32 model, wem::ProfileId profile) {
    wem::AnimChannelTable& table = document.models[model].animChannels;
    std::unordered_set<u32> gone;
    for (const wem::AnimChannel& channel : table.channels)
        if (wem::IsMaterialTarget(channel.target.kind) && channel.target.material.profile == profile)
            gone.insert(channel.id);
    if (gone.empty())
        return;
    std::erase_if(table.channels, [&](const wem::AnimChannel& channel) { return gone.count(channel.id) != 0; });
    for (wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        for (wem::SubTrackContainer& container : clip.containers)
            std::erase_if(container.subTracks,
                          [&](const wem::SubTrack& track) { return gone.count(track.channel) != 0; });
    }
}

/// @p profile's set derived from @p from's in every model, and drawn by every
/// section @p from draws. False when the derive failed; the document is then
/// half-written and the caller puts it back.
bool DeriveSet(wem::Document& document, wem::ProfileId profile, wem::ProfileId from,
               wem::Diagnostics* report) {
    const wem::DeriveResult derived = wem::DeriveProfile(document, from, profile);
    if (report)
        report->append(derived.diagnostics);
    if (!derived.ok)
        return false;
    // The derive leaves every section's mask alone, so the new set would be
    // drawn by nothing: `drawnProfiles`, glTF's section filter and Validate's
    // coverage all read the mask. It draws what its source draws.
    const wem::ProfileMask source = wem::ProfileBit(from);
    for (wem::Model& model : document.models)
        for (wem::Mesh& mesh : model.meshes)
            for (wem::MeshSection& section : mesh.sections)
                if ((section.profiles & source) != 0)
                    section.profiles |= wem::ProfileBit(profile);
    return true;
}

/// @p profile's set, its section bits and its material channels gone from
/// every model, and the profile undeclared.
void RemoveSet(wem::Document& document, wem::ProfileId profile, wem::Diagnostics* report) {
    for (u32 m = 0; m < document.models.size(); ++m) {
        RemoveMaterialChannels(document, m, profile);
        if (!document.models[m].setFor(profile))
            continue;
        const wem::RemovalResult removed = wem::RemoveProfileSet(document.models[m], profile);
        if (report)
            report->append(removed.diagnostics);
    }
    std::erase(document.profiles, profile);
}

} // namespace

bool WorkspaceProfile(wem::ProfileId profile) {
    return std::find(kWorkspaceProfiles.begin(), kWorkspaceProfiles.end(), profile) !=
           kWorkspaceProfiles.end();
}

const char* ProfileRefusalKey(ProfileRefusal refusal) {
    switch (refusal) {
    case ProfileRefusal::OutOfScope:
        return "profiles.refused.scope";
    case ProfileRefusal::Carried:
        return "profiles.refused.carried";
    case ProfileRefusal::NotCarried:
        return "profiles.refused.not_carried";
    case ProfileRefusal::NoSource:
        return "profiles.refused.no_source";
    case ProfileRefusal::Active:
        return "profiles.refused.active";
    case ProfileRefusal::AlreadyActive:
        return "profiles.refused.already_active";
    case ProfileRefusal::NotEditable:
        return "profiles.refused.not_editable";
    case ProfileRefusal::None:
        break;
    }
    return "";
}

const char* ProfileNameKey(wem::ProfileId profile) {
    switch (profile) {
    case wem::ProfileId::Wc3Reforged:
        return "profiles.name.wc3_reforged";
    case wem::ProfileId::Wc3Classic:
        return "profiles.name.wc3_classic";
    default:
        return "profiles.name.generic";
    }
}

ProfileRefusal CanAddProfile(const wem::Document& document, wem::ProfileId profile,
                             wem::ProfileId from) {
    if (!WorkspaceProfile(profile))
        return ProfileRefusal::OutOfScope;
    if (document.carries(profile))
        return ProfileRefusal::Carried;
    if (from == profile || !document.carries(from))
        return ProfileRefusal::NoSource;
    return ProfileRefusal::None;
}

ProfileRefusal CanRemoveProfile(const wem::Document& document, wem::ProfileId profile,
                                wem::ProfileId active) {
    if (!WorkspaceProfile(profile))
        return ProfileRefusal::OutOfScope;
    if (!document.carries(profile))
        return ProfileRefusal::NotCarried;
    if (profile == active)
        return ProfileRefusal::Active;
    return ProfileRefusal::None;
}

ProfileRefusal CanActivateProfile(const wem::Document& document, wem::ProfileId profile,
                                  wem::ProfileId active) {
    if (!WorkspaceProfile(profile))
        return ProfileRefusal::OutOfScope;
    if (!document.carries(profile))
        return ProfileRefusal::NotCarried;
    if (profile == active)
        return ProfileRefusal::AlreadyActive;
    // §1.1's predicate itself, so the Edit button and this one cannot disagree
    // about what the editor can draw.
    if (EditRefusalFor(document, profile) != EditRefusal::None)
        return ProfileRefusal::NotEditable;
    return ProfileRefusal::None;
}

std::vector<ProfileRow> ProfileRows(const wem::Document& document, u32 model, wem::ProfileId active) {
    std::vector<ProfileRow> rows;
    const wem::Model* edited = model < document.models.size() ? &document.models[model] : nullptr;
    for (const wem::ProfileId profile : kWorkspaceProfiles) {
        ProfileRow& row = rows.emplace_back();
        row.profile = profile;
        row.carried = document.carries(profile);
        row.active = profile == active;
        row.isDefault = row.carried && document.defaultProfile == profile;
        if (!edited)
            continue;
        if (const wem::ProfileMaterialSet* set = edited->setFor(profile))
            row.materials = static_cast<u32>(set->materials.size());
        for (const wem::Mesh& mesh : edited->meshes)
            for (const wem::MeshSection& section : mesh.sections)
                row.sections += wem::HasProfile(section.profiles, profile) ? 1u : 0u;
        for (const wem::AnimChannel& channel : edited->animChannels.channels)
            row.channels += wem::IsMaterialTarget(channel.target.kind) &&
                            channel.target.material.profile == profile;
    }
    return rows;
}

ProfileEdit AddProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId from,
                       wem::ProfileId active, wem::Diagnostics* report) {
    if (CanAddProfile(document, profile, from) != ProfileRefusal::None)
        return {};
    ProfileEdit edit;
    edit.before = Capture(document);
    if (!DeriveSet(document, profile, from, report)) {
        Restore(document, edit.before);
        return {};
    }
    edit.op = ProfileOp::Add;
    edit.profile = profile;
    edit.activeBefore = edit.activeAfter = active;
    edit.after = Capture(document);
    return edit;
}

ProfileEdit RemoveProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId active,
                          wem::Diagnostics* report) {
    if (CanRemoveProfile(document, profile, active) != ProfileRefusal::None)
        return {};
    ProfileEdit edit;
    edit.before = Capture(document);
    RemoveSet(document, profile, report);
    if (document.defaultProfile == profile)
        document.defaultProfile = active;
    edit.op = ProfileOp::Remove;
    edit.profile = profile;
    edit.activeBefore = edit.activeAfter = active;
    edit.after = Capture(document);
    return edit;
}

ProfileEdit ActivateProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId active) {
    if (CanActivateProfile(document, profile, active) != ProfileRefusal::None)
        return {};
    ProfileEdit edit;
    edit.op = ProfileOp::Activate;
    edit.profile = profile;
    edit.activeBefore = active;
    edit.activeAfter = profile;
    edit.before.profiles = edit.after.profiles = document.profiles;
    edit.before.defaultProfile = document.defaultProfile;
    edit.after.defaultProfile = profile;
    document.defaultProfile = profile;
    return edit;
}

bool StageDrawnSet(wem::Document& document, wem::ProfileId active, wem::Diagnostics* report) {
    const wem::ProfileId drawn = DrawnProfile(active);
    if (drawn == active)
        return true;
    if (!document.carries(active))
        return false;
    if (document.carries(drawn))
        RemoveSet(document, drawn, nullptr);
    return DeriveSet(document, drawn, active, report);
}

void Undo(wem::Document& document, const ProfileEdit& edit, u32) {
    Restore(document, edit.before);
}

void Redo(wem::Document& document, const ProfileEdit& edit, u32) {
    Restore(document, edit.after);
}

} // namespace whiteout::flakes::edit
