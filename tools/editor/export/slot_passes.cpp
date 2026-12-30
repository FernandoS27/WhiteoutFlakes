#include "slot_passes.h"

#include <string>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

void CloneSlotChannels(wem::Document& document, u32 mi, u32 from, u32 to,
                       const std::function<bool(wem::TrackTarget&)>& adapt) {
    wem::AnimChannelTable& table = document.models[mi].animChannels;
    std::map<u32, u32> made;
    u32 nextId = table.nextFreeId();
    const std::size_t count = table.channels.size();
    for (std::size_t c = 0; c < count; ++c) {
        if (!wem::IsMaterialTarget(table.channels[c].target.kind) ||
            table.channels[c].target.material.slot != from)
            continue;
        wem::AnimChannel copy = table.channels[c];
        if (!adapt(copy.target))
            continue;
        copy.target.material.slot = to;
        copy.id = nextId++;
        made.emplace(table.channels[c].id, copy.id);
        table.add(copy);
    }
    if (made.empty())
        return;
    for (wem::Clip& clip : document.clips) {
        if (clip.model != mi)
            continue;
        for (wem::SubTrackContainer& container : clip.containers) {
            const std::size_t tracks = container.subTracks.size();
            for (std::size_t t = 0; t < tracks; ++t) {
                const auto twin = made.find(container.subTracks[t].channel);
                if (twin == made.end())
                    continue;
                wem::SubTrack copy = container.subTracks[t];
                copy.channel = twin->second;
                container.subTracks.push_back(std::move(copy));
            }
        }
    }
}

u32 AddSlotLike(wem::Model& model, u32 like, const char* what) {
    const std::string stem = model.materialSlots[like] + what;
    std::string name = stem;
    for (u32 n = 2; model.slotIndex(name) != wem::kInvalidIndex; ++n)
        name = stem + " " + std::to_string(n);
    const u32 made = model.addSlot(name);
    for (wem::ProfileMaterialSet& set : model.profileSets) {
        set.resizeBindings(model.materialSlots.size());
        set.slotBindings[made] = set.slotBindings[like];
    }
    return made;
}

u32 DrawnLook(const wem::ProfileMaterialSet& set, u32 slot) {
    return slot < set.slotBindings.size() && set.defaultLook < set.slotBindings[slot].byLook.size()
               ? set.defaultLook
               : 0;
}

std::optional<u32> DrawnMaterial(const wem::ProfileMaterialSet& set, u32 slot) {
    if (slot >= set.slotBindings.size())
        return std::nullopt;
    const std::vector<u32>& byLook = set.slotBindings[slot].byLook;
    const u32 look = DrawnLook(set, slot);
    if (look >= byLook.size() || byLook[look] >= set.materials.size())
        return std::nullopt;
    return byLook[look];
}

} // namespace whiteout::flakes
