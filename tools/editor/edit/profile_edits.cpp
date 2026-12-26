#include "edit/profile_edits.h"

#include "edit/edit_journal.h"
#include "edit/edit_scope.h"

#include <whiteout/models/wem/anim/crossing.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/native/m3_material.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/validate.h>

#include <algorithm>
#include <unordered_set>

namespace whiteout::flakes::edit {

namespace {

/// Two games, neither of them the neutral set every reader takes.
bool CrossesGames(wem::ProfileId from, wem::ProfileId to) {
    return from != wem::ProfileId::Generic && to != wem::ProfileId::Generic && wem::GameOf(from) != wem::GameOf(to);
}

bool IsMaterialChannel(const wem::AnimChannelTable& table, u32 id) {
    const wem::AnimChannel* channel = table.find(id);
    return channel && wem::IsMaterialTarget(channel->target.kind);
}

/// Before Generic stops being the main profile: a `.glb`'s textures stay its
/// own, since read as an `.mdx`'s their empty wrap words would clamp them.
void KeepGenericTextures(wem::Document& document) {
    const bool fromMdx = std::any_of(document.textures.begin(), document.textures.end(), [](const wem::TextureRef& ref) {
        return ref.flags != 0 || ref.replaceableId != 0;
    });
    if (document.assetProfile == wem::ProfileId::Count && document.defaultProfile == wem::ProfileId::Generic && !fromMdx)
        document.assetProfile = wem::ProfileId::Generic;
}

ProfileAxisState Capture(const wem::Document& document) {
    ProfileAxisState state;
    state.profiles = document.profiles;
    state.defaultProfile = document.defaultProfile;
    state.assetProfile = document.assetProfile;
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
        out.nodeMasks.reserve(model.nodes.size());
        for (const wem::Node& node : model.nodes.nodes)
            out.nodeMasks.push_back(node.profiles);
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
    document.assetProfile = state.assetProfile;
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
        for (usize n = 0; n < model.nodes.size() && n < saved.nodeMasks.size(); ++n)
            model.nodes.nodes[n].profiles = saved.nodeMasks[n];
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
    // The derive copies the source's bits (`wem::CopyProfileMasks`); a section
    // drawn by the source is drawn by the new set whatever else its bit said,
    // as before the derive did.
    const wem::ProfileMask source = wem::ProfileBit(from);
    for (wem::Model& model : document.models)
        for (wem::Mesh& mesh : model.meshes)
            for (wem::MeshSection& section : mesh.sections)
                if ((section.profiles & source) != 0)
                    section.profiles |= wem::ProfileBit(profile);
    // Across games a node of the source game's own kinds stays out of the new
    // set: each game's emitters apart, and the export crosses the other's.
    if (CrossesGames(from, profile))
        for (wem::Model& model : document.models)
            for (wem::Node& node : model.nodes.nodes)
                if (!wem::CarriesNodeKind(profile, node.kind))
                    node.profiles &= ~wem::ProfileBit(profile);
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

/// What a conversion leaves that the new game's layering rules refuse: legal
/// under StarCraft II, an error under Warcraft III, and not re-authored (§3.7).
void ReportLayering(const wem::Document& document, wem::Diagnostics* report) {
    if (!report)
        return;
    const wem::Diagnostics found = wem::Validate(document, wem::ValidateLevel::Profile);
    for (const wem::Diagnostic& entry : found.all())
        if (entry.code == wem::DiagCode::TrackSetBelowDefault || entry.code == wem::DiagCode::GlobalAndClipChannel)
            report->add(entry.severity, entry.code, entry.message, entry.where, entry.profile);
}

/// What renaming @p from's set to @p to leaves out of the other game's file.
void ReportCrossing(const wem::Document& document, wem::ProfileId from, wem::ProfileId to,
                    wem::Diagnostics* report) {
    if (!report)
        return;
    for (const wem::Model& model : document.models) {
        const wem::ProfileMaterialSet* set = model.setFor(from);
        if (!set)
            continue;
        for (const wem::Material& material : set->materials) {
            const auto* m3 = std::get_if<wem::native::M3Material>(&material.Native());
            if (!m3)
                continue;
            const auto* standard = std::get_if<wem::native::M3Standard>(&m3->body);
            if (to == wem::ProfileId::Heroes && standard &&
                (standard->hdrEnvironmentConstant != 0.0f || standard->hdrEnvironmentDiffuse != 0.0f ||
                 standard->hdrEnvironmentSpecular != 0.0f))
                report->warn(wem::DiagCode::LossyKindConversion,
                             "'" + material.name + "': Heroes writes no HDR environment terms");
            if (to == wem::ProfileId::Sc2 && m3->authoredDataDriven)
                report->info(wem::DiagCode::LossyKindConversion,
                             "'" + material.name + "' is a MADD: a StarCraft II export converts it or names it");
        }
    }
}

/// Every clip whose rule is not @p to's converted to it, from what it showed
/// stored as @p from's format.
void ConvertToGame(wem::Document& document, wem::Game from, wem::Game to, wem::Diagnostics* report) {
    const wem::ReadRule rule = wem::RuleOf(to);
    std::vector<u32> clips;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].readRule != rule)
            clips.push_back(c);
    wem::Diagnostics diagnostics;
    wem::ConvertClips(document, clips, rule, from, to, diagnostics);
    if (report)
        report->append(diagnostics);
}

/// @p profile made the main profile of a document whose main profile is of
/// another game: the rig restated where the new game edits pivots, the clips
/// converted, every length restated in its units, and the textures left naming
/// the storage they were read from. The factor and the rig go in @p edit.
/// False when the rig would not restate, the document then half-written.
bool MoveToGame(wem::Document& document, wem::ProfileId profile, ProfileEdit& edit, wem::Diagnostics* report) {
    const wem::ProfileId from = document.defaultProfile;
    // First, as an export stages it: the retarget samples the clips under the
    // rule they were keyed for.
    if (MoveRestatesRig(document, profile)) {
        const wem::SkeletonRetargetResult rig = wem::RetargetSkeleton(document, DrawnProfile(profile));
        if (report)
            report->append(rig.diagnostics);
        if (!rig.ok)
            return false;
        // A model with no nodes has nothing to restate but still names a rig.
        for (wem::Model& model : document.models)
            model.nodes.rig = wem::RigConvention::PivotRelative;
        edit.restatesRig = true;
        edit.renumbersNodes = rig.nodesInserted > 0;
    }
    ConvertToGame(document, wem::GameOf(from), wem::GameOf(profile), report);
    const f32 factor = wem::RescaleFactorBetween(from, profile);
    if (factor != 1.0f) {
        // A move speed in the units the new game states one in, as an export's.
        const wem::RescaleResult rescaled =
            wem::RescaleDocument(document, factor, factor * wem::MoveSpeedUnitsBetween(from, profile));
        if (report)
            report->append(rescaled.diagnostics);
    }
    if (document.assetProfile == wem::ProfileId::Count)
        document.assetProfile = from;
    document.defaultProfile = profile;
    ReportLayering(document, report);
    edit.rescale = factor;
    return true;
}

} // namespace

bool MoveRestatesRig(const wem::Document& document, wem::ProfileId profile) {
    if (wem::GameOf(document.defaultProfile) == wem::GameOf(profile) ||
        EditedRig(profile) != wem::RigConvention::PivotRelative)
        return false;
    return std::any_of(document.models.begin(), document.models.end(), [](const wem::Model& model) {
        return model.nodes.rig != wem::RigConvention::PivotRelative;
    });
}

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
    case ProfileRefusal::NoTwin:
        return "profiles.refused.no_twin";
    case ProfileRefusal::None:
        break;
    }
    return "";
}

const char* ProfileNameKey(wem::ProfileId profile) {
    switch (profile) {
    case wem::ProfileId::Wc3Reforged:
        return "profiles.name.wc3_reforged";
    case wem::ProfileId::Wc3Definitive:
        return "profiles.name.wc3_definitive";
    case wem::ProfileId::Wc3Classic:
        return "profiles.name.wc3_classic";
    case wem::ProfileId::Sc2:
        return "profiles.name.sc2";
    case wem::ProfileId::Heroes:
        return "profiles.name.heroes";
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
    // about what the editor can draw. A rig the move restates is drawn as the
    // pivots it becomes.
    const EditRefusal refusal = EditRefusalFor(document, profile);
    if (refusal != EditRefusal::None && !(refusal == EditRefusal::Retargeted && MoveRestatesRig(document, profile)))
        return ProfileRefusal::NotEditable;
    return ProfileRefusal::None;
}

wem::ProfileId ConvertSource(const wem::Document& document, wem::ProfileId profile) {
    using enum wem::ProfileId;
    const wem::ProfileId twin = profile == Wc3Definitive ? Wc3Reforged
                                : profile == Wc3Reforged ? Wc3Definitive
                                : profile == Heroes      ? Sc2
                                : profile == Sc2         ? Heroes
                                                         : Count;
    return twin != wem::ProfileId::Count && document.carries(twin) ? twin : wem::ProfileId::Count;
}

ProfileRefusal CanConvertProfile(const wem::Document& document, wem::ProfileId profile) {
    if (!WorkspaceProfile(profile))
        return ProfileRefusal::OutOfScope;
    if (document.carries(profile))
        return ProfileRefusal::Carried;
    if (ConvertSource(document, profile) == wem::ProfileId::Count)
        return ProfileRefusal::NoTwin;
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

bool CrossesPbr(const wem::Document& document, wem::ProfileId profile, wem::ProfileId from) {
    if (from != wem::ProfileId::Generic || !(wem::IsWc3(profile) || wem::IsStarCraft(profile)))
        return false;
    for (const wem::Model& model : document.models)
        if (const wem::ProfileMaterialSet* set = model.setFor(from))
            for (const wem::Material& material : set->materials)
                if (material.Common().pbr() != nullptr)
                    return true;
    return false;
}

ProfileEdit AddProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId from,
                       wem::ProfileId active, wem::Diagnostics* report, const MaterialCrossing* crossing,
                       const CrossingChoices& choices) {
    if (CanAddProfile(document, profile, from) != ProfileRefusal::None)
        return {};
    ProfileEdit edit;
    const bool games = CrossesGames(from, profile);
    const bool crosses = games || CrossesPbr(document, profile, from);
    if (crosses)
        edit.imageBefore = std::make_shared<const wem::Document>(document);
    edit.before = Capture(document);
    if (!DeriveSet(document, profile, from, report)) {
        Restore(document, edit.before);
        return {};
    }
    if (crosses) {
        wem::Diagnostics crossed;
        const bool made = crossing && *crossing && (*crossing)(document, profile, from, choices, crossed);
        if (!made && games && wem::IsStarCraft(profile))
            for (u32 m = 0; m < document.models.size(); ++m)
                wem::M3Converter{}.adoptNativeBlocks(document, m, profile, crossed);
        if (report)
            report->append(crossed);
    }
    edit.op = ProfileOp::Add;
    edit.profile = profile;
    edit.activeBefore = edit.activeAfter = active;
    edit.after = Capture(document);
    if (crosses)
        edit.imageAfter = std::make_shared<const wem::Document>(document);
    return edit;
}

ProfileEdit RemoveProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId active,
                          wem::Diagnostics* report) {
    if (CanRemoveProfile(document, profile, active) != ProfileRefusal::None)
        return {};
    ProfileEdit edit;
    edit.before = Capture(document);
    if (document.defaultProfile == profile && wem::GameOf(active) != wem::GameOf(profile)) {
        edit.converts = true;
        edit.imageBefore = std::make_shared<const wem::Document>(document);
        if (!MoveToGame(document, active, edit, report)) {
            document = *edit.imageBefore;
            return {};
        }
    }
    RemoveSet(document, profile, report);
    if (document.defaultProfile == profile) {
        KeepGenericTextures(document);
        document.defaultProfile = active;
    }
    if (edit.converts)
        edit.imageAfter = std::make_shared<const wem::Document>(document);
    edit.op = ProfileOp::Remove;
    edit.profile = profile;
    edit.activeBefore = edit.activeAfter = active;
    edit.after = Capture(document);
    return edit;
}

ProfileEdit ActivateProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId active,
                            wem::Diagnostics* report) {
    if (CanActivateProfile(document, profile, active) != ProfileRefusal::None)
        return {};
    return MakeMainProfile(document, profile, active, report);
}

ProfileEdit ConvertProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId active,
                           wem::Diagnostics* report) {
    if (CanConvertProfile(document, profile) != ProfileRefusal::None)
        return {};
    const wem::ProfileId from = ConvertSource(document, profile);
    ReportCrossing(document, from, profile, report);
    ProfileEdit edit;
    edit.before = Capture(document);
    if (!wem::RenameProfile(document, from, profile))
        return {};
    edit.op = ProfileOp::Convert;
    edit.profile = profile;
    edit.activeBefore = active;
    edit.activeAfter = active == from ? profile : active;
    edit.after = Capture(document);
    return edit;
}

ProfileEdit MakeMainProfile(wem::Document& document, wem::ProfileId profile, wem::ProfileId active,
                            wem::Diagnostics* report) {
    ProfileEdit edit;
    edit.op = ProfileOp::Activate;
    edit.profile = profile;
    edit.activeBefore = active;
    edit.activeAfter = profile;
    const wem::Game from = wem::GameOf(document.defaultProfile);
    const wem::Game to = wem::GameOf(profile);
    if (from == to) {
        // Within a game nothing converts, and the move writes no model.
        edit.before.profiles = edit.after.profiles = document.profiles;
        edit.before.defaultProfile = document.defaultProfile;
        edit.before.assetProfile = document.assetProfile;
        KeepGenericTextures(document);
        edit.after.defaultProfile = profile;
        edit.after.assetProfile = document.assetProfile;
        document.defaultProfile = profile;
        return edit;
    }
    edit.converts = true;
    edit.imageBefore = std::make_shared<const wem::Document>(document);
    if (!MoveToGame(document, profile, edit, report)) {
        document = *edit.imageBefore;
        return {};
    }
    edit.imageAfter = std::make_shared<const wem::Document>(document);
    return edit;
}

bool StageDrawnSet(wem::Document& document, wem::ProfileId active, wem::Diagnostics* report) {
    const wem::ProfileId drawn = DrawnProfile(active);
    if (drawn == active)
        return true;
    if (!document.carries(active))
        return false;
    // The view reads the drawn profile's masks (`EditSession::Presence`), and
    // the derive would overwrite them with the active one's: a document that
    // carries both keeps its own.
    const bool carried = document.carries(drawn);
    ProfileAxisState kept;
    if (carried) {
        kept = Capture(document);
        RemoveSet(document, drawn, nullptr);
    }
    if (!DeriveSet(document, drawn, active, report))
        return false;
    if (carried) {
        for (usize m = 0; m < document.models.size() && m < kept.models.size(); ++m) {
            wem::Model& model = document.models[m];
            for (usize n = 0; n < model.nodes.size() && n < kept.models[m].nodeMasks.size(); ++n)
                model.nodes.nodes[n].profiles = kept.models[m].nodeMasks[n];
            for (usize mesh = 0; mesh < model.meshes.size() && mesh < kept.models[m].masks.size(); ++mesh)
                for (usize s = 0; s < model.meshes[mesh].sections.size() && s < kept.models[m].masks[mesh].size(); ++s)
                    model.meshes[mesh].sections[s].profiles = kept.models[m].masks[mesh][s];
        }
    }
    return true;
}

void Undo(wem::Document& document, const ProfileEdit& edit, u32) {
    if (edit.imageBefore)
        document = *edit.imageBefore;
    else
        Restore(document, edit.before);
}

void Redo(wem::Document& document, const ProfileEdit& edit, u32) {
    if (edit.imageAfter)
        document = *edit.imageAfter;
    else
        Restore(document, edit.after);
}

usize CursorBeforeMove(const EditSession& session, wem::ProfileId profile) {
    const EditJournal& journal = session.Journal();
    for (usize at = journal.Cursor(); at > 0; --at) {
        const JournalEntry* entry = journal.At(at - 1);
        if (entry && std::holds_alternative<SelectionStep>(*entry))
            continue;
        const auto* step = entry ? std::get_if<EditStep>(entry) : nullptr;
        const auto* move = step ? std::get_if<ProfileEdit>(&step->kind) : nullptr;
        return move && move->op == ProfileOp::Activate && move->converts && move->activeBefore == profile
                   ? at - 1
                   : kNoMove;
    }
    return kNoMove;
}

} // namespace whiteout::flakes::edit
