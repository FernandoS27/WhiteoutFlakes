#include "io/d3/d3_wem_export.h"

#include "io/d3/d3_cosmetics.h"
#include "io/d3/d3_model_adapter.h"

#include <whiteout/models/wem/d3_converter.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/inline_models.h>

#include <algorithm>
#include <cctype>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace whiteout::flakes::io {

namespace wem = ::whiteout::models::wem;

namespace {

constexpr const char* kWornKey = "d3Worn"; ///< On the attachment, its visual slot.
constexpr u32 kIdleTag = 0x11000;

/// Which armour draws is equipment state: `ActorModel_ApplyLook` flips
/// visibility on sub-objects that were there all along. The converter reads
/// the `.app` and sees none of it, so a dressed character would export naked.
///
/// The join is the adapter's own emission order: a `D3SubObjectRef` names the
/// geoset and the index within it, the mesh and the section the import made.
void BakeDressing(const D3ModelAdapter& adapter, wem::Model& target) {
    const std::span<const u8> hidden = adapter.GeosetHidden();
    const std::span<const u32> looks = adapter.GeosetLooks();
    const std::span<const i32> dyes = adapter.GeosetDyes();
    const std::span<const D3SubObjectRef> emitted = adapter.EmittedSubObjects();
    for (usize g = 0; g < emitted.size(); ++g) {
        const usize mesh = emitted[g].geoSet;
        const usize section = emitted[g].index;
        if (mesh >= target.meshes.size() || section >= target.meshes[mesh].sections.size())
            continue;
        wem::MeshSection& out = target.meshes[mesh].sections[section];
        if (g < hidden.size()) {
            // Assigned, never or-ed in: the converter already set the flag from
            // its own default wardrobe, and the host's answer replaces it.
            const u32 flags = static_cast<u32>(out.flags);
            const u32 bit = static_cast<u32>(wem::SectionFlags::Hidden);
            out.flags = static_cast<wem::SectionFlags>(hidden[g] ? (flags | bit) : (flags & ~bit));
        }
        // The two per-piece overrides. Their defaults are "the model's look"
        // and "undyed", so an entry appears only where something overrode.
        if (g < looks.size() && looks[g] != adapter.LookIndex())
            out.native.set("lookOverride", static_cast<i64>(looks[g]));
        if (g < dyes.size() && dyes[g] != 0)
            out.native.set("dye", static_cast<i64>(dyes[g]));
    }
}

/// Of the clips and anim sets a worn model brought (from @p clips and
/// @p sets on), keep the one the viewer plays on it.
void KeepIdle(wem::Document& document, wem::Model& model, usize clips, usize sets) {
    usize kept = clips;
    if (model.animSet < document.animSets.size()) {
        const std::vector<wem::AnimTag>& tags = document.animSets[model.animSet].byTag;
        const auto idle = std::find_if(tags.begin(), tags.end(), [&](const wem::AnimTag& t) {
            return t.tagId == kIdleTag && t.clip >= clips && t.clip < document.clips.size();
        });
        if (idle != tags.end()) {
            if (idle->clip != clips)
                std::swap(document.clips[clips], document.clips[idle->clip]);
            ++kept;
        }
    }
    document.clips.erase(document.clips.begin() + static_cast<std::ptrdiff_t>(std::min(kept, document.clips.size())),
                         document.clips.end());
    document.animSets.erase(document.animSets.begin() + static_cast<std::ptrdiff_t>(sets), document.animSets.end());
    model.animSet = wem::kInvalidIndex;
}

std::string Lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string NameOf(const D3ModelAdapter::Worn& worn) {
    static constexpr const char* kSlots[] = {"helm",      "chest",    "boots",    "gloves",
                                             "main_hand", "off_hand", "shoulder", "legs",
                                             "wings",     "pennant"};
    static_assert(std::size(kSlots) == kD3WornSlots);
    std::string name = worn.visualSlot >= 0 && static_cast<usize>(worn.visualSlot) < std::size(kSlots)
                           ? kSlots[worn.visualSlot]
                           : "worn";
    if (worn.visualSlot == 6) {
        const std::string at = Lower(worn.hardpoint);
        name += at.find("left") != std::string::npos ? "_left" : at.find("right") != std::string::npos ? "_right" : "";
    }
    return name;
}

u32 HardpointNode(const wem::NodeTree& tree, std::string_view hardpoint) {
    const std::string wanted = Lower(hardpoint);
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].kind == wem::NodeKind::Attachment && Lower(tree.nodes[n].name) == wanted)
            return n;
    return wem::kInvalidNode;
}

/// The models @p items, attached under @p body, written into it, so that every
/// format and the editor have the character whole, and then removed. What its
/// effects spawn stays a model of its own.
void WriteIn(wem::Document& document, u32 body, const std::set<u32>& items, wem::Diagnostics& diagnostics) {
    const auto modelOf = [](wem::Node& node) -> u32& {
        static u32 none;
        none = wem::kInvalidIndex;
        auto* attachment = std::get_if<wem::AttachmentPayload>(&node.payload);
        return attachment != nullptr ? attachment->model : none;
    };
    std::vector<std::pair<u32, u32>> spawned; // (node, model)
    std::vector<wem::Node>& nodes = document.models[body].nodes.nodes;
    for (u32 n = 0; n < nodes.size(); ++n)
        if (u32& model = modelOf(nodes[n]); model != wem::kInvalidIndex && nodes[n].native.find(kWornKey) == nullptr)
            spawned.emplace_back(n, std::exchange(model, wem::kInvalidIndex));
    diagnostics.append(wem::InlineAttachedModels(document, body).diagnostics);
    for (const auto& [n, model] : spawned)
        modelOf(document.models[body].nodes.nodes[n]) = model;

    std::set<u32> kept;
    for (wem::Model& model : document.models)
        for (wem::Node& node : model.nodes.nodes)
            kept.insert(modelOf(node));
    std::vector<u32> place(document.models.size(), wem::kInvalidIndex);
    std::vector<wem::Model> models;
    for (u32 m = 0; m < document.models.size(); ++m)
        if (!items.contains(m) || kept.contains(m)) {
            place[m] = static_cast<u32>(models.size());
            models.push_back(std::move(document.models[m]));
        }
    document.models = std::move(models);
    for (wem::Model& model : document.models)
        for (wem::Node& node : model.nodes.nodes)
            if (u32& at = modelOf(node); at < place.size())
                at = place[at];
    // Theirs are the last clips but for the loops made of them, so no number
    // an anim set holds moves.
    std::erase_if(document.clips, [&](const wem::Clip& clip) {
        return clip.model < place.size() && place[clip.model] == wem::kInvalidIndex;
    });
    for (wem::Clip& clip : document.clips)
        if (clip.model < place.size())
            clip.model = place[clip.model];
}

} // namespace

void DressD3Document(const D3ModelAdapter& adapter, const wem::D3Converter& converter, wem::AssetSource* assets,
                     wem::Document& document, wem::Diagnostics& diagnostics) {
    // The actor's own appearance, not a child model riding a hardpoint.
    const u32 body = wem::D3Converter::FindAppearanceModel(document, adapter.AppearanceSno());
    if (body >= document.models.size())
        return;
    BakeDressing(adapter, document.models[body]);
    if (assets == nullptr)
        return;
    std::set<u32> items;
    for (const D3ModelAdapter::Worn& worn : adapter.WornModels()) {
        if (!worn.model || worn.model->SourceActor() == nullptr)
            continue;
        const usize clips = document.clips.size();
        const usize sets = document.animSets.size();
        const usize models = document.models.size();
        wem::D3ImportOptions options;
        if (const auto looks = worn.model->Looks(); worn.model->LookIndex() < looks.size())
            options.materialLook = looks[worn.model->LookIndex()];
        wem::Result<u32> item = converter.appendActor(document, *worn.model->SourceActor(), *assets, options);
        diagnostics.append(item.diagnostics);
        if (!item.ok() || *item.value >= document.models.size())
            continue;
        const u32 model = *item.value;
        if (model >= models)
            KeepIdle(document, document.models[model], clips, sets);
        BakeDressing(*worn.model, document.models[model]);

        wem::NodeTree& tree = document.models[body].nodes;
        wem::Node attach;
        attach.name = NameOf(worn);
        attach.kind = wem::NodeKind::Attachment;
        attach.resetPayloadForKind();
        attach.parent = HardpointNode(tree, worn.hardpoint);
        attach.local.scale = {worn.scale, worn.scale, worn.scale};
        attach.native.set(kWornKey, static_cast<i64>(worn.visualSlot));
        auto& payload = std::get<wem::AttachmentPayload>(attach.payload);
        payload.model = model;
        payload.asset.group = static_cast<u32>(d3n::Group::Actor);
        payload.asset.id = static_cast<u32>(worn.model->SourceActor()->dwSnoId);
        tree.add(std::move(attach));
        items.insert(model);
    }
    if (!items.empty())
        WriteIn(document, body, items, diagnostics);
}

} // namespace whiteout::flakes::io
