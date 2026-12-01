// The Merge Options window's Animations tab (EDIT_MODE_SCENE_MERGER_DESIGN.md
// §9.4): one row per use of a donor clip — new, into one of ours, or left
// behind; stretched or as is; reversed; mirrored — the loops it brings, and the
// selected row's timing drawn as bars.

#include "ui/workspaces/workshop/scene_merge/scene_merge_window.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "imgui_palette.h"
#include "imgui_theme.h"
#include "ui/ui_context.h"
#include "ui/workspaces/workshop/merge_window_common.h"

#include <whiteout/models/wem/anim/track_read.h>

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <set>
#include <string>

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

void SceneMergeWindow::BuildAnimations(edit::EditSession& session, WorkshopState& ws) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const wem::Document& donor = *ws.mergeOptions.donor.document;
    const wem::Document& ours = session.Document();
    const u32 model = session.ModelIndex();
    const f32 dpi = ImGuiDpiScale();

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
    if (ImGui::Button(T("merge.anims.all_new"))) {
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

    const f32 strip = 3.0f * 22.0f * dpi + 24.0f * dpi;
    constexpr ImGuiTableFlags kTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
    i32 duplicate = -1;
    i32 removeUse = -1;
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
        for (u32 u = 0; u < plan.clips.size(); ++u) {
            edit::MergeClipUse& use = plan.clips[u];
            if (use.donorClip >= donor.clips.size())
                continue;
            const wem::Clip& from = donor.clips[use.donorClip];
            ImGui::PushID(static_cast<int>(u));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const bool chosen = use_ == static_cast<i32>(u);
            if (ImGui::Selectable(from.name.c_str(), chosen, ImGuiSelectableFlags_AllowOverlap) && !chosen) {
                use_ = static_cast<i32>(u);
                strip_ = {}; // framed again on the row's own clips
            }
            if (ImGui::BeginPopupContextItem("##row")) {
                if (ImGui::MenuItem(T("merge.anims.duplicate")))
                    duplicate = static_cast<i32>(u);
                u32 uses = 0;
                for (const edit::MergeClipUse& other : plan.clips)
                    uses += other.donorClip == use.donorClip;
                if (ImGui::MenuItem(T("merge.anims.remove_row"), nullptr, false, uses > 1))
                    removeUse = static_cast<i32>(u);
                ImGui::EndPopup();
            }
            ImGui::TableNextColumn();
            ImGui::Text("%.2f s", static_cast<double>(from.duration));

            // Becomes: new, left behind, or into one of ours.
            ImGui::TableNextColumn();
            const char* becomes = use.becomes == edit::ClipBecomes::New    ? T("merge.anims.new")
                                  : use.becomes == edit::ClipBecomes::Skip ? T("merge.anims.skip")
                                                                           : use.into.c_str();
            char shown[160];
            if (use.becomes == edit::ClipBecomes::Into)
                std::snprintf(shown, sizeof(shown), "\xe2\x86\x92 %s", becomes); // → Death
            else
                std::snprintf(shown, sizeof(shown), "%s", becomes);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##becomes", shown, ImGuiComboFlags_HeightLarge)) {
                if (ImGui::Selectable(T("merge.anims.new"), use.becomes == edit::ClipBecomes::New)) {
                    use.becomes = edit::ClipBecomes::New;
                    use.name = FreeName(ours, model, plan, u, use.name.empty() ? from.name : use.name);
                    use.byDefault = false;
                    Touched(ws);
                }
                if (ImGui::Selectable(T("merge.anims.skip"), use.becomes == edit::ClipBecomes::Skip)) {
                    use.becomes = edit::ClipBecomes::Skip;
                    use.byDefault = false;
                    Touched(ws);
                }
                ImGui::SeparatorText(T("merge.anims.into_ours"));
                for (u32 c = 0; c < ours.clips.size(); ++c) {
                    const wem::Clip& clip = ours.clips[c];
                    if (!IsAnimation(clip, model))
                        continue;
                    ImGui::PushID(static_cast<int>(c));
                    const bool current = use.becomes == edit::ClipBecomes::Into && use.into == clip.name;
                    if (ImGui::Selectable(clip.name.c_str(), current) && !current) {
                        use.becomes = edit::ClipBecomes::Into;
                        use.into = clip.name;
                        use.byDefault = false;
                        Touched(ws);
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            Tip("merge.anims.becomes.tip");

            // Fit, for an Into.
            ImGui::TableNextColumn();
            if (use.becomes == edit::ClipBecomes::Into) {
                int fit = use.fit == edit::ClipFit::Stretch ? 0 : 1;
                const char* fits[] = {T("merge.anims.fit.stretch"), T("merge.anims.fit.as_is")};
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::Combo("##fit", &fit, fits, 2)) {
                    use.fit = fit == 0 ? edit::ClipFit::Stretch : edit::ClipFit::AsIs;
                    use.byDefault = false;
                    Touched(ws);
                }
                Tip("merge.anims.fit.tip");
                if (use.fit == edit::ClipFit::AsIs) {
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat("##offset", &use.offset, 0.01f, 0.0f, 600.0f, "+%.2f s")) {
                        use.byDefault = false;
                        Touched(ws);
                    }
                    Tip("merge.anims.offset.tip");
                }
            }

            ImGui::TableNextColumn();
            if (use.becomes != edit::ClipBecomes::Skip) {
                if (ImGui::Checkbox("##reverse", &use.reverse)) {
                    use.byDefault = false;
                    Touched(ws);
                }
                Tip("merge.anims.reverse.tip");
            }

            ImGui::TableNextColumn();
            if (use.becomes != edit::ClipBecomes::Skip) {
                if (ImGui::Checkbox("##mirror", &use.mirror)) {
                    use.byDefault = false;
                    Touched(ws);
                }
                Tip("merge.anims.mirror.tip");
                if (use.mirror) {
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::BeginCombo("##axis", AxisName(use.axis), ImGuiComboFlags_NoArrowButton)) {
                        for (const wem::skinning::MirrorAxis axis :
                             {wem::skinning::MirrorAxis::X, wem::skinning::MirrorAxis::Y, wem::skinning::MirrorAxis::Z})
                            if (ImGui::Selectable(AxisName(axis), use.axis == axis) && use.axis != axis) {
                                use.axis = axis;
                                use.byDefault = false;
                                Touched(ws);
                            }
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

        // The global loops: brought as loops of ours, or left.
        bool header = false;
        for (u32 c = 0; c < donor.clips.size() && c < plan.loops.size(); ++c) {
            const wem::Clip& clip = donor.clips[c];
            if (clip.model != ws.mergeOptions.donor.model || !wem::IsGlobalLoop(clip))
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
        ImGui::EndTable();
    }
    if (duplicate >= 0) {
        edit::MergeClipUse copy = plan.clips[static_cast<u32>(duplicate)];
        copy.becomes = edit::ClipBecomes::New;
        copy.byDefault = false;
        copy.name = FreeName(ours, model, plan, ~0u, copy.name.empty() ? donor.clips[copy.donorClip].name : copy.name);
        plan.clips.insert(plan.clips.begin() + duplicate + 1, copy);
        use_ = duplicate + 1;
        Touched(ws);
    }
    if (removeUse >= 0) {
        plan.clips.erase(plan.clips.begin() + removeUse);
        use_ = -1;
        Touched(ws);
    }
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
