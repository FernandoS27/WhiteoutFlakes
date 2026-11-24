#include "ui/track_set_editor.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/workshop_state.h"
#include "edit/anim_channels.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_shapes.h"
#include "edit/track_set_edits.h"
#include "imgui_palette.h"
#include "localization.h"
#include "ui/node_glyphs.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"
#include "whiteout/flakes/content_provider.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

const char* T(const char* key) {
    return i18n::tr(key);
}

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

void Note(const char* key) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T(key));
    ImGui::PopStyleColor();
}

bool Contains(std::string_view text, std::string_view needle) {
    if (needle.empty())
        return true;
    const auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
    return std::search(text.begin(), text.end(), needle.begin(), needle.end(),
                       [&](char a, char b) { return lower(a) == lower(b); }) != text.end();
}

const char* NameOf(const wem::Node& node) {
    return node.name.empty() ? wem::ToString(node.kind) : node.name.c_str();
}

/// Runs @p change on the document as one journal entry. @p change returns the
/// channels it declared, if any.
template <class Fn>
void Change(edit::EditSession& session, Fn&& change) {
    session.Settle();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    edit::TrackSetState before = edit::CaptureTrackSets(document, model);
    std::vector<wem::AnimChannel> appended = change(document, model);
    session.Commit(edit::FinishTrackSets(document, model, std::move(before), std::move(appended)));
}

/// The rows a node's box adds: every track that already has a channel, and the
/// transform even when nothing keys it yet, as the Art Tools add a bone.
std::vector<edit::TrackRow> NodeBoxRows(const wem::Document& document, u32 model, u32 node) {
    std::vector<edit::TrackRow> rows = edit::NodeTracks(document, model, node);
    std::erase_if(rows, [](const edit::TrackRow& row) {
        const wem::Channel c = row.target.channel;
        const bool transform =
            c == wem::Channel::Translation || c == wem::Channel::Rotation || c == wem::Channel::Scale;
        return row.channel == edit::kNoChannel && !transform;
    });
    return rows;
}

/// How many of @p model's clips key @p channel.
u32 ClipsKeying(const wem::Document& document, u32 model, u32 channel) {
    u32 clips = 0;
    for (const wem::Clip& clip : document.clips)
        if (clip.model == model && !clip.containers.empty() && clip.containers.front().find(channel))
            ++clips;
    return clips;
}

} // namespace

TrackSetEditor::TrackSetEditor(UiContext& ctx) : ctx_(ctx) {}

void TrackSetEditor::Build(edit::EditSession& session) {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    const std::vector<wem::TrackSet>& sets = session.Document().models[session.ModelIndex()].trackSets;
    BuildSets(session);
    if (sets.empty()) {
        Note("trackset.none");
        return;
    }
    ws.trackSet = std::min<u32>(ws.trackSet, static_cast<u32>(sets.size() - 1));
    BuildUses(session, ws.trackSet);
    BuildTracks(session, ws.trackSet);
}

void TrackSetEditor::BuildSets(edit::EditSession& session) {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<wem::TrackSet>& sets = document.models[model].trackSets;

    ImGui::SeparatorText(T("trackset.sets"));
    if (ImGui::Button(T("trackset.add"))) {
        u32 made = wem::kInvalidIndex;
        Change(session, [&](wem::Document& doc, u32 m) {
            made = edit::AddTrackSet(doc, m, "TrackSet");
            return std::vector<wem::AnimChannel>{};
        });
        ws.trackSet = made;
        nameEditing_ = false;
    }
    Tip("trackset.add.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(ws.trackSet >= sets.size());
    if (ImGui::Button(T("trackset.remove"))) {
        const u32 set = ws.trackSet;
        Change(session, [&](wem::Document& doc, u32 m) {
            edit::RemoveTrackSet(doc, m, set);
            return std::vector<wem::AnimChannel>{};
        });
        ws.trackSet = set > 0 ? set - 1 : 0;
        nameEditing_ = false;
    }
    ImGui::EndDisabled();
    Tip("trackset.remove.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("trackset.sc2_priorities"))) {
        // The game's own rules when its storage answers (S6.2), the Art Tools'
        // appendix otherwise.
        std::vector<edit::NamePriorityRule> rules;
        const std::string path = edit::AnimPrioritiesPath(session.DrawnProfile());
        if (const Document* active = ctx_.app.Documents().Active(); active && active->provider && !path.empty())
            if (const std::optional<std::vector<u8>> text = active->provider->ReadFile(path))
                rules = edit::ParseAnimPriorities(
                    std::string_view(reinterpret_cast<const char*>(text->data()), text->size()));
        Change(session, [&](wem::Document& doc, u32 m) {
            edit::ApplySc2NamePriorities(doc, m, rules);
            return std::vector<wem::AnimChannel>{};
        });
    }
    Tip("trackset.sc2_priorities.tip");
    if (sets.empty())
        return;

    const f32 rows = static_cast<f32>(std::clamp<usize>(sets.size(), 2, 5));
    if (ImGui::BeginChild("##sets", ImVec2(0.0f, rows * ImGui::GetTextLineHeightWithSpacing() +
                                                     ImGui::GetStyle().WindowPadding.y * 2.0f),
                          ImGuiChildFlags_Borders)) {
        for (u32 s = 0; s < sets.size(); ++s) {
            ImGui::PushID(static_cast<int>(s));
            char summary[96];
            std::snprintf(summary, sizeof(summary), T("trackset.summary"),
                          static_cast<unsigned>(sets[s].channels.size()),
                          static_cast<unsigned>(edit::TrackSetUses(document, model, s)));
            const f32 summaryWidth = ImGui::CalcTextSize(summary).x;
            if (ImGui::Selectable(sets[s].name.c_str(), ws.trackSet == s, ImGuiSelectableFlags_None,
                                  ImVec2(ImGui::GetContentRegionAvail().x - summaryWidth - 8.0f, 0.0f))) {
                ws.trackSet = s;
                nameEditing_ = false;
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", summary);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();

    if (ws.trackSet >= sets.size())
        return;
    // Committed on Enter or on leaving the field, as an animation's name is.
    if (!nameEditing_)
        nameBuffer_ = sets[ws.trackSet].name;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    ImGui::InputText(T("trackset.name"), &nameBuffer_);
    nameEditing_ = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && !nameBuffer_.empty() && nameBuffer_ != sets[ws.trackSet].name) {
        const u32 set = ws.trackSet;
        const std::string name = nameBuffer_;
        Change(session, [&](wem::Document& doc, u32 m) {
            edit::RenameTrackSet(doc, m, set, name);
            return std::vector<wem::AnimChannel>{};
        });
    }
    Tip("trackset.name.tip");
}

void TrackSetEditor::BuildUses(edit::EditSession& session, u32 set) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    ImGui::SeparatorText(T("trackset.used_by"));
    Tip("trackset.used_by.tip");

    std::vector<u32> clips;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model)
            clips.push_back(c);
    if (clips.empty()) {
        Note("trackset.no_clips");
        return;
    }
    constexpr ImGuiTableFlags kTable =
        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY;
    const f32 rows = static_cast<f32>(std::clamp<usize>(clips.size(), 3, 7) + 1);
    if (!ImGui::BeginTable("##uses", 4, kTable, ImVec2(0.0f, rows * ImGui::GetFrameHeightWithSpacing())))
        return;
    const f32 number = ImGui::CalcTextSize("0000").x + ImGui::GetFrameHeight() * 2.0f;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(T("trackset.col.animation"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(T("trackset.col.priority"), ImGuiTableColumnFlags_WidthFixed, number);
    ImGui::TableSetupColumn(T("trackset.col.opaque"), ImGuiTableColumnFlags_WidthFixed,
                            std::max(ImGui::GetFrameHeight(), ImGui::CalcTextSize(T("trackset.col.opaque")).x));
    ImGui::TableSetupColumn(T("trackset.col.default"), ImGuiTableColumnFlags_WidthFixed, number);
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    const char* headers[] = {"trackset.col.animation", "trackset.col.priority", "trackset.col.opaque",
                             "trackset.col.default"};
    for (int column = 0; column < 4; ++column) {
        ImGui::TableSetColumnIndex(column);
        ImGui::TableHeader(T(headers[column]));
        if (column > 0) {
            char tip[40];
            std::snprintf(tip, sizeof(tip), "%s.tip", headers[column]);
            Tip(tip);
        }
    }

    for (const u32 c : clips) {
        const wem::Clip& clip = document.clips[c];
        const wem::ClipTrackSet* use = edit::ClipTrackSetUse(document, c, set);
        ImGui::PushID(static_cast<int>(c));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        bool used = use != nullptr;
        if (ImGui::Checkbox(clip.name.empty() ? "-" : clip.name.c_str(), &used)) {
            // A new use starts one above the rest of its animation, so the set
            // wins over the animation's own default the way the tutorial's does.
            const i32 priority = edit::ClipDefaultPriority(document, c) + 1;
            Change(session, [&](wem::Document& doc, u32 m) {
                edit::SetClipTrackSet(doc, m, c, set, used, priority);
                return std::vector<wem::AnimChannel>{};
            });
            use = edit::ClipTrackSetUse(session.Document(), c, set);
        }
        // A clip the import kept as the file laid it out: its layers are its
        // containers, reached by the Animations' layer picker.
        if (clip.containers.size() > 1) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", T("trackset.kept"));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("trackset.kept.tip"));
        }
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (use) {
            int priority = use->priority;
            if (ImGui::InputInt("##set", &priority, 1, 1)) {
                const i32 value = std::clamp(priority, edit::LowestTrackSetPriority(document, c, set), 0xFFFF);
                Change(session, [&](wem::Document& doc, u32) {
                    edit::SetClipTrackSetPriority(doc, c, set, value);
                    return std::vector<wem::AnimChannel>{};
                });
            }
        } else {
            ImGui::TextDisabled("-");
        }
        // Opaque: a channel the set does not key stops here rather than
        // falling through to the layers under it (the file's runsConcurrent).
        ImGui::TableNextColumn();
        if (use) {
            bool opaque = !use->concurrent;
            if (ImGui::Checkbox("##opaque", &opaque))
                Change(session, [&](wem::Document& doc, u32) {
                    edit::SetClipTrackSetConcurrent(doc, c, set, !opaque);
                    return std::vector<wem::AnimChannel>{};
                });
        } else {
            ImGui::TextDisabled("-");
        }
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        int fallback = edit::ClipDefaultPriority(document, c);
        if (ImGui::InputInt("##default", &fallback, 1, 1)) {
            const i32 value = std::clamp(fallback, 0, 0xFFFF);
            Change(session, [&](wem::Document& doc, u32) {
                edit::SetClipDefaultPriority(doc, c, value);
                return std::vector<wem::AnimChannel>{};
            });
        }
        if (ImGui::IsItemHovered()) {
            char line[160];
            std::snprintf(line, sizeof(line), T("trackset.sc2_default"),
                          static_cast<int>(edit::Sc2NamePriority(clip.name)));
            ImGui::SetTooltip("%s", line);
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void TrackSetEditor::BuildTracks(edit::EditSession& session, u32 set) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;

    ImGui::SeparatorText(T("trackset.tracks"));
    Tip("trackset.tracks.tip");
    const std::vector<u32>& picked = session.Selection().Items();
    ImGui::BeginDisabled(picked.empty());
    const auto boxSelection = [&](bool include) {
        const std::vector<u32> nodes = picked;
        Change(session, [&](wem::Document& doc, u32 m) {
            std::vector<wem::AnimChannel> appended;
            for (const u32 node : nodes) {
                if (node >= doc.models[m].nodes.size())
                    continue;
                const std::vector<edit::TrackRow> rows =
                    include ? NodeBoxRows(doc, m, node) : edit::NodeTracks(doc, m, node);
                for (wem::AnimChannel& made : edit::SetTrackSetRows(doc, m, set, rows, include))
                    appended.push_back(std::move(made));
            }
            return appended;
        });
    };
    if (ImGui::Button(T("trackset.add_selection")))
        boxSelection(true);
    Tip("trackset.add_selection.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("trackset.remove_selection")))
        boxSelection(false);
    Tip("trackset.remove_selection.tip");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Checkbox(T("trackset.members_only"), &membersOnly_);
    Tip("trackset.members_only.tip");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    ImGui::InputTextWithHint("##filter", T("trackset.filter"), filter_, sizeof(filter_));

    // Per node: how many channels it has, and how many of them the set holds.
    declared_.assign(tree.size(), 0);
    inSet_.assign(tree.size(), 0);
    for (const wem::AnimChannel& channel : owner.animChannels.channels) {
        if (channel.target.kind != wem::TrackTarget::Kind::Node || channel.target.node >= tree.size())
            continue;
        ++declared_[channel.target.node];
        inSet_[channel.target.node] += owner.trackSets[set].contains(channel.id) ? 1u : 0u;
    }
    // A row shows when it is listed itself or holds a listed row: members only,
    // the filter, both or neither.
    shown_.assign(tree.size(), 0);
    for (u32 n = 0; n < tree.size(); ++n) {
        const wem::Node& node = tree.nodes[n];
        const bool listed = !node.removed && (!membersOnly_ || inSet_[n] > 0) && Contains(node.name, filter_);
        if (!listed)
            continue;
        for (u32 at = n, guard = 0; at < tree.size() && !shown_[at] && guard <= tree.size(); ++guard) {
            shown_[at] = 1;
            const u32 parent = tree.nodes[at].parent;
            at = parent == at ? wem::kInvalidNode : parent;
        }
    }

    constexpr ImGuiTableFlags kTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
    if (ImGui::BeginTable("##tracks", 2, kTable, ImVec2(0.0f, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##count", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize(T("trackset.keyed")).x + 24.0f);
        for (u32 n = 0; n < tree.size(); ++n) {
            const u32 parent = tree.nodes[n].parent;
            if (parent >= tree.size() || parent == n)
                BuildNode(session, set, n);
        }
        ImGui::EndTable();
    }
}

void TrackSetEditor::BuildNode(edit::EditSession& session, u32 set, u32 node) {
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    if (node >= shown_.size() || !shown_[node])
        return;
    // Every node has a transform, so every row opens: to its tracks, then its
    // children.
    if (BuildNodeRow(session, set, node)) {
        for (const u32 child : tree.children(node))
            BuildNode(session, set, child);
        ImGui::TreePop();
    }
}

bool TrackSetEditor::BuildNodeRow(edit::EditSession& session, u32 set, u32 node) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Node& self = document.models[model].nodes.nodes[node];
    const u32 declared = declared_[node];
    const u32 inSet = inSet_[node];

    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::PushID(static_cast<int>(node));
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (filter_[0] != '\0' || membersOnly_)
        flags |= ImGuiTreeNodeFlags_DefaultOpen;
    const bool open = ImGui::TreeNodeEx("##node", flags);
    ImGui::SameLine();

    // The box: every track of the node in the set, some of them, or none.
    bool on = inSet > 0;
    const bool mixed = inSet > 0 && inSet < declared;
    ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mixed);
    const bool toggled = ImGui::Checkbox("##box", &on);
    ImGui::PopItemFlag();
    if (toggled) {
        const bool include = mixed || on;
        Change(session, [&](wem::Document& doc, u32 m) {
            const std::vector<edit::TrackRow> rows =
                include ? NodeBoxRows(doc, m, node) : edit::NodeTracks(doc, m, node);
            return edit::SetTrackSetRows(doc, m, set, rows, include);
        });
    }
    ImGui::SameLine();
    const f32 side = ImGui::GetTextLineHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(side, side));
    ui::DrawNodeIcon(ImGui::GetWindowDrawList(), self.kind, ImVec2(at.x + side * 0.5f, at.y + side * 0.5f), side,
                     ui::ChromeInk(edit::NodeKindColorRgba(self)));
    ImGui::SameLine();
    // The name picks the node, so the viewport shows what the row is.
    if (ImGui::Selectable(NameOf(self), session.Selection().Contains(node)))
        session.Selection().Set(node);
    ImGui::TableNextColumn();
    if (declared > 0)
        ImGui::TextDisabled("%u/%u", static_cast<unsigned>(inSet), static_cast<unsigned>(declared));

    if (open) {
        ImGui::Indent(ImGui::GetStyle().IndentSpacing * 0.5f);
        const std::vector<edit::TrackRow> rows = edit::NodeTracks(document, model, node);
        for (u32 r = 0; r < rows.size(); ++r) {
            const edit::TrackRow& row = rows[r];
            const wem::TrackSet& group = document.models[model].trackSets[set];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(static_cast<int>(r));
            bool rowOn = row.channel != edit::kNoChannel && group.contains(row.channel);
            if (ImGui::Checkbox(track_ui::TrackName(row).c_str(), &rowOn)) {
                const edit::TrackRow one = row;
                const bool include = rowOn;
                Change(session, [&](wem::Document& doc, u32 m) {
                    return edit::SetTrackSetRows(doc, m, set, std::span<const edit::TrackRow>(&one, 1), include);
                });
            }
            ImGui::TableNextColumn();
            // What the track is in the animations, so a box is not ticked blind.
            if (row.channel != edit::kNoChannel) {
                char keyed[48];
                std::snprintf(keyed, sizeof(keyed), T("trackset.keyed"),
                              static_cast<unsigned>(ClipsKeying(document, model, row.channel)));
                ImGui::TextDisabled("%s", keyed);
            } else {
                ImGui::TextDisabled("%s", T("trackset.unkeyed"));
            }
            ImGui::PopID();
        }
        ImGui::Unindent(ImGui::GetStyle().IndentSpacing * 0.5f);
    }
    ImGui::PopID();
    return open;
}

} // namespace whiteout::flakes
