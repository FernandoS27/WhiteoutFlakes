// The Merge Options window's Animations tab (EDIT_MODE_SCENE_MERGER_DESIGN.md
// §9.4): one row per use of a donor clip — new, into one of ours, or left
// behind; stretched or as is; reversed; mirrored — the loops it brings, and the
// selected row's timing drawn as bars.

#include "ui/workspaces/workshop/scene_merge/scene_merge_window.h"

#include "documents/workshop_state.h"
#include "edit/edit_session.h"
#include "edit/node_filter.h"
#include "imgui_palette.h"
#include "imgui_theme.h"
#include "number_fields.h"
#include "ui/button_grid.h"
#include "ui/pick_lists.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/merge_window_common.h"

#include <whiteout/models/wem/anim/track_read.h>

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

using namespace merge_ui;

namespace {

bool IsAnimation(const wem::Clip& clip, u32 model) {
    return clip.model == model && !wem::IsGlobalLoop(clip);
}

std::string Lower(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

/// @p stem, or `stem 2`... — a name neither our animations nor the plan's new
/// ones hold, but @p self's own.
std::string FreeName(const wem::Document& ours, u32 model, const edit::MergePlan& plan, u32 self, std::string stem) {
    std::set<std::string> taken;
    for (const wem::Clip& clip : ours.clips)
        if (IsAnimation(clip, model))
            taken.insert(Lower(clip.name));
    for (u32 u = 0; u < plan.clips.size(); ++u)
        if (u != self && plan.clips[u].becomes == edit::ClipBecomes::New)
            taken.insert(Lower(plan.clips[u].name));
    if (!taken.count(Lower(stem)))
        return stem;
    for (u32 n = 2;; ++n) {
        const std::string name = stem + " " + std::to_string(n);
        if (!taken.count(Lower(name)))
            return name;
    }
}

const char* AxisName(wem::skinning::MirrorAxis axis) {
    return axis == wem::skinning::MirrorAxis::X ? "X" : axis == wem::skinning::MirrorAxis::Z ? "Z" : "Y";
}

} // namespace

bool SceneMergeWindow::Listed(std::string_view name) const {
    return useFind_[0] == '\0' || edit::FindName(name, useFind_) != std::string_view::npos;
}

void SceneMergeWindow::BuildClipPresets(const wem::Document& ours, u32 model, WorkshopState& ws) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const wem::Document& donor = *ws.mergeOptions.donor.document;
    // The presets: a click sets every row, and the one marked is the next
    // merge's default. Parts only leaves every animation behind.
    ImGui::BeginDisabled(plan.intent == edit::MergeIntent::PartsOnly);
    struct Preset {
        edit::ClipPreset preset;
        const char* label;
        const char* tip;
    };
    static constexpr Preset kPresets[] = {
        {edit::ClipPreset::StretchAndAdd, "merge.anims.preset.stretch_add", "merge.anims.preset.stretch_add.tip"},
        {edit::ClipPreset::StretchOnly, "merge.anims.preset.stretch_only", "merge.anims.preset.stretch_only.tip"},
        {edit::ClipPreset::None, "merge.anims.preset.none", "merge.anims.preset.none.tip"},
    };
    for (const Preset& p : kPresets) {
        if (ImGui::RadioButton(T(p.label), plan.clipPreset == p.preset)) {
            edit::ApplyClipPreset(ours, model, ws.mergeOptions.donor, plan, p.preset);
            ws.mergeOptions.clipPreset = p.preset;
            use_ = -1;
            Touched(ws);
        }
        Tip(plan.intent == edit::MergeIntent::PartsOnly ? "merge.anims.preset.parts_only.tip" : p.tip);
        ImGui::SameLine();
    }
    ImGui::EndDisabled();
    if (ui::KeyButton("merge.anims.all_new", ui::Icon::Add)) {
        for (u32 u = 0; u < plan.clips.size(); ++u) {
            edit::MergeClipUse& use = plan.clips[u];
            use.becomes = edit::ClipBecomes::New;
            use.name = FreeName(ours, model, plan, u, donor.clips[use.donorClip].name);
            use.byDefault = false;
        }
        Touched(ws);
    }
    Tip("merge.anims.all_new.tip");
    if (ImGui::Checkbox(T("merge.anims.clear_unfed"), &plan.clearUnfed))
        Touched(ws);
    Tip("merge.anims.clear_unfed.tip");
}

void SceneMergeWindow::BuildLoopRows(WorkshopState& ws) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const wem::Document& donor = *ws.mergeOptions.donor.document;
    bool header = false;
    for (u32 c = 0; c < donor.clips.size() && c < plan.loops.size(); ++c) {
        const wem::Clip& clip = donor.clips[c];
        if (clip.model != ws.mergeOptions.donor.model || !wem::IsGlobalLoop(clip) || !Listed(clip.name))
            continue;
        if (!header) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", T("merge.anims.loops"));
            header = true;
        }
        ImGui::PushID(static_cast<int>(c) + 100000);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(clip.name.c_str());
        ImGui::TableNextColumn();
        ImGui::Text("%.2f s", static_cast<double>(clip.duration));
        ImGui::TableNextColumn();
        bool bring = plan.loops[c] != 0;
        if (ImGui::Checkbox(T("merge.anims.bring_loop"), &bring)) {
            plan.loops[c] = bring ? 1 : 0;
            Touched(ws);
        }
        Tip("merge.anims.bring_loop.tip");
        ImGui::PopID();
    }
}

void SceneMergeWindow::DuplicateUses(const wem::Document& ours, u32 model, WorkshopState& ws) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const wem::Document& donor = *ws.mergeOptions.donor.document;
    // Each beside its own row, and picked.
    std::vector<u32> made;
    u32 past = 0;
    for (const u32 u : std::vector<u32>(usePicks_.Rows())) {
        edit::MergeClipUse copy = plan.clips[u + past];
        copy.becomes = edit::ClipBecomes::New;
        copy.byDefault = false;
        copy.name = FreeName(ours, model, plan, ~0u, copy.name.empty() ? donor.clips[copy.donorClip].name : copy.name);
        ++past;
        plan.clips.insert(plan.clips.begin() + u + past, copy);
        made.push_back(u + past);
    }
    usePicks_.Made(made, plan.clips.size());
    use_ = static_cast<i32>(usePicks_.Primary());
    strip_ = {};
    Touched(ws);
}

void SceneMergeWindow::RemoveUses(WorkshopState& ws) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const std::vector<u32> rows = usePicks_.Rows();
    for (auto u = rows.rbegin(); u != rows.rend(); ++u) {
        const u32 clip = plan.clips[*u].donorClip;
        if (std::count_if(plan.clips.begin(), plan.clips.end(),
                          [&](const edit::MergeClipUse& use) { return use.donorClip == clip; }) > 1)
            plan.clips.erase(plan.clips.begin() + *u);
    }
    use_ = -1;
    Touched(ws);
}

void SceneMergeWindow::BuildAnimations(edit::EditSession& session, WorkshopState& ws) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const wem::Document& donor = *ws.mergeOptions.donor.document;
    const wem::Document& ours = session.Document();
    const u32 model = session.ModelIndex();
    const f32 dpi = ImGuiDpiScale();

    BuildClipPresets(ours, model, ws);

    // The rows the filter lists, by either animation's name; the picks beside
    // the one the strip is about.
    ImGui::SetNextItemWidth(160.0f * dpi);
    ImGui::InputTextWithHint("##usefind", T("workshop.equivalence.filter"), useFind_, sizeof(useFind_));
    std::vector<u32> shown;
    for (u32 u = 0; u < plan.clips.size(); ++u) {
        const edit::MergeClipUse& use = plan.clips[u];
        if (use.donorClip < donor.clips.size() &&
            (Listed(donor.clips[use.donorClip].name) || (use.becomes == edit::ClipBecomes::New && Listed(use.name)) ||
             (use.becomes == edit::ClipBecomes::Into && Listed(use.into))))
            shown.push_back(u);
    }
    usePicks_.Follow(use_ >= 0 ? static_cast<u32>(use_) : wem::kInvalidIndex, plan.clips.size(),
                     reinterpret_cast<u64>(&donor));
    std::vector<u32> reach; // picked and listed: what a change in one of them goes to
    for (const u32 u : shown)
        if (usePicks_.Has(u))
            reach.push_back(u);
    if (reach.size() > 1) {
        char line[160];
        std::snprintf(line, sizeof(line), T("merge.rows.several"), static_cast<u32>(reach.size()));
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", line);
    }
    // A change made in row @p u: in it alone, or in every row picked with it
    // that has such a field.
    const auto change = [&](u32 u, auto&& apply) {
        const auto one = [&](u32 at) {
            if (apply(plan.clips[at], at))
                plan.clips[at].byDefault = false;
        };
        if (std::find(reach.begin(), reach.end(), u) == reach.end())
            one(u);
        else
            for (const u32 at : reach)
                one(at);
        Touched(ws);
    };

    const f32 strip = 3.0f * 22.0f * dpi + 24.0f * dpi;
    constexpr ImGuiTableFlags kTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
    bool duplicate = false;
    bool remove = false;
    if (ImGui::BeginTable("##uses", 7, kTable,
                          ImVec2(0.0f, std::max(ImGui::GetContentRegionAvail().y - strip, 100.0f * dpi)))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(T("merge.anims.col.clip"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(T("merge.anims.col.length"), ImGuiTableColumnFlags_WidthFixed, 56.0f * dpi);
        ImGui::TableSetupColumn(T("merge.anims.col.becomes"), ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn(T("merge.anims.col.fit"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn(T("merge.anims.col.reverse"), ImGuiTableColumnFlags_WidthFixed, 36.0f * dpi);
        ImGui::TableSetupColumn(T("merge.anims.col.mirror"), ImGuiTableColumnFlags_WidthFixed, 64.0f * dpi);
        ImGui::TableSetupColumn(T("merge.anims.col.result"), ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableHeadersRow();
        const auto pick = [&](u32 u) {
            if (use_ != static_cast<i32>(u))
                strip_ = {}; // framed again on the row's own clips
            use_ = static_cast<i32>(u);
        };
        for (const u32 u : shown) {
            edit::MergeClipUse& use = plan.clips[u];
            const wem::Clip& from = donor.clips[use.donorClip];
            ImGui::PushID(static_cast<int>(u));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ui::PickRow(from.name.c_str(), usePicks_.Has(u), ImGuiSelectableFlags_AllowOverlap)) {
                usePicks_.Click(u, ImGui::GetIO().KeyCtrl, ImGui::GetIO().KeyShift, shown);
                pick(usePicks_.Primary());
            }
            if (reveal_ && use_ == static_cast<i32>(u)) {
                ImGui::SetScrollHereY(0.5f);
                reveal_ = false;
            }
            if (ImGui::BeginPopupContextItem("##row")) {
                if (ImGui::IsWindowAppearing()) {
                    usePicks_.Menu(u);
                    pick(u);
                }
                duplicate = ImGui::MenuItem(T("merge.anims.duplicate")) || duplicate;
                // A donor animation keeps one row; its others can go.
                u32 uses = 0;
                for (const edit::MergeClipUse& other : plan.clips)
                    uses += other.donorClip == use.donorClip;
                remove = ImGui::MenuItem(T("merge.anims.remove_row"), nullptr, false, uses > 1) || remove;
                ImGui::EndPopup();
            }
            ImGui::TableNextColumn();
            ImGui::Text("%.2f s", static_cast<double>(from.duration));

            // Becomes: new, left behind, or into one of ours.
            ImGui::TableNextColumn();
            const char* becomes = use.becomes == edit::ClipBecomes::New    ? T("merge.anims.new")
                                  : use.becomes == edit::ClipBecomes::Skip ? T("merge.anims.skip")
                                                                           : use.into.c_str();
            char said[160];
            if (use.becomes == edit::ClipBecomes::Into)
                std::snprintf(said, sizeof(said), "\xe2\x86\x92 %s", becomes); // → Death
            else
                std::snprintf(said, sizeof(said), "%s", becomes);
            ImGui::SetNextItemWidth(-1.0f);
            if (ui::SearchCombo combo("##becomes", said, ours.clips.size(), ImGuiComboFlags_HeightLarge); combo) {
                if (combo.Row(T("merge.anims.new"), use.becomes == edit::ClipBecomes::New))
                    change(u, [&](edit::MergeClipUse& it, u32 at) {
                        if (it.becomes == edit::ClipBecomes::New)
                            return false;
                        it.becomes = edit::ClipBecomes::New;
                        it.name = FreeName(ours, model, plan, at, it.name.empty() ? donor.clips[it.donorClip].name : it.name);
                        return true;
                    });
                if (combo.Row(T("merge.anims.skip"), use.becomes == edit::ClipBecomes::Skip))
                    change(u, [&](edit::MergeClipUse& it, u32) {
                        it.becomes = edit::ClipBecomes::Skip;
                        return true;
                    });
                ImGui::SeparatorText(T("merge.anims.into_ours"));
                for (u32 c = 0; c < ours.clips.size(); ++c) {
                    const wem::Clip& clip = ours.clips[c];
                    if (!IsAnimation(clip, model))
                        continue;
                    ImGui::PushID(static_cast<int>(c));
                    const bool current = use.becomes == edit::ClipBecomes::Into && use.into == clip.name;
                    if (combo.Row(clip.name.c_str(), current) && !current)
                        change(u, [&](edit::MergeClipUse& it, u32) {
                            it.becomes = edit::ClipBecomes::Into;
                            it.into = clip.name;
                            return true;
                        });
                    ImGui::PopID();
                }
            }
            Tip("merge.anims.becomes.tip");

            // Fit, for an Into.
            ImGui::TableNextColumn();
            if (use.becomes == edit::ClipBecomes::Into) {
                int fit = use.fit == edit::ClipFit::Stretch ? 0 : 1;
                const char* fits[] = {T("merge.anims.fit.stretch"), T("merge.anims.fit.as_is")};
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::Combo("##fit", &fit, fits, 2))
                    change(u, [&](edit::MergeClipUse& it, u32) {
                        if (it.becomes != edit::ClipBecomes::Into)
                            return false;
                        it.fit = fit == 0 ? edit::ClipFit::Stretch : edit::ClipFit::AsIs;
                        return true;
                    });
                Tip("merge.anims.fit.tip");
                if (use.fit == edit::ClipFit::AsIs) {
                    ImGui::SetNextItemWidth(-1.0f);
                    if (f32 offset = use.offset; ui::DragFloat("##offset", &offset, 0.01f, 0.0f, 600.0f, "+%.2f s"))
                        change(u, [&](edit::MergeClipUse& it, u32) {
                            if (it.becomes != edit::ClipBecomes::Into || it.fit != edit::ClipFit::AsIs)
                                return false;
                            it.offset = offset;
                            return true;
                        });
                    Tip("merge.anims.offset.tip");
                }
            }

            ImGui::TableNextColumn();
            if (use.becomes != edit::ClipBecomes::Skip) {
                if (bool reverse = use.reverse; ImGui::Checkbox("##reverse", &reverse))
                    change(u, [&](edit::MergeClipUse& it, u32) {
                        if (it.becomes == edit::ClipBecomes::Skip)
                            return false;
                        it.reverse = reverse;
                        return true;
                    });
                Tip("merge.anims.reverse.tip");
            }

            ImGui::TableNextColumn();
            if (use.becomes != edit::ClipBecomes::Skip) {
                if (bool mirror = use.mirror; ImGui::Checkbox("##mirror", &mirror))
                    change(u, [&](edit::MergeClipUse& it, u32) {
                        if (it.becomes == edit::ClipBecomes::Skip)
                            return false;
                        it.mirror = mirror;
                        return true;
                    });
                Tip("merge.anims.mirror.tip");
                if (use.mirror) {
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::BeginCombo("##axis", AxisName(use.axis), ImGuiComboFlags_NoArrowButton)) {
                        for (const wem::skinning::MirrorAxis axis :
                             {wem::skinning::MirrorAxis::X, wem::skinning::MirrorAxis::Y, wem::skinning::MirrorAxis::Z})
                            if (ImGui::Selectable(AxisName(axis), use.axis == axis) && use.axis != axis)
                                change(u, [&](edit::MergeClipUse& it, u32) {
                                    if (!it.mirror)
                                        return false;
                                    it.axis = axis;
                                    return true;
                                });
                        ImGui::EndCombo();
                    }
                    Tip(wem::IsStarCraft(plan.profile) ? "merge.anims.axis.tip.sc2" : "merge.anims.axis.tip");
                }
            }

            // Result: a new clip's name, or where it lands and how long.
            ImGui::TableNextColumn();
            if (use.becomes == edit::ClipBecomes::New) {
                char name[80];
                std::snprintf(name, sizeof(name), "%s", use.name.c_str());
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::InputText("##name", name, sizeof(name))) {
                    use.name = name;
                    use.byDefault = false;
                    Touched(ws);
                }
                Tip("merge.anims.name.tip");
            } else if (use.becomes == edit::ClipBecomes::Into) {
                const u32 target = edit::OurClipNamed(ours, model, use.into);
                if (target < ours.clips.size()) {
                    const f32 length = ours.clips[target].duration;
                    if (use.fit == edit::ClipFit::Stretch && from.duration > 0.0f)
                        ImGui::TextDisabled("%s  %.2f s  \xc3\x97%.2f", use.into.c_str(), static_cast<double>(length),
                                            static_cast<double>(length / from.duration));
                    else
                        ImGui::TextDisabled("%s  %.2f s", use.into.c_str(), static_cast<double>(length));
                } else {
                    ImGui::TextColored(ui::ChromeInk(ImVec4(1.0f, 0.75f, 0.35f, 1.0f)), "%s", T("merge.warn.missing"));
                }
            }
            ImGui::PopID();
        }

        BuildLoopRows(ws);
        ImGui::EndTable();
    }
    if (duplicate)
        DuplicateUses(ours, model, ws);
    if (remove)
        RemoveUses(ws);
    BuildClipStrip(session, ws);
}

void SceneMergeWindow::BuildClipStrip(edit::EditSession& session, WorkshopState& ws) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const wem::Document& donor = *ws.mergeOptions.donor.document;
    const f32 dpi = ImGuiDpiScale();
    if (use_ < 0 || static_cast<u32>(use_) >= plan.clips.size()) {
        Note("merge.anims.strip.none");
        return;
    }
    edit::MergeClipUse& use = plan.clips[static_cast<u32>(use_)];
    const wem::Clip& from = donor.clips[use.donorClip];
    const f64 donorMs = static_cast<f64>(from.duration) * 1000.0;
    std::vector<tools::ClipBar> bars;
    u32 lengthMs = static_cast<u32>(donorMs);
    const u32 target = use.becomes == edit::ClipBecomes::Into
                           ? edit::OurClipNamed(session.Document(), session.ModelIndex(), use.into)
                           : wem::kInvalidIndex;
    if (target != wem::kInvalidIndex) {
        const wem::Clip& ours = session.Document().clips[target];
        const f64 oursMs = static_cast<f64>(ours.duration) * 1000.0;
        lengthMs = static_cast<u32>(oursMs);
        tools::ClipBar bar;
        bar.label = ours.name.c_str();
        bar.endMs = oursMs;
        bar.movable = bar.startEdge = bar.endEdge = bar.blends = false;
        bar.color = IM_COL32(90, 110, 150, 255);
        bars.push_back(bar);
    }
    tools::ClipBar bar;
    bar.label = from.name.c_str();
    bar.reversed = use.reverse;
    bar.mirrored = use.mirror;
    bar.blends = false;
    bar.startEdge = false;
    bar.selected = true;
    if (target != wem::kInvalidIndex && use.fit == edit::ClipFit::Stretch) {
        bar.endMs = static_cast<f64>(lengthMs);
        bar.movable = false;
    } else {
        bar.startMs = target != wem::kInvalidIndex ? static_cast<f64>(use.offset) * 1000.0 : 0.0;
        bar.endMs = bar.startMs + donorMs;
        bar.movable = target != wem::kInvalidIndex;
    }
    bar.endEdge = target != wem::kInvalidIndex;
    bar.color = IM_COL32(200, 140, 70, 255);
    bars.push_back(bar);

    tools::ClipBarsInput input;
    input.rows = bars;
    input.lengthMs = std::max<u32>(lengthMs, 1);
    input.rowHeight = 22.0f * dpi;
    input.rulerHeight = 18.0f * dpi;
    input.fromZero = true;
    const tools::ClipBarsResult result =
        tools::ClipBars("##strip", input, strip_, ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y));
    const i32 donorRow = static_cast<i32>(bars.size()) - 1;
    if (result.row == donorRow && (result.moving || result.ended)) {
        if (result.part == tools::BarPart::End && result.rescale) {
            // Shift on its end: over our clip, stretched.
            use.fit = edit::ClipFit::Stretch;
        } else if (result.part == tools::BarPart::Body || result.part == tools::BarPart::End) {
            use.fit = edit::ClipFit::AsIs;
            use.offset = static_cast<f32>(std::max(result.startMs, 0.0) / 1000.0);
        }
        use.byDefault = false;
        if (result.ended)
            Touched(ws);
    }
}

} // namespace whiteout::flakes
