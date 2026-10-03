#include "ui/curve_tree.h"

#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "localization.h"
#include "ui/curve_editor.h"
#include "ui/curve_window.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

const char* T(const char* key) {
    return i18n::tr(key);
}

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

std::string LayerLabel(u32 ordinal) {
    char text[64];
    std::snprintf(text, sizeof(text), T(ordinal == 0 ? "track.layer_base" : "track.layer"), static_cast<int>(ordinal));
    return text;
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
    if (edit::IsModelClip(document, model, timelineClip))
        for (const auto& [channel, controller] : controllers_)
            keyCounts_[channel] = static_cast<u32>(edit::KeyTimes(document, timelineClip, channel).size());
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

    // Nodes, nested as Select from List nests them; or, following the view's
    // selection, the selected ones, flat (§9.2).
    const i32 nodes = static_cast<i32>(Add(-1, "g:nodes", T("curves.group.nodes")));
    const auto addNode = [&](auto& self, i32 parent, u32 node, bool nested) -> void {
        // Not in the drawn profile's file, and nothing under it is either.
        if (session.PresenceOf(node) == wem::NodePresence::Absent)
            return;
        const wem::Node& n = source.nodes.nodes[node];
        const i32 item = static_cast<i32>(
            Add(parent, "n:" + std::to_string(node), n.name.empty() ? wem::ToString(n.kind) : n.name));
        for (const edit::TrackRow& row : edit::NodeTracks(document, model, node))
            AddTrack(item, row);
        if (const std::optional<edit::TrackRow> events = edit::EventTrack(document, model, node))
            AddTrack(item, *events);
        if (nested)
            for (const u32 child : source.nodes.children(node))
                self(self, item, child, true);
    };
    const std::vector<u32>& picked = session.Selection().Nodes();
    if (follow_ && !picked.empty()) {
        for (const u32 node : picked)
            if (node < source.nodes.size())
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
        i32 layerItem = -1;
        u32 layer = ~0u;
        std::string section;
        i32 sectionItem = -1;
        for (const edit::TrackRow& row : rows) {
            if (row.target.kind == wem::TrackTarget::Kind::MaterialLayer && row.target.sub != layer) {
                layer = row.target.sub;
                layerItem = static_cast<i32>(Add(slotItem, "l:" + std::to_string(slot) + ":" + std::to_string(layer),
                                                 LayerLabel(layer)));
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
            if (const wem::AnimChannel* channel = source.animChannels.find(id))
                AddTrack(other, edit::RowOfChannel(document, model, *channel));
    }
}

bool CurveTree::Filter(const edit::EditSession& session, u32 index, bool matchedAbove) {
    Item& item = items_[index];
    const bool matches = matchedAbove || Holds(item.label, needle_);
    if (item.track) {
        const bool animated = edit::IsEventsTarget(item.row.target)
                                  ? eventsAnywhere_.count(item.row.target.node) != 0
                                  : item.row.channel != edit::kNoChannel && controllers_.count(item.row.channel) != 0;
        item.hidden = !matches || (animatedOnly_ && !animated);
        return !item.hidden;
    }
    // A match on an owner keeps its rows; a heading with nothing left goes.
    const bool owner = !IsGroup(item.key);
    bool any = false;
    for (const u32 child : item.children)
        any = Filter(session, child, owner && matches) || any;
    item.hidden = !any;
    return any;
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
                  [](const std::string& key) { return key.rfind("n:", 0) == 0 || key.rfind("t:0:", 0) == 0; });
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
    const int language = static_cast<int>(i18n::Localizer::instance().current());
    const bool stale = builtGeneration_ != session.Generation() || builtFollow_ != follow_ ||
                       builtLanguage_ != language || builtProfile_ != session.Profile() ||
                       builtClip_ != session.Timeline().clip || (follow_ && builtPicked_ != nodes) ||
                       items_.empty();
    if (stale) {
        Collect(session);
        GatherFacts(session);
        builtGeneration_ = session.Generation();
        builtFollow_ = follow_;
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
        Filter(session, root, false);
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
            for (const u32 root : roots_)
                Filter(session, root, false);
        }
    }

    if (!ImGui::BeginChild("##curvetree", size, ImGuiChildFlags_Borders)) {
        ImGui::EndChild();
        return;
    }
    // Search, then Animated only and Follow selection as toggles beside it, so
    // the rows keep the room (§9.2).
    const f32 side = ImGui::GetFrameHeight();
    const f32 gap = track_ui::ToolGap();
    ImGui::SetNextItemWidth(std::max(side, ImGui::GetContentRegionAvail().x - 2.0f * (side + gap)));
    ImGui::InputTextWithHint("##curvesearch", T("curves.search"), &search_);
    ImGui::SameLine(0.0f, gap);
    if (track_ui::ToolButton("##curveanimated", ui::Icon::KeyedOnly, animatedOnly_, T("curves.animated_only"),
                             T("curves.animated_only.tip")))
        animatedOnly_ = !animatedOnly_;
    ImGui::SameLine(0.0f, gap);
    if (track_ui::ToolButton("##curvefollow", ui::Icon::Pointer, follow_, T("curves.follow_selection"),
                             T("curves.follow_selection.tip")))
        SetFollowSelection(!follow_);
    ImGui::Separator();

    order_.clear();
    clicked_ = -1;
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
    ImGui::EndChild();
    track_ui::BuildNoneConfirm(session, noneConfirm_);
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
        if (visible)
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
    ImGui::PushID(item.key.c_str());
    const bool open = ImGui::TreeNodeEx("##row", flags, "%s", item.label.c_str());
    order_.push_back(index);
    if (!group && ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen())
        clicked_ = static_cast<i32>(index);
    if (reveal_ && leaf && std::find(selected_.begin(), selected_.end(), item.key) != selected_.end())
        ImGui::SetScrollHereY(0.3f);
    if (leaf) {
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            editor.OpenTrack(item.row);
        RowMenu(session, editor, window, item);
        DrawTrack(session, item);
    } else if (item.layer != ~0u) {
        LayerMenu(session, item);
    }
    ImGui::PopID();
    if (open && !leaf) {
        for (const u32 child : item.children)
            if (!items_[child].hidden)
                Draw(session, editor, window, child);
        ImGui::TreePop();
    }
}

void CurveTree::DrawTrack(edit::EditSession& session, const Item& item) {
    // ◆ n in the timeline's animation, and the controller (§9.1).
    // An events row has no controller: its keys have no value to carry between.
    const f32 right = ImGui::GetWindowContentRegionMax().x;
    const bool events = edit::IsEventsTarget(item.row.target);
    const u32 channel = item.row.channel;
    const auto controller = controllers_.find(channel);
    const edit::Controller shown = controller == controllers_.end() ? edit::Controller::None : controller->second;
    const char* name = events ? "" : T(track_ui::ControllerNameKey(shown));
    const f32 nameWidth = ImGui::CalcTextSize(name).x;
    u32 keys = 0;
    if (events) {
        const auto found = eventCounts_.find(item.row.target.node);
        keys = found == eventCounts_.end() ? 0 : found->second;
    } else if (const auto found = keyCounts_.find(channel); found != keyCounts_.end()) {
        keys = found->second;
    }
    if (keys > 0) {
        char count[32];
        std::snprintf(count, sizeof(count), "%u", keys);
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), right - nameWidth - ImGui::GetFontSize() * 3.5f));
        const f32 h = ImGui::GetTextLineHeight();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const f32 r = h * 0.28f;
        const ImVec2 c(at.x + r, at.y + h * 0.5f);
        ImGui::GetWindowDrawList()->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r),
                                                  ImVec2(c.x - r, c.y), ImGui::GetColorU32(ImGuiCol_Text));
        ImGui::Dummy(ImVec2(r * 2.0f + 2.0f, h));
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::TextUnformatted(count);
    }
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), right - nameWidth));
    ImGui::TextDisabled("%s", name);
    (void)session;
}

void CurveTree::RowMenu(edit::EditSession& session, CurveEditor& editor, CurveWindow& window, const Item& item) {
    if (!ImGui::BeginPopupContextItem("##rowmenu"))
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TrackRow& row = item.row;
    // Controller ▸ (§6), a pick applying in every animation.
    if (!edit::IsEventsTarget(row.target) && ImGui::BeginMenu(T("timeline.controller"))) {
        ImGui::TextDisabled("%s", T("ctrl.applies_everywhere"));
        const wem::AnimChannel* found = edit::FindChannel(document.models[model], row.target);
        const edit::Controller current = found ? edit::ControllerOf(document, model, *found) : edit::Controller::None;
        for (const edit::Controller controller : kControllers) {
            const char* refused = track_ui::ControllerRefusalKey(controller, row.target, row.type);
            if (ImGui::MenuItem(T(track_ui::ControllerNameKey(controller)), nullptr, controller == current,
                                refused == nullptr) &&
                controller != current) {
                if (controller == edit::Controller::None && found) {
                    noneConfirm_.channel = found->id;
                    noneConfirm_.effect = edit::PreviewNone(document, model, found->id);
                    noneConfirm_.name = track_ui::TrackName(row);
                } else if (current == edit::Controller::None) {
                    session.Commit(
                        edit::AnimateTrack(document, model, session.Timeline().clip, row.target, row.type, controller));
                } else if (found) {
                    session.Commit(edit::SetController(document, model, found->id, controller));
                }
            }
            if (refused && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", T(refused));
        }
        ImGui::EndMenu();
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
    ImGui::EndPopup();
}

void CurveTree::LayerMenu(edit::EditSession& session, const Item& item) {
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
    ImGui::EndPopup();
}

} // namespace whiteout::flakes
