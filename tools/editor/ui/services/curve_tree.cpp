#include "ui/services/curve_tree.h"

#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/node_shapes.h"
#include "edit/timeline_state.h"
#include "edit/tvanim.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/node_filter_bar.h"
#include "ui/services/curve_editor.h"
#include "ui/services/curve_window.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;

constexpr edit::Controller kControllers[] = {edit::Controller::None,    edit::Controller::Step,
                                             edit::Controller::Linear,  edit::Controller::Hermite,
                                             edit::Controller::Tcb,     edit::Controller::Bezier};

/// A target spelled as a key the selection can hold across frames.
std::string TargetKey(const wem::TrackTarget& target) {
    char key[160];
    std::snprintf(key, sizeof(key), "t:%u:%u:%u:%u:%u:%u:%u:%u", static_cast<u32>(target.kind), target.node,
                  target.mesh, static_cast<u32>(target.material.profile), target.material.slot,
                  target.material.look, target.sub, static_cast<u32>(target.channel));
    return key;
}

std::string Lower(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

char LowerChar(char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

/// Whether @p text holds @p needle, which is already lowered, ignoring case and
/// allocating nothing: the filter asks this of every row every frame.
bool Holds(const std::string& text, const std::string& needle) {
    if (needle.empty())
        return true;
    if (needle.size() > text.size())
        return false;
    for (usize at = 0; at + needle.size() <= text.size(); ++at) {
        usize i = 0;
        while (i < needle.size() && LowerChar(text[at + i]) == needle[i])
            ++i;
        if (i == needle.size())
            return true;
    }
    return false;
}

/// A group heading — Nodes, Materials, Geosets, Other — which is a heading and
/// nothing else: it is never selected and stands for nothing (§9.3).
bool IsGroup(const std::string& key) {
    return key.rfind("g:", 0) == 0;
}

/// An owner's row: a node, a material slot or a mesh. Its row stands for its own
/// tracks, not for another owner's under it (§9.3).
bool IsOwner(const std::string& key) {
    return key.rfind("n:", 0) == 0 || key.rfind("m:", 0) == 0 || key.rfind("s:", 0) == 0;
}

/// A layer heading: its slot where the material's form names one (a
/// StarCraft II layer's Diffuse, Normal map), else its place in the stack.
std::string LayerLabel(const wem::Material* material, u32 ordinal) {
    if (const char* key = material ? edit::M3LayerKey(*material, ordinal) : nullptr)
        return T(key);
    char text[64];
    std::snprintf(text, sizeof(text), T(ordinal == 0 ? "track.layer_base" : "track.layer"), static_cast<int>(ordinal));
    return text;
}

/// The kind of track the Tracks filter files @p row under (§9.5): a node's
/// transform and visibility, events, and everything else together.
u8 TrackKindOf(const edit::TrackRow& row) {
    if (edit::IsEventsTarget(row.target))
        return CurveTree::kEvents;
    if (row.target.kind == wem::TrackTarget::Kind::Node) {
        switch (row.target.channel) {
        case wem::Channel::Translation:
            return CurveTree::kPosition;
        case wem::Channel::Rotation:
            return CurveTree::kRotation;
        case wem::Channel::Scale:
            return CurveTree::kScale;
        case wem::Channel::Visibility:
            return CurveTree::kVisibility;
        default:
            break;
        }
    }
    return CurveTree::kOtherTracks;
}

/// The room a row's key diamond takes before its count.
f32 KeyMarkWidth() {
    return std::floor(ImGui::GetTextLineHeight() * 0.56f) + 4.0f;
}

/// @p text from @p at, cut short with an ellipsis where it would pass @p right.
/// True when it was cut.
bool DrawCut(ImDrawList* dl, ImVec2 at, f32 right, ImU32 col, const std::string& text) {
    static constexpr const char* kEllipsis = "\xE2\x80\xA6";
    const char* begin = text.c_str();
    const char* end = begin + text.size();
    const f32 room = right - at.x;
    if (ImGui::CalcTextSize(begin, end).x <= room) {
        dl->AddText(at, col, begin, end);
        return false;
    }
    const f32 dots = ImGui::CalcTextSize(kEllipsis).x;
    if (room < dots)
        return true;
    const char* stop = begin;
    const f32 kept =
        ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), room - dots, 0.0f, begin, end, &stop).x;
    dl->AddText(at, col, begin, stop);
    dl->AddText(ImVec2(at.x + kept, at.y), col, kEllipsis);
    return true;
}

} // namespace

void CurveTree::GatherFacts(const edit::EditSession& session) {
    // What the rows show and the filters read, in one pass over the clips
    // rather than one per row: which channels any clip keys, each one's
    // controller, and its key count in the timeline's animation.
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 timelineClip = session.Timeline().clip;
    controllers_.clear();
    keyCounts_.clear();
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model)
            continue;
        for (const wem::SubTrackContainer& container : clip.containers) {
            for (const wem::SubTrack& track : container.subTracks) {
                if (track.times.empty())
                    continue;
                const edit::Controller mine = edit::ControllerOfTrack(track);
                const auto [it, fresh] = controllers_.emplace(track.channel, mine);
                if (!fresh && it->second != mine)
                    it->second = edit::Controller::Mixed;
            }
        }
    }
    if (edit::IsModelClip(document, model, timelineClip)) {
        // Under StarCraft II a row shows the timeline animation's own.
        const bool own = edit::ControllerPerAnimation(document);
        for (auto& [channel, controller] : controllers_) {
            keyCounts_[channel] = static_cast<u32>(edit::KeyTimes(document, timelineClip, channel).size());
            if (const wem::AnimChannel* entry = own ? document.models[model].animChannels.find(channel) : nullptr)
                controller = edit::ShownController(document, model, *entry, timelineClip);
        }
    }
    eventCounts_.clear();
    eventsAnywhere_.clear();
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        for (const wem::ClipEvent& event : document.clips[c].events)
            eventsAnywhere_[event.node] = true;
    }
    if (edit::IsModelClip(document, model, timelineClip))
        for (const auto& [node, fires] : eventsAnywhere_)
            eventCounts_[node] = static_cast<u32>(edit::EventTimes(document, timelineClip, node).size());
    mostKeys_ = 0;
    for (const std::map<u32, u32>* counts : {&keyCounts_, &eventCounts_})
        for (const auto& [id, count] : *counts)
            mostKeys_ = std::max(mostKeys_, count);
}

u32 CurveTree::Add(i32 parent, std::string key, std::string label) {
    Item item;
    item.key = std::move(key);
    item.label = std::move(label);
    item.parent = parent;
    items_.push_back(std::move(item));
    const u32 index = static_cast<u32>(items_.size() - 1);
    if (parent >= 0)
        items_[static_cast<usize>(parent)].children.push_back(index);
    else
        roots_.push_back(index);
    return index;
}

void CurveTree::AddTrack(i32 parent, const edit::TrackRow& row) {
    const u32 index = Add(parent, TargetKey(row.target), track_ui::TrackName(row));
    items_[index].track = true;
    items_[index].row = row;
}

void CurveTree::Collect(const edit::EditSession& session) {
    items_.clear();
    roots_.clear();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size())
        return;
    const wem::Model& source = document.models[model];

    // Nodes, nested as Select from List nests them, or flat; or, following
    // the view's selection, the selected ones, flat (§9.2). Each wears its
    // kind's icon in its ink, as Select from List draws it.
    const i32 nodes = static_cast<i32>(Add(-1, "g:nodes", T("curves.group.nodes")));
    familyCounts_.fill(0);
    const auto addNode = [&](auto& self, i32 parent, u32 node, bool nested) -> void {
        // Not in the drawn profile's file, and nothing under it is either.
        const wem::NodePresence presence = session.PresenceOf(node);
        if (presence == wem::NodePresence::Absent)
            return;
        const wem::Node& n = source.nodes.nodes[node];
        const u32 item = Add(parent, "n:" + std::to_string(node), std::string(edit::RowName(n)));
        Item& row = items_[item];
        row.node = node;
        row.kind = edit::ShownKind(n, presence == wem::NodePresence::Placement);
        row.ink = edit::NodeStateColorRgba(n, edit::NodeEmphasis::Near, false, false, false,
                                           presence == wem::NodePresence::Placement);
        ++familyCounts_[static_cast<usize>(edit::FamilyOf(row.kind))];
        for (const edit::TrackRow& track : edit::NodeTracks(document, model, node))
            AddTrack(static_cast<i32>(item), track);
        if (const std::optional<edit::TrackRow> events = edit::EventTrack(document, model, node))
            AddTrack(static_cast<i32>(item), *events);
        // Its IK group: other nodes' tracks that move it (EDIT_MODE_LIMB_IK_DESIGN.md §3.2).
        if (const std::vector<edit::TrackRow> ik = edit::IkTracks(document, model, node); !ik.empty()) {
            const i32 group = static_cast<i32>(Add(static_cast<i32>(item), "i:" + std::to_string(node), T("ik.title")));
            for (const edit::TrackRow& track : ik)
                AddTrack(group, track);
        }
        if (nested)
            for (const u32 child : source.nodes.children(node))
                self(self, static_cast<i32>(item), child, true);
    };
    const std::vector<u32>& picked = session.Selection().Nodes();
    if (follow_ && !picked.empty()) {
        for (const u32 node : picked)
            if (node < source.nodes.size())
                addNode(addNode, nodes, node, false);
    } else if (flat_) {
        for (u32 node = 0; node < source.nodes.size(); ++node)
            addNode(addNode, nodes, node, false);
    } else {
        for (const u32 root : source.nodes.roots())
            addNode(addNode, nodes, root, true);
    }

    // Materials: the drawn profile's set, slot by slot, layer by layer, the
    // features under their layer (§9.1).
    const i32 materials = static_cast<i32>(Add(-1, "g:materials", T("curves.group.materials")));
    for (u32 slot = 0; slot < source.materialSlots.size(); ++slot) {
        const std::vector<edit::TrackRow> rows = edit::MaterialTracks(document, model, session.Profile(), slot);
        if (rows.empty())
            continue;
        const i32 slotItem = static_cast<i32>(
            Add(materials, "m:" + std::to_string(slot), std::to_string(slot) + "  " + source.materialSlots[slot]));
        const wem::Material* material = wem::Resolve(source, slot, session.Profile());
        i32 layerItem = -1;
        u32 layer = ~0u;
        std::string section;
        i32 sectionItem = -1;
        for (const edit::TrackRow& row : rows) {
            // The whole material's and a composite's section's own tracks name
            // no layer, and sit under the material itself.
            if (row.target.kind == wem::TrackTarget::Kind::MaterialLayer && !wem::NamesOrdinal(row.target)) {
                AddTrack(slotItem, row);
                continue;
            }
            if (row.target.kind == wem::TrackTarget::Kind::MaterialLayer && row.target.sub != layer) {
                layer = row.target.sub;
                layerItem = static_cast<i32>(Add(slotItem, "l:" + std::to_string(slot) + ":" + std::to_string(layer),
                                                 LayerLabel(material, layer)));
                items_[static_cast<usize>(layerItem)].slot = slot;
                items_[static_cast<usize>(layerItem)].layer = layer;
                section.clear();
            }
            const i32 parent = layerItem >= 0 ? layerItem : slotItem;
            if (row.target.kind == wem::TrackTarget::Kind::MaterialFeature) {
                if (section != row.sectionKey) {
                    section = row.sectionKey;
                    sectionItem = static_cast<i32>(Add(parent,
                                                       "f:" + std::to_string(slot) + ":" + std::to_string(layer) +
                                                           ":" + section,
                                                       T(row.sectionKey)));
                }
                AddTrack(sectionItem, row);
            } else {
                AddTrack(parent, row);
            }
        }
    }

    // Geosets, as meshes (C7), named by their first section.
    const i32 geosets = static_cast<i32>(Add(-1, "g:geosets", T("curves.group.geosets")));
    for (u32 mesh = 0; mesh < source.meshes.size(); ++mesh) {
        const std::vector<edit::TrackRow> rows = edit::GeosetTracks(document, model, mesh);
        if (rows.empty())
            continue;
        const std::string name = track_ui::OwnerName(session, rows.front().target);
        const i32 item = static_cast<i32>(Add(geosets, "s:" + std::to_string(mesh), std::to_string(mesh) + "  " + name));
        for (const edit::TrackRow& row : rows)
            AddTrack(item, row);
    }

    // Physics: each rig, body and cloth's switches, present only when the model
    // has any (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §5.3).
    const wem::PhysicsSet& physics = source.physics;
    if (!physics.bodies.empty() || !physics.rigs.empty() || !physics.cloths.empty()) {
        const i32 group = static_cast<i32>(Add(-1, "g:physics", T("ribbon.mode.physics")));
        const auto record = [&](u32 id) {
            const std::vector<edit::TrackRow> rows = edit::PhysicsTracks(document, model, id);
            if (rows.empty())
                return;
            const i32 item = static_cast<i32>(
                Add(group, "p:" + std::to_string(id), track_ui::OwnerName(session, rows.front().target)));
            for (const edit::TrackRow& row : rows)
                AddTrack(item, row);
        };
        for (const wem::PhysicsRig& rig : physics.rigs)
            record(rig.id);
        for (const wem::PhysicsBody& body : physics.bodies)
            record(body.id);
        for (const wem::Cloth& cloth : physics.cloths)
            record(cloth.id);
    }

    // Other: what no row claims, present only when there is some (§9.1).
    const std::vector<u32> unlisted = edit::UnlistedChannels(document, model);
    if (!unlisted.empty()) {
        const i32 other = static_cast<i32>(Add(-1, "g:other", T("curves.group.other")));
        for (const u32 id : unlisted)
            if (const wem::AnimChannel* channel = source.animChannels.find(id)) {
                AddTrack(other, edit::RowOfChannel(document, model, *channel));
                // Told apart by its channel: two `.m3` streams kept whole can
                // name the same target (`Kind::Native`), and a row's key is its id.
                items_.back().key += "#" + std::to_string(id);
            }
    }
}

bool CurveTree::Filter(u32 index, bool matchedAbove, bool taken) {
    Item& item = items_[index];
    // The label as written, as typed: a shaped one is in glyphs of its own.
    const bool named = needle_.empty() || Holds(i18n::Unshape(item.label), needle_);
    const bool matches = matchedAbove || named;
    item.found = named && !needle_.empty();
    if (item.track) {
        const bool events = edit::IsEventsTarget(item.row.target);
        // An Events row stays whether it fires yet or not: its lane is where
        // its first event is added.
        const bool animated =
            events || (item.row.channel != edit::kNoChannel && controllers_.count(item.row.channel) != 0);
        const std::map<u32, u32>& counts = events ? eventCounts_ : keyCounts_;
        const auto counted = counts.find(events ? item.row.target.node : item.row.channel);
        const bool keyedHere = counted != counts.end() && counted->second > 0;
        item.hidden = !taken || !matches || (animatedOnly_ && !animated) || (keyedHere_ && !keyedHere) ||
                      (tracks_ & TrackKindOf(item.row)) == 0;
        return !item.hidden;
    }
    // A match on an owner keeps its rows; a heading with nothing left goes. A
    // node of a family left out lists none of its own, and stays, dimmed, over
    // a node under it that is listed.
    const bool owner = !IsGroup(item.key);
    const bool node = item.node != ~0u;
    const bool takes = node ? (families_ & edit::NodeFamilyBit(edit::FamilyOf(item.kind))) != 0 : taken;
    bool any = false;
    bool own = false;
    for (const u32 child : item.children) {
        const bool listed = Filter(child, owner && matches, items_[child].node != ~0u || takes);
        any = any || listed;
        own = own || (listed && items_[child].track);
    }
    item.hidden = !any;
    item.context = node && !own;
    return any;
}

bool CurveTree::Under(u32 index, i32 root) const {
    for (i32 at = static_cast<i32>(index); root >= 0 && at >= 0; at = items_[static_cast<usize>(at)].parent)
        if (at == root)
            return true;
    return root < 0;
}

bool CurveTree::Selected(u32 index) const {
    // A row stands for the tracks under it, and an owner's for its own alone
    // (§9.3): a node does not stand for its children's, and a group — Nodes,
    // Materials — is a heading that stands for nothing, so opening it does not
    // put every node in the graph.
    for (i32 at = static_cast<i32>(index); at >= 0; at = items_[static_cast<usize>(at)].parent) {
        const Item& item = items_[static_cast<usize>(at)];
        if (IsGroup(item.key))
            return false;
        if (std::find(selected_.begin(), selected_.end(), item.key) != selected_.end())
            return true;
        if (IsOwner(item.key))
            return false;
    }
    return false;
}

void CurveTree::Click(u32 index) {
    const ImGuiIO& io = ImGui::GetIO();
    const std::string& key = items_[index].key;
    if (io.KeyCtrl) {
        const auto it = std::find(selected_.begin(), selected_.end(), key);
        if (it != selected_.end())
            selected_.erase(it);
        else
            selected_.push_back(key);
        anchor_ = key;
        return;
    }
    if (io.KeyShift && !anchor_.empty()) {
        // Every visible line between the anchor and this one.
        const auto at = [&](const std::string& k) {
            for (usize i = 0; i < order_.size(); ++i)
                if (items_[order_[i]].key == k)
                    return static_cast<i64>(i);
            return i64{-1};
        };
        const i64 a = at(anchor_);
        const i64 b = at(key);
        if (a >= 0 && b >= 0) {
            selected_.clear();
            for (i64 i = std::min(a, b); i <= std::max(a, b); ++i) {
                const std::string& row = items_[order_[static_cast<usize>(i)]].key;
                if (!IsGroup(row))
                    selected_.push_back(row);
            }
            return;
        }
    }
    selected_ = {key};
    anchor_ = key;
}

void CurveTree::Select(std::span<const edit::TrackRow> rows) {
    pendingSelect_.clear();
    for (const edit::TrackRow& row : rows)
        pendingSelect_.push_back(TargetKey(row.target));
}

void CurveTree::FollowNodes(const edit::EditSession& session) {
    if (!follow_)
        return;
    const std::vector<u32>& picked = session.Selection().Nodes();
    if (watchedValid_ && picked == watched_)
        return;
    watched_ = picked;
    watchedValid_ = true;
    // The node rows follow the view; Materials and Geosets are left alone.
    std::erase_if(selected_,
                  [](const std::string& key) {
                      return key.rfind("n:", 0) == 0 || key.rfind("i:", 0) == 0 || key.rfind("t:0:", 0) == 0;
                  });
    for (const u32 node : picked)
        selected_.push_back("n:" + std::to_string(node));
}

void CurveTree::Build(edit::EditSession& session, CurveEditor& editor, CurveWindow& window, ImVec2 size) {
    if (session_ != &session || session.Numbering() != numbering_ ||
        session.MaterialNumbering() != materialNumbering_ || session.MeshNumbering() != meshNumbering_) {
        // Another document, or its nodes, materials or meshes renumbered:
        // indices in the selection mean something else now.
        session_ = &session;
        numbering_ = session.Numbering();
        materialNumbering_ = session.MaterialNumbering();
        meshNumbering_ = session.MeshNumbering();
        items_.clear();
        selected_.clear();
        anchor_.clear();
        watchedValid_ = false;
    }
    FollowNodes(session);
    // The rows change with the document, the view's selection (followed), the
    // drawn profile and the timeline's animation; not every frame.
    const std::vector<u32>& nodes = session.Selection().Nodes();
    const u32 language = i18n::Localizer::instance().generation();
    const bool stale = builtGeneration_ != session.Generation() || builtFollow_ != follow_ ||
                       builtFlat_ != flat_ || builtLanguage_ != language || builtProfile_ != session.Profile() ||
                       builtClip_ != session.Timeline().clip || (follow_ && builtPicked_ != nodes) ||
                       items_.empty();
    if (stale) {
        Collect(session);
        GatherFacts(session);
        builtGeneration_ = session.Generation();
        builtFollow_ = follow_;
        builtFlat_ = flat_;
        builtClip_ = session.Timeline().clip;
        builtPicked_ = nodes;
        builtLanguage_ = language;
        builtProfile_ = session.Profile();
    }
    needle_ = Lower(search_);
    if (!pendingSelect_.empty()) {
        selected_ = pendingSelect_;
        anchor_ = pendingSelect_.front();
        pendingSelect_.clear();
        reveal_ = true;
    }
    for (const u32 root : roots_)
        Filter(root, false, true);
    if (reveal_) {
        // A row asked for by name is shown even where the filters would hide
        // it: a track nothing animates yet, or one the search misses.
        const bool hidden = std::any_of(items_.begin(), items_.end(), [&](const Item& item) {
            return item.hidden && std::find(selected_.begin(), selected_.end(), item.key) != selected_.end();
        });
        if (hidden) {
            search_.clear();
            needle_.clear();
            animatedOnly_ = false;
            keyedHere_ = false;
            tracks_ = kAllTracks;
            families_ = edit::kAllNodeFamilies;
            for (const u32 root : roots_)
                Filter(root, false, true);
        }
    }

    if (!ImGui::BeginChild("##curvetree", size, ImGuiChildFlags_Borders)) {
        ImGui::EndChild();
        return;
    }
    // Search, then Animated only, Follow selection, the Tracks filter and the
    // tree's menu as buttons beside it, so the rows keep the room (§9.2, §9.5).
    const f32 side = ImGui::GetFrameHeight();
    const f32 gap = track_ui::ToolGap();
    ImGui::SetNextItemWidth(std::max(side, ImGui::GetContentRegionAvail().x - 4.0f * (side + gap)));
    ImGui::InputTextWithHint("##curvesearch", T("curves.search"), &search_);
    ImGui::SameLine(0.0f, gap);
    if (track_ui::ToolButton("##curveanimated", ui::Icon::KeyedOnly, animatedOnly_, T("curves.animated_only"),
                             T("curves.animated_only.tip")))
        animatedOnly_ = !animatedOnly_;
    ImGui::SameLine(0.0f, gap);
    if (track_ui::ToolButton("##curvefollow", ui::Icon::Pointer, follow_, T("curves.follow_selection"),
                             T("curves.follow_selection.tip")))
        SetFollowSelection(!follow_);
    ImGui::SameLine(0.0f, gap);
    BuildTracksFilter();
    ImGui::SameLine(0.0f, gap);
    BuildTreeMenu(session);
    // The node families, as Select from List offers them, where there is more
    // than one to choose between.
    if (std::count_if(familyCounts_.begin(), familyCounts_.end(), [](u32 n) { return n != 0; }) > 1)
        ui::NodeFamilyChips("##curvefamilies", families_, familyCounts_);
    ImGui::Separator();

    order_.clear();
    clicked_ = -1;
    char most[16];
    std::snprintf(most, sizeof(most), "%u", mostKeys_);
    countColumn_ = mostKeys_ > 0 ? KeyMarkWidth() + ImGui::CalcTextSize(most).x : 0.0f;
    ImVec4 picked = ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive);
    picked.w = 0.45f;
    ImGui::PushStyleColor(ImGuiCol_Header, picked);
    ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, ImGui::GetFontSize() * 0.8f);
    if (ImGui::BeginChild("##curvetreerows", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None,
                          ImGuiWindowFlags_HorizontalScrollbar)) {
        for (const u32 root : roots_)
            if (!items_[root].hidden)
                Draw(session, editor, window, root);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    reveal_ = false;
    openPending_ = false;
    ImGui::EndChild();
    track_ui::BuildNoneConfirm(session, noneConfirm_);
    track_ui::BuildDefaultValue(session, defaultValue_);
    track_ui::BuildClearKeys(session, clearKeys_);
    // The click is answered once the whole tree has been walked, because a
    // Shift range reads `order_`, and mid-walk it holds only the rows above.
    if (clicked_ >= 0)
        Click(static_cast<u32>(clicked_));

    // The graph shows what is selected, a row standing for the tracks under it
    // as far as the nearest owner (§9.3), in the tree's order.
    shown_.clear();
    for (u32 i = 0; i < items_.size(); ++i) {
        if (!items_[i].track || items_[i].hidden || !Selected(i))
            continue;
        bool visible = true;
        for (i32 at = items_[i].parent; at >= 0; at = items_[static_cast<usize>(at)].parent)
            visible = visible && !items_[static_cast<usize>(at)].hidden;
        // A track an IK group lists under several nodes is drawn once.
        const auto same = [&](const edit::TrackRow& row) { return edit::SameTarget(row.target, items_[i].row.target); };
        if (visible && std::none_of(shown_.begin(), shown_.end(), same))
            shown_.push_back(items_[i].row);
    }
}

void CurveTree::Draw(edit::EditSession& session, CurveEditor& editor, CurveWindow& window, u32 index) {
    const Item& item = items_[index];
    // A group is a heading alone: its whole row opens and closes it, since a
    // click that selected it would put every track under it in the graph (§9.3).
    const bool group = IsGroup(item.key);
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth;
    if (!group)
        flags |= ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
    if (item.defaultOpen)
        flags |= ImGuiTreeNodeFlags_DefaultOpen;
    const bool leaf = item.track;
    if (leaf)
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (!group && std::find(selected_.begin(), selected_.end(), item.key) != selected_.end())
        flags |= ImGuiTreeNodeFlags_Selected;
    if (reveal_ && !leaf) {
        // Open the headings over a row Show in Curve Editor selected.
        for (const std::string& key : selected_)
            for (u32 i = 0; i < items_.size(); ++i)
                if (items_[i].key == key)
                    for (i32 at = items_[i].parent; at >= 0; at = items_[static_cast<usize>(at)].parent)
                        if (static_cast<u32>(at) == index)
                            ImGui::SetNextItemOpen(true);
    }
    if (openPending_ && !leaf && Under(index, openUnder_))
        ImGui::SetNextItemOpen(openTo_);
    ImGui::PushID(item.key.c_str());
    // A node's row has no label of its own, and nor has a track's: a node's
    // icon and name are drawn after it, a track's name is drawn to fit what its
    // row has room for, and the whole width takes the click.
    const bool node = item.node != ~0u;
    const bool open = node || leaf ? ImGui::TreeNodeEx("##row", flags)
                                   : ImGui::TreeNodeEx("##row", flags, "%s", item.label.c_str());
    order_.push_back(index);
    if (!group && ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen())
        clicked_ = static_cast<i32>(index);
    if (reveal_ && leaf && std::find(selected_.begin(), selected_.end(), item.key) != selected_.end())
        ImGui::SetScrollHereY(0.3f);
    if (leaf) {
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            editor.OpenTrack(item.row);
        DrawTrack(item);
        RowMenu(session, editor, window, item);
    } else if (item.layer != ~0u) {
        LayerMenu(session, editor, item);
    } else if (node) {
        NodeMenu(session, item);
        ImGui::SameLine();
        ui::NodeRowLabel(item.kind, item.ink, item.label, item.found ? std::string_view(search_) : std::string_view(),
                         item.context);
    } else if (group) {
        GroupMenu(item);
    }
    ImGui::PopID();
    if (open && !leaf) {
        for (const u32 child : item.children)
            if (!items_[child].hidden)
                Draw(session, editor, window, child);
        ImGui::TreePop();
    }
}

void CurveTree::DrawTrack(const Item& item) {
    // The name, the controller, and ◆ n in the timeline's animation in a
    // column at the pane's edge (§9.1). Drawn, not laid out, from the edge
    // inwards, so nothing lands on anything: a row too narrow for all three
    // lets its controller go, then cuts its name short, and says both when
    // pointed at.
    if (!ImGui::IsItemVisible())
        return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 lo = ImGui::GetItemRectMin();
    const f32 left = lo.x + ImGui::GetTreeNodeToLabelSpacing();
    const f32 gap = ImGui::GetStyle().ItemSpacing.x;
    // The pane's edge, not the content's: a tree scrolled sideways keeps them in view.
    f32 edge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x + ImGui::GetScrollX();

    // An events row has no controller: its keys have no value to carry between.
    const bool events = edit::IsEventsTarget(item.row.target);
    const u32 channel = item.row.channel;
    u32 keys = 0;
    if (events) {
        const auto found = eventCounts_.find(item.row.target.node);
        keys = found == eventCounts_.end() ? 0 : found->second;
    } else if (const auto found = keyCounts_.find(channel); found != keyCounts_.end()) {
        keys = found->second;
    }
    if (countColumn_ > 0.0f) {
        if (keys > 0) {
            char count[16];
            std::snprintf(count, sizeof(count), "%u", keys);
            const f32 h = ImGui::GetTextLineHeight();
            const f32 r = std::floor(h * 0.28f);
            const ImVec2 c(edge - countColumn_ + r, lo.y + h * 0.5f);
            const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
            dl->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y),
                              ink);
            dl->AddText(ImVec2(edge - ImGui::CalcTextSize(count).x, lo.y), ink, count);
        }
        edge -= countColumn_ + gap;
    }

    const auto controller = controllers_.find(channel);
    const edit::Controller shown = controller == controllers_.end() ? edit::Controller::None : controller->second;
    const char* name = events ? "" : T(track_ui::ControllerNameKey(shown));
    const f32 nameWidth = ImGui::CalcTextSize(name).x;
    const bool named = !events && left + ImGui::CalcTextSize(item.label.c_str()).x + gap + nameWidth <= edge;
    if (named) {
        dl->AddText(ImVec2(edge - nameWidth, lo.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), name);
        edge -= nameWidth + gap;
    }
    const bool cut = DrawCut(dl, ImVec2(left, lo.y), edge, ImGui::GetColorU32(ImGuiCol_Text), item.label);
    if ((cut || (!named && !events)) && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip(events ? "%s" : "%s\n%s", item.label.c_str(), name);
}

void CurveTree::RowMenu(edit::EditSession& session, CurveEditor& editor, CurveWindow& window, const Item& item) {
    if (!ImGui::BeginPopupContextItem("##rowmenu"))
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TrackRow& row = item.row;
    // Controller ▸ (§6), a pick applying in every animation, or under
    // StarCraft II in the timeline's.
    if (!edit::IsEventsTarget(row.target) && ImGui::BeginMenu(T("timeline.controller"))) {
        ImGui::TextDisabled("%s", T(track_ui::ControllerReachKey(document)));
        const u32 clip = session.Timeline().clip;
        const wem::AnimChannel* found = edit::FindChannel(document.models[model], row.target);
        const edit::Controller current =
            found ? edit::ShownController(document, model, *found, clip) : edit::Controller::None;
        for (const edit::Controller controller : kControllers) {
            const char* refused = track_ui::ControllerRefusalKey(controller, row.target, row.type);
            if (ImGui::MenuItem(T(track_ui::ControllerNameKey(controller)), nullptr, controller == current,
                                refused == nullptr) &&
                controller != current) {
                if (controller == edit::Controller::None && found)
                    track_ui::AskNone(noneConfirm_, document, model, found->id, clip, track_ui::TrackName(row));
                else if (current == edit::Controller::None)
                    session.Commit(edit::AnimateTrack(document, model, clip, row.target, row.type, controller));
                else if (found)
                    session.Commit(edit::PickController(document, model, found->id, clip, controller));
            }
            track_ui::ControllerItemTip(controller, refused, wem::GameOf(document.defaultProfile));
        }
        ImGui::EndMenu();
    }
    // This row and, when its curve is among those shown, the same track of
    // every other owner shown that `takes` lets through: a selection of nodes
    // takes a command in one go.
    const auto alike = [&](const auto& takes) {
        std::vector<edit::TrackRow> rows{row};
        const auto same = [&](const edit::TrackRow& other) { return edit::SameTarget(other.target, row.target); };
        if (std::any_of(shown_.begin(), shown_.end(), same))
            for (const edit::TrackRow& other : shown_)
                if (!same(other) && other.target.kind == row.target.kind &&
                    other.target.channel == row.target.channel && other.type == row.type && takes(other))
                    rows.push_back(other);
        return rows;
    };
    // Set Default Value (§7.3), so a selection of nodes is hidden in one go.
    if (!edit::IsEventsTarget(row.target)) {
        const std::string refused = track_ui::DefaultRefusal(session, row);
        if (ImGui::MenuItem(T("curves.default_value"), nullptr, false, refused.empty()))
            track_ui::OpenDefaultValue(session, defaultValue_, alike([&](const edit::TrackRow& other) {
                return track_ui::DefaultRefusal(session, other).empty();
            }));
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", refused.empty() ? T("curves.default_value.tip") : refused.c_str());
    }
    if (ImGui::MenuItem(T("curves.open_window")))
        editor.OpenTrack(row);
    if (ImGui::MenuItem(T("curves.select_all_keys"))) {
        // The row's curves shown, and every key on them selected.
        if (std::find(selected_.begin(), selected_.end(), item.key) == selected_.end() &&
            !Selected(static_cast<u32>(&item - items_.data())))
            selected_.push_back(item.key);
        window.SelectKeysOf(session, row.target);
    }
    if (ImGui::MenuItem(T("curves.frame")))
        window.FrameTrack(session, row.target);
    // Delete All Keys (§5.6), last and apart: it asks where before it erases.
    ImGui::Separator();
    std::vector<edit::TrackRow> rows = alike([](const edit::TrackRow&) { return true; });
    std::vector<wem::TrackTarget> targets;
    for (const edit::TrackRow& each : rows)
        targets.push_back(each.target);
    const bool keyed =
        edit::PreviewClearTracks(document, model, edit::ListTimelineClips(document, model).all(), targets).keys != 0;
    if (ImGui::MenuItem(T("curves.delete_all_keys"), nullptr, false, keyed))
        track_ui::OpenClearKeys(clearKeys_, std::move(rows));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("curves.delete_all_keys.tip"));
    ImGui::EndPopup();
}

void CurveTree::BuildTracksFilter() {
    // Lit while it leaves something out.
    const bool narrowed = tracks_ != kAllTracks || keyedHere_;
    if (track_ui::ToolButton("##curvetracks", ui::Icon::Tracks, narrowed, T("curves.tracks"), T("curves.tracks.tip")))
        ImGui::OpenPopup("##curvetrackspopup");
    if (!ImGui::BeginPopup("##curvetrackspopup"))
        return;
    static constexpr std::pair<u8, const char*> kKinds[] = {
        {kPosition, "track.position"},     {kRotation, "track.rotation"}, {kScale, "track.scale"},
        {kVisibility, "track.visibility"}, {kEvents, "track.events"},     {kOtherTracks, "curves.group.other"}};
    for (const auto& [bit, key] : kKinds) {
        bool on = (tracks_ & bit) != 0;
        if (ImGui::Checkbox(T(key), &on))
            tracks_ = static_cast<u8>(on ? tracks_ | bit : tracks_ & ~bit);
        // A right-click lists the kind alone, as a family chip's does.
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
            tracks_ = bit;
    }
    ImGui::Separator();
    ImGui::Checkbox(T("curves.tracks.keyed_here"), &keyedHere_);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("curves.tracks.keyed_here.tip"));
    ImGui::Separator();
    if (ImGui::MenuItem(T("curves.tracks.all"), nullptr, false, narrowed)) {
        tracks_ = kAllTracks;
        keyedHere_ = false;
    }
    ImGui::EndPopup();
}

void CurveTree::BuildTreeMenu(const edit::EditSession& session) {
    if (track_ui::ToolButton("##curvetreemenu", ui::Icon::List, flat_, T("curves.tree_menu"),
                             T("curves.tree_menu.tip")))
        ImGui::OpenPopup("##curvetreemenupopup");
    if (!ImGui::BeginPopup("##curvetreemenupopup"))
        return;
    if (ImGui::MenuItem(T("curves.expand_all")))
        OpenAll(-1, true);
    if (ImGui::MenuItem(T("curves.collapse_all")))
        OpenAll(-1, false);
    ImGui::Separator();
    // Following a selection lists the selected nodes flat already.
    const bool following = follow_ && !session.Selection().Nodes().empty();
    if (ImGui::MenuItem(T("curves.flat_list"), nullptr, flat_ || following, !following))
        flat_ = !flat_;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("curves.flat_list.tip"));
    ImGui::Separator();
    // What the filters narrowed the tree to, every curve of it in the graph.
    if (ImGui::MenuItem(T("curves.show_listed"))) {
        selected_.clear();
        for (const Item& item : items_)
            if (item.track && !item.hidden)
                selected_.push_back(item.key);
        anchor_ = selected_.empty() ? std::string() : selected_.front();
    }
    if (ImGui::MenuItem(T("curves.show_none"), nullptr, false, !selected_.empty())) {
        selected_.clear();
        anchor_.clear();
    }
    ImGui::EndPopup();
}

void CurveTree::NodeMenu(edit::EditSession& session, const Item& item) {
    if (!ImGui::BeginPopupContextItem("##nodemenu"))
        return;
    const i32 index = static_cast<i32>(&item - items_.data());
    const wem::NodeTree* tree = session.Nodes();
    if (ImGui::MenuItem(T("curves.show_with_children"), nullptr, false, tree && item.node < tree->size())) {
        // Its curves and those of every node under it, as one selection: a
        // limb's chain in the graph from one click.
        selected_.clear();
        for (const u32 node : tree->subtree(item.node))
            selected_.push_back("n:" + std::to_string(node));
        anchor_ = item.key;
        OpenAll(index, true);
    }
    if (ImGui::MenuItem(T("curves.select_in_view")))
        session.Selection().Set(item.node);
    ImGui::Separator();
    if (ImGui::MenuItem(T("curves.expand_all")))
        OpenAll(index, true);
    if (ImGui::MenuItem(T("curves.collapse_all")))
        OpenAll(index, false);
    ImGui::EndPopup();
}

void CurveTree::GroupMenu(const Item& item) {
    if (!ImGui::BeginPopupContextItem("##groupmenu"))
        return;
    const i32 index = static_cast<i32>(&item - items_.data());
    if (ImGui::MenuItem(T("curves.expand_all")))
        OpenAll(index, true);
    if (ImGui::MenuItem(T("curves.collapse_all")))
        OpenAll(index, false);
    ImGui::EndPopup();
}

void CurveTree::LayerMenu(edit::EditSession& session, CurveEditor& editor, const Item& item) {
    if (!ImGui::BeginPopupContextItem("##layermenu"))
        return;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Material* material = wem::Resolve(document.models[model], item.slot, session.Profile());
    bool has = false;
    for (const wem::MaterialFeature& feature : material ? material->Common().features : std::vector<wem::MaterialFeature>{})
        has = has || (feature.kind() == wem::FeatureKind::UvAnimation && feature.layer == item.layer);
    if (ImGui::MenuItem(T("curves.add_texture_animation"), nullptr, false, material && !has)) {
        // Its rows then shown and selected, though nothing keys them yet.
        if (session.Commit(edit::AddTextureAnimation(session.Document(), model, session.Profile(), item.slot,
                                                     item.layer))) {
            const wem::Material* now = wem::Resolve(session.Document().models[model], item.slot, session.Profile());
            u32 id = ~0u;
            for (const wem::MaterialFeature& feature : now ? now->Common().features : std::vector<wem::MaterialFeature>{})
                if (feature.kind() == wem::FeatureKind::UvAnimation && feature.layer == item.layer)
                    id = feature.id;
            std::vector<edit::TrackRow> rows;
            for (const edit::TrackRow& row : edit::MaterialTracks(session.Document(), model, session.Profile(), item.slot))
                if (row.target.kind == wem::TrackTarget::Kind::MaterialFeature && row.target.sub == id)
                    rows.push_back(row);
            Select(rows);
        }
    }
    if (has && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("curves.add_texture_animation.has"));
    // The TVAnim Editor on this layer, and its two verbs
    // (EDIT_MODE_TVANIM_DESIGN.md §2.1, §3.2, §3.4), where the session's game
    // has its part written.
    if (const edit::TvGame* game = edit::TvGameOf(session.Profile())) {
        const edit::TvSubject subject =
            edit::ResolveTvSubject(document, model, *game, session.Profile(), item.slot, item.layer);
        const bool offered = subject.Valid() && subject.refusal == edit::TvRefusal::None;
        if (ImGui::MenuItem(T("tvanim.open_from_tree"), nullptr, false, offered))
            editor.RequestTvAnim(item.slot, item.layer);
        if (ImGui::MenuItem(T("tvanim.convert"), nullptr, false, offered && subject.HasFeature() && subject.AnyRate()))
            edit::CommitTvConvert(session, *game, subject, T("tvanim.undo.convert"));
        if (ImGui::MenuItem(T("tvanim.remove"), nullptr, false, offered && subject.HasFeature())) {
            // A keyed one, and one that still scrolls, ask first: in the
            // window, which says what goes with it.
            const edit::TvRemoveEffect effect = edit::PreviewTvRemove(document, model, subject);
            if (effect.keys != 0 || effect.rate)
                editor.RequestTvAnim(item.slot, item.layer, true);
            else
                edit::CommitTvRemove(session, subject, T("tvanim.undo.remove"));
        }
    }
    ImGui::EndPopup();
}

} // namespace whiteout::flakes
