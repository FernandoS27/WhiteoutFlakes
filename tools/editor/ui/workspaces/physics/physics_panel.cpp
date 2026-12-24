#include "ui/pick_lists.h"
#include "ui/text_layout.h"
#include "ui/workspaces/physics/physics_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_clip_read.h"
#include "edit/bake_status.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_modes.h"
#include "edit/physics_simulate.h"
#include "edit/timeline_state.h"
#include "imgui_ribbon.h"
#include "number_fields.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/physics/physics_create_tool.h"
#include "ui/workspaces/physics/physics_list_window.h"
#include "ui/workspaces/physics/physics_overlay.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = wem::geom;
namespace fit = edit::fit;

using physics_ui::T;
using physics_ui::Id;
using physics_ui::Note;
using physics_ui::StartKey;
using physics_ui::NodeName;
using physics_ui::Contains;
using physics_ui::CageKindKey;
using physics_ui::BakeIntoKey;
using physics_ui::BoneChecklist;
using physics_ui::LitButton;
using physics_ui::GlyphButton;
using physics_ui::TipOrRefusal;
using physics_ui::EnumCombo;
using physics_ui::kLabelWidth;
using physics_ui::kRangeKeys;
using physics_ui::kPivotKeys;
using physics_ui::RangeKey;
using physics_ui::PivotKey;

using Kind = edit::PhysicsPick::Kind;

} // namespace

PhysicsPanel::PhysicsPanel(UiContext& ctx, PhysicsListWindow& list, PhysicsOverlay& overlay, PhysicsRibbon& ribbon)
    : ctx_(ctx), list_(list), overlay_(overlay), ribbon_(ribbon), inspector_(ctx, list, ribbon, *this),
      rigPanel_(ctx, overlay, ribbon, inspector_), clothPanel_(ctx, overlay, ribbon, inspector_),
      testPanel_(ctx, ribbon, inspector_) {}

void PhysicsPanel::ShowTab(Tab tab) {
    // Rig has no tabs: the Ragdoll tab is Auto ragdoll's section, the rest
    // show as they are.
    if (tab == Tab::Ragdoll)
        rigPanel_.LightAuto(true);
    else if (tab == Tab::Clip || tab == Tab::Edit)
        wanted_ = tab;
}

void PhysicsPanel::ShowSetups() {
    ribbon_.OpenSetupsMenu();
}

bool PhysicsPanel::RagdollShowing() const {
    return rigPanel_.RagdollShowing();
}

void PhysicsPanel::ApplyRagdoll() {
    rigPanel_.ApplyRagdoll();
}

void PhysicsPanel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Physics || !session ||
        session->ModelIndex() >= session->Document().models.size())
        return;
    // Arming *Choose faces*, however it was armed, enters Cloth.
    edit::PhysicsViewOptions& view = session->PhysicsView();
    if (view.chooseFaces && !choosingSeen_ && view.mode != edit::PhysicsMode::Cloth)
        app.Edit().SetPhysicsMode(edit::PhysicsMode::Cloth);
    choosingSeen_ = view.chooseFaces;
    // What a change of mode puts down and picks up, however it changed
    // (`ModeChangeOf`); a tab of its own is no change.
    if (modeSession_ == session->Serial() && modeSeen_ != view.mode) {
        const edit::ModeChange change = edit::ModeChangeOf(modeSeen_, view.mode);
        if (change.toolDown)
            overlay_.Create().Disarm();
        if (change.clothDown) {
            if (view.chooseFaces) {
                view.chooseFaces = false;
                overlay_.Faces().Cancel();
            }
            clothPanel_.Leave(*session);
        }
        if (change.pickCloth)
            if (const std::optional<edit::PhysicsPick> cloth = edit::ClothPickOnEntry(
                    session->Document().models[session->ModelIndex()], session->PhysicsPicks()))
                session->PhysicsPicks().Set(*cloth);
    }
    modeSession_ = session->Serial();
    modeSeen_ = view.mode;
    // A tab asked for in a mode without it waits for none.
    if (view.mode != edit::PhysicsMode::Simulate)
        wanted_.reset();
    // Auto ragdoll's plan is drawn only while its section shows.
    if (view.mode != edit::PhysicsMode::Rig)
        rigPanel_.Leave();
    // The Nodes inspector's frame: the panels are never up together.
    if (ui::BeginSidePanel(app, Workspace::Physics, T("ribbon.mode.physics"))) {
        if (view.mode == edit::PhysicsMode::Simulate) {
            BuildSimulateTabs(*session);
        } else if (view.mode == edit::PhysicsMode::Cloth) {
            clothPanel_.Build(*session);
        } else if (view.mode == edit::PhysicsMode::Test) {
            testPanel_.Build(*session);
        } else {
            rigPanel_.Build(*session);
        }
    }
    ImGui::End();
}

// ---- Simulate ----------------------------------------------------------------

void PhysicsPanel::BuildSimulateTabs(edit::EditSession& session) {
    if (!ImGui::BeginTabBar("##simulatetabs"))
        return;
    const auto flags = [&](Tab tab) { return wanted_ == tab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None; };
    std::optional<Tab> showing;
    if (ImGui::BeginTabItem(Id("physics.tab.clip").c_str(), nullptr, flags(Tab::Clip))) {
        showing = Tab::Clip;
        BuildClipTab(session);
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem(Id("physics.tab.edit").c_str(), nullptr, flags(Tab::Edit))) {
        showing = Tab::Edit;
        BuildAtPlayhead(session);
        inspector_.BuildInspector(session);
        inspector_.BuildProblems(session);
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    if (showing == wanted_)
        wanted_.reset();
}

void PhysicsPanel::BuildClipCloths(edit::EditSession& session) {
    EditService& editor = ctx_.app.Edit();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<wem::Cloth>& cloths = document.models[model].physics.cloths;
    if (cloths.empty())
        return;
    ImGui::SeparatorText(T("physics.list.cloths"));
    // The recording, when it is of the document as it stands.
    const wem::BakeRun* run = editor.SimulateRecording();
    if (run != nullptr && run->inputs != wem::BakeInputs(document, session.Timeline().clip))
        run = nullptr;
    for (u32 i = 0; i < cloths.size(); ++i) {
        const wem::Cloth& cloth = cloths[i];
        ImGui::PushID(static_cast<i32>(cloth.id));
        if (!cloth.recipe) {
            // One read from a file plays live where it came from.
            Note("physics.clip.cloth.live");
            ImGui::PopID();
            continue;
        }
        wem::ClothBakeInto into = cloth.recipe->bakeInto;
        ImGui::SetNextItemWidth(-kLabelWidth);
        if (EnumCombo((cloth.recipe->name + "###bakeinto").c_str(), into, static_cast<u32>(wem::ClothBakeInto::Count),
                      &BakeIntoKey)) {
            wem::Cloth changed = cloth;
            changed.recipe->bakeInto = into;
            session.Commit(edit::SetCloth(document, model, changed));
        }
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.cloth.bake_into.tip"));
        if (into != wem::ClothBakeInto::Bones) {
            ImGui::PopID();
            continue;
        }
        // The prediction (§10.2): the bones fitted to the recording, nothing
        // written; over 2% of the cloth it turns amber and offers Full detail.
        u32 at = run != nullptr ? 0 : wem::kInvalidIndex;
        while (run != nullptr && at < run->cloths.size() && run->cloths[at] != cloth.id)
            ++at;
        if (run == nullptr || at >= run->cloths.size() || at >= run->clothBones.size()) {
            Note("physics.clip.cloth.no_run");
        } else if (run->clothBones[at].empty()) {
            ui::Warn(ui::kWarnAmber, T("physics.clip.cloth.no_bones"));
        } else {
            const f32 share = run->clothSize[at] > 0.0f ? run->clothFit[at] / run->clothSize[at] : 0.0f;
            char text[160];
            i18n::Format(text, sizeof(text), "physics.clip.cloth.predict",
                         static_cast<double>(run->clothFit[at]),
                         static_cast<double>(share * 100.0f));
            if (share <= 0.02f) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ui::WrappedText(text);
                ImGui::PopStyleColor();
                ImGui::PopID();
                continue;
            }
            ui::Warn(ui::kWarnAmber, text);
        }
        if (run != nullptr && at < run->cloths.size()) {
            if (ImGui::SmallButton(Id("physics.clip.cloth.use_full").c_str())) {
                wem::Cloth changed = cloth;
                changed.recipe->bakeInto = wem::ClothBakeInto::FullDetail;
                session.Commit(edit::SetCloth(document, model, changed));
            }
            if (ImGui::IsItemHovered())
                ui::Tooltip(T("physics.clip.cloth.use_full.tip"));
        }
        ImGui::PopID();
    }
}

/// The clip tab for one frame: the clip its sections show, and the ways they
/// write it.
struct PhysicsPanel::ClipTabFrame {
    edit::EditSession& session;
    const wem::ClipPhysics& draft;
    u32 c;
    const wem::Clip& clip;
    bool& editing;

    void Commit() const {
        session.Commit(edit::SetClipPhysics(session.Document(), session.ModelIndex(), c, draft));
    }
    /// After a widget: marks the tab held while it is, and says whether it let
    /// go having edited.
    bool Settled() const {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    }
    std::string Name(u32 of) const {
        const std::vector<wem::Clip>& clips = session.Document().clips;
        return of < clips.size() ? clips[of].name : std::string("?");
    }
    /// A radio button on a line of them: true when it takes the pick.
    bool Radio(const char* key, bool on) const {
        const bool pressed = ImGui::RadioButton(Id(key).c_str(), on);
        ImGui::SameLine();
        return pressed && !on;
    }
};

void PhysicsPanel::BuildClipTab(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 c = session.Timeline().clip;
    if (!edit::IsModelClip(document, model, c)) {
        ImGui::TextDisabled("%s", T("timeline.no_animation"));
        return;
    }
    const wem::Clip& clip = document.clips[c];
    if (clipDraftFor_ != c || !clipEditing_)
        clip_ = clip.physics.value_or(wem::ClipPhysics{});
    clipDraftFor_ = c;
    bool editing = false;
    const ClipTabFrame tab{session, clip_, c, clip, editing};

    BuildClipBake(tab);
    BuildClipCloths(session);

    ImGui::PushItemWidth(-kLabelWidth);
    const bool loops = BuildClipPlays(tab);
    BuildClipMatch(tab, loops);
    BuildClipAccuracy(tab);
    BuildClipWorld(tab);
    BuildClipMore(tab);
    ImGui::PopItemWidth();
    BuildClipResult(tab);
    clipEditing_ = editing;
}

// ---- The clip, its state and the Bake ▾ menu (§8.1) ----
void PhysicsPanel::BuildClipBake(const ClipTabFrame& tab) {
    EditService& editor = ctx_.app.Edit();
    edit::EditSession& session = tab.session;
    wem::Document& document = tab.session.Document();
    const u32 model = tab.session.ModelIndex();
    const u32 c = tab.c;
    const wem::Clip& clip = tab.clip;
    const bool baked = clip.physics && clip.physics->baked;
    const bool outOfDate = baked && !wem::BakeInDate(document, c);
    char title[160];
    std::snprintf(title, sizeof(title), "%s  %.2f s", clip.name.c_str(), static_cast<double>(clip.duration));
    ImGui::SeparatorText(title);
    if (editor.BakingIn(session.Serial())) {
        char text[64];
        std::snprintf(text, sizeof(text), T("physics.clip.state.baking"),
                      static_cast<int>(editor.BakeShareDone() * 100.0f));
        ImGui::ProgressBar(editor.BakeShareDone(), ImVec2(-ImGui::CalcTextSize(T("physics.bake.cancel")).x -
                                                              ImGui::GetStyle().FramePadding.x * 4.0f, 0.0f),
                           text);
        ImGui::SameLine();
        if (ImGui::Button(Id("physics.bake.cancel").c_str()))
            editor.CancelBake();
    } else {
        // Another document's bake holds the one worker.
        ImGui::BeginDisabled(editor.Baking());
        if (ImGui::Button(Id(baked ? "physics.bake.rebake" : "physics.bake.bake").c_str()))
            editor.StartBake({c});
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(T(editor.Baking() ? "physics.bake.refused.busy"
                                          : baked ? "physics.bake.rebake.tip" : "physics.bake.bake.tip"));
        ImGui::SameLine();
        if (ImGui::ArrowButton("##bakemenu", ImGuiDir_Down))
            ImGui::OpenPopup("##bakemenupopup");
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        if (outOfDate)
            ImGui::TextColored(ui::ErrorInk(), "%s",
                               T("physics.clip.state.out_of_date"));
        else
            ImGui::TextDisabled("%s", T(baked ? "physics.clip.state.baked" : "physics.clip.state.not_baked"));
    }
    if (ImGui::BeginPopup("##bakemenupopup")) {
        const std::vector<u32> setUp = edit::SetUpClips(document, model);
        char all[96];
        std::snprintf(all, sizeof(all), T("physics.bake.all"), static_cast<unsigned>(setUp.size()));
        if (ImGui::MenuItem(all, nullptr, false, !setUp.empty()))
            editor.StartBake(setUp);
        if (ImGui::BeginMenu(T("physics.bake.apply_to"), clip.physics.has_value())) {
            for (const u32 other : edit::ListTimelineClips(document, model).animations) {
                if (other == c)
                    continue;
                bool ticked = std::find(applyTo_.begin(), applyTo_.end(), other) != applyTo_.end();
                if (ImGui::Checkbox((tab.Name(other) + "##apply" + std::to_string(other)).c_str(), &ticked)) {
                    if (ticked)
                        applyTo_.push_back(other);
                    else
                        std::erase(applyTo_, other);
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem(T("physics.bake.apply"), nullptr, false, !applyTo_.empty())) {
                session.Commit(edit::ApplyClipPhysics(document, model, c, applyTo_));
                applyTo_.clear();
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem(T("physics.bake.unbake"), nullptr, false, baked))
            session.Commit(edit::UnbakeEdit(document, model, c));
        ImGui::EndPopup();
    } else {
        applyTo_.clear();
    }
    // What the last bake of this session did, or why it did not.
    const EditService::BakeStatus& last = editor.LastBake();
    const bool ours = last.session == session.Serial();
    if (ours && last.refused != nullptr) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ErrorInk());
        char said[512];
        std::snprintf(said, sizeof said, "%s %s", T(last.refused), last.error.c_str());
        ui::WrappedText(said);
        ImGui::PopStyleColor();
    } else if (ours && last.clips > 0) {
        // Wrapped: a longer catalog's line runs past the panel.
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        char text[192];
        i18n::Format(text, sizeof(text), "physics.bake.done", last.clips, last.nodes, last.keys,
                     static_cast<double>(last.maxError));
        ui::WrappedText(text);
        if (last.globalLoops > 0) {
            std::snprintf(text, sizeof(text), T("physics.bake.global_loops"), last.globalLoops);
            ui::WrappedText(text);
        }
        // Each cloth baked into its bones, and how near its bones came (§10.2).
        const wem::PhysicsSet& physics = document.models[model].physics;
        for (const wem::BakeReport::ClothLine& line : last.cloths) {
            const wem::Cloth* cloth = physics.cloth(line.cloth);
            i18n::Format(
                text, sizeof(text), "physics.bake.cloth_line",
                cloth && cloth->recipe ? cloth->recipe->name.c_str() : "?", line.bones,
                static_cast<double>(line.fit),
                static_cast<double>(line.size > 0.0f ? line.fit / line.size * 100.0f : 0.0f));
            ui::WrappedText(text);
        }
        ImGui::PopStyleColor();
    }
}

// ---- Plays (§7.1, §7.2, §7.4) ----
bool PhysicsPanel::BuildClipPlays(const ClipTabFrame& tab) {
    wem::Document& document = tab.session.Document();
    const u32 model = tab.session.ModelIndex();
    const u32 c = tab.c;
    const wem::Clip& clip = tab.clip;
    ImGui::SeparatorText(T("physics.clip.plays"));
    using Plays = wem::BakePlays;
    if (tab.Radio("physics.clip.plays.from_clip", clip_.plays == Plays::FromClip)) {
        clip_.plays = Plays::FromClip;
        tab.Commit();
    }
    if (tab.Radio("physics.clip.plays.loops", clip_.plays == Plays::Loops)) {
        clip_.plays = Plays::Loops;
        tab.Commit();
    }
    if (tab.Radio("physics.clip.plays.once", clip_.plays == Plays::Once)) {
        clip_.plays = Plays::Once;
        tab.Commit();
    }
    ImGui::NewLine();
    const bool loops = wem::BakeLoops(clip);
    if (clip_.plays == Plays::FromClip)
        ImGui::TextDisabled("%s", T(loops ? "physics.clip.plays.resolved_loops" : "physics.clip.plays.resolved_once"));
    // Comes from: what runs before frame 0, as it resolves now.
    const wem::BakeLeadIn from = wem::BakeComesFrom(document, c);
    std::string lead;
    if (from.kind == wem::BakeFrom::Itself) {
        lead = T("physics.clip.from.itself");
    } else if (from.kind == wem::BakeFrom::FirstFrame) {
        lead = T("physics.clip.first_frame");
    } else {
        bool cycle = false;
        for (const u32 link : wem::BakeChain(document, c, &cycle))
            lead += (lead.empty() ? "" : " \xE2\x86\x92 ") + tab.Name(link);
        if (cycle)
            lead += std::string(" ") + T("physics.clip.cycle");
    }
    const std::string fromLabel = clip_.comesFrom == wem::BakeFrom::Auto
                                      ? std::string(T("physics.clip.auto")) + " (" + lead + ")"
                                  : clip_.comesFrom == wem::BakeFrom::Itself     ? std::string(T("physics.clip.from.itself"))
                                  : clip_.comesFrom == wem::BakeFrom::FirstFrame ? std::string(T("physics.clip.first_frame"))
                                                                                  : clip_.comesFromClip;
    const std::vector<u32> animations = edit::ListTimelineClips(document, model).animations;
    if (ui::SearchCombo combo(Id("physics.clip.comes_from").c_str(), fromLabel.c_str(), animations.size()); combo) {
        if (combo.Row(T("physics.clip.auto"), clip_.comesFrom == wem::BakeFrom::Auto)) {
            clip_.comesFrom = wem::BakeFrom::Auto;
            tab.Commit();
        }
        if (combo.Row(T("physics.clip.from.itself"), clip_.comesFrom == wem::BakeFrom::Itself)) {
            clip_.comesFrom = wem::BakeFrom::Itself;
            tab.Commit();
        }
        if (combo.Row(T("physics.clip.first_frame"), clip_.comesFrom == wem::BakeFrom::FirstFrame)) {
            clip_.comesFrom = wem::BakeFrom::FirstFrame;
            tab.Commit();
        }
        ImGui::Separator();
        for (const u32 other : animations)
            if (other != c &&
                combo.Row((tab.Name(other) + "##from" + std::to_string(other)).c_str(),
                          clip_.comesFrom == wem::BakeFrom::Clip && clip_.comesFromClip == tab.Name(other))) {
                clip_.comesFrom = wem::BakeFrom::Clip;
                clip_.comesFromClip = tab.Name(other);
                tab.Commit();
            }
    }
    i32 preheat = clip_.preheat;
    if (ui::SliderInt(Id("physics.clip.preheat").c_str(), &preheat, 0, 20, "%d", ImGuiSliderFlags_AlwaysClamp)) {
        clip_.preheat = static_cast<u8>(preheat);
    }
    if (tab.Settled())
        tab.Commit();
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.clip.preheat.tip"));
    if (!loops) {
        const u32 to = wem::BakeGoesTo(document, c);
        const std::string toLabel =
            clip_.goesTo == wem::BakeTo::Auto
                ? std::string(T("physics.clip.auto")) + " (" +
                      (to != wem::kInvalidIndex ? tab.Name(to) : std::string(T("physics.clip.to.nothing"))) + ")"
            : clip_.goesTo == wem::BakeTo::Nothing ? std::string(T("physics.clip.to.nothing"))
                                                   : clip_.goesToClip;
        if (ui::SearchCombo combo(Id("physics.clip.goes_to").c_str(), toLabel.c_str(), animations.size()); combo) {
            if (combo.Row(T("physics.clip.auto"), clip_.goesTo == wem::BakeTo::Auto)) {
                clip_.goesTo = wem::BakeTo::Auto;
                tab.Commit();
            }
            if (combo.Row(T("physics.clip.to.nothing"), clip_.goesTo == wem::BakeTo::Nothing)) {
                clip_.goesTo = wem::BakeTo::Nothing;
                tab.Commit();
            }
            ImGui::Separator();
            for (const u32 other : animations)
                if (other != c && combo.Row((tab.Name(other) + "##to" + std::to_string(other)).c_str(),
                                            clip_.goesTo == wem::BakeTo::Clip && clip_.goesToClip == tab.Name(other))) {
                    clip_.goesTo = wem::BakeTo::Clip;
                    clip_.goesToClip = tab.Name(other);
                    tab.Commit();
                }
        }
    }
    return loops;
}

// ---- Match (§7.3): a loop's seam, or a once-played clip's end ----
void PhysicsPanel::BuildClipMatch(const ClipTabFrame& tab, bool loops) {
    const wem::Clip& clip = tab.clip;
    ImGui::SeparatorText(T("physics.clip.match"));
    const std::pair<wem::LoopMatch, const char*> kMatches[] = {{wem::LoopMatch::Crossfade, "physics.clip.match.crossfade"},
                                                                {wem::LoopMatch::Offset, "physics.clip.match.offset"},
                                                                {wem::LoopMatch::Off, "physics.clip.match.off"}};
    for (const auto& [match, key] : kMatches)
        if (tab.Radio(key, clip_.match == match)) {
            clip_.match = match;
            tab.Commit();
        }
    ImGui::NewLine();
    if (clip_.match != wem::LoopMatch::Off) {
        if (loops) {
            const std::pair<wem::MatchWhere, const char*> kWheres[] = {{wem::MatchWhere::End, "physics.clip.where.end"},
                                                                        {wem::MatchWhere::Start, "physics.clip.where.start"},
                                                                        {wem::MatchWhere::Both, "physics.clip.where.both"}};
            for (const auto& [where, key] : kWheres)
                if (tab.Radio(key, clip_.where == where)) {
                    clip_.where = where;
                    tab.Commit();
                }
            ImGui::NewLine();
        }
        f32 window = clip_.window * 100.0f;
        char format[48];
        std::snprintf(format, sizeof(format), "%%.0f %%%%  (%.2f s)", static_cast<double>(clip_.window * clip.duration));
        if (ui::SliderFloat(Id("physics.clip.window").c_str(), &window, 5.0f, 50.0f, format))
            clip_.window = window / 100.0f;
        if (tab.Settled())
            tab.Commit();
        const std::pair<wem::MatchEase, const char*> kEases[] = {{wem::MatchEase::Smooth, "physics.clip.ease.smooth"},
                                                                  {wem::MatchEase::Linear, "physics.clip.ease.linear"},
                                                                  {wem::MatchEase::EaseIn, "physics.clip.ease.in"},
                                                                  {wem::MatchEase::EaseOut, "physics.clip.ease.out"}};
        const char* easeKey = "physics.clip.ease.custom";
        for (const auto& [ease, key] : kEases)
            if (clip_.ease == ease)
                easeKey = key;
        if (ImGui::BeginCombo(Id("physics.clip.ease").c_str(), T(easeKey))) {
            for (const auto& [ease, key] : kEases)
                if (ImGui::Selectable(T(key), clip_.ease == ease)) {
                    clip_.ease = ease;
                    tab.Commit();
                }
            ImGui::EndCombo();
        }
    }
}

// ---- Accuracy (§8.3) ----
void PhysicsPanel::BuildClipAccuracy(const ClipTabFrame& tab) {
    ImGui::SeparatorText(T("physics.clip.accuracy"));
    const std::pair<f32, const char*> kAccuracies[] = {{0.005f, "physics.clip.accuracy.draft"},
                                                        {0.001f, "physics.clip.accuracy.normal"},
                                                        {0.0002f, "physics.clip.accuracy.high"},
                                                        {0.0f, "physics.clip.accuracy.every"}};
    for (const auto& [tolerance, key] : kAccuracies)
        if (tab.Radio(key, std::abs(clip_.tolerance - tolerance) < 1e-7f)) {
            clip_.tolerance = tolerance;
            tab.Commit();
        }
    ImGui::NewLine();
    if (clip_.tolerance > 0.0f) {
        char text[96];
        std::snprintf(text, sizeof(text), T("physics.clip.accuracy.share"), static_cast<double>(clip_.tolerance * 100.0f));
        ImGui::TextDisabled("%s", text);
    }
}

// ---- World (§4.7, §4.8) ----
void PhysicsPanel::BuildClipWorld(const ClipTabFrame& tab) {
    edit::EditSession& session = tab.session;
    wem::Document& document = tab.session.Document();
    const u32 model = tab.session.ModelIndex();
    const u32 c = tab.c;
    const wem::Clip& clip = tab.clip;
    ImGui::SeparatorText(T("physics.sim.world"));
    const std::pair<wem::BakeFloor, const char*> kFloors[] = {{wem::BakeFloor::Grid, "physics.clip.floor.grid"},
                                                               {wem::BakeFloor::Off, "physics.clip.floor.off"},
                                                               {wem::BakeFloor::FollowsRoot, "physics.clip.floor.follows"}};
    for (const auto& [floor, key] : kFloors)
        if (tab.Radio(key, clip_.floor == floor)) {
            clip_.floor = floor;
            tab.Commit();
        }
    ImGui::NewLine();
    char travel[96];
    std::snprintf(travel, sizeof(travel), T("physics.clip.travel"), static_cast<double>(wem::ClipMoveSpeed(clip)));
    if (ImGui::Checkbox((std::string(travel) + "###physics.clip.travel").c_str(), &clip_.travel))
        tab.Commit();
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.clip.travel.tip"));
    std::optional<usize> removed;
    for (usize w = 0; w < clip_.world.size(); ++w) {
        wem::BakeWorldForce& force = clip_.world[w];
        const bool wind = force.kind == wem::BakeWorldForce::Kind::Wind;
        ImGui::PushID(static_cast<int>(w));
        char heading[64];
        std::snprintf(heading, sizeof(heading), "%s %u", T(wind ? "physics.test.wind" : "physics.test.blast"),
                      static_cast<unsigned>(w + 1));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(heading);
        ImGui::SameLine();
        if (ImGui::SmallButton("x"))
            removed = w;
        const auto seconds = [&](const char* key, f32& value) {
            ui::DragFloat(Id(key).c_str(), &value, 0.01f, 0.0f, clip.duration, "%.2f s");
            if (tab.Settled())
                tab.Commit();
        };
        seconds("physics.clip.force.start", force.start);
        if (wind) {
            seconds("physics.clip.force.end", force.end);
            seconds("physics.clip.force.ramp_in", force.rampIn);
            seconds("physics.clip.force.ramp_out", force.rampOut);
        }
        ui::DragFloat(Id(wind ? "physics.test.wind_strength" : "physics.test.blast_strength").c_str(),
                      &force.strength, 0.01f, 0.0f, 100.0f, "%.2f g");
        if (tab.Settled())
            tab.Commit();
        if (wind) {
            ui::DragFloat(Id("physics.test.wind_heading").c_str(), &force.heading, 1.0f, -360.0f, 360.0f, "%.0f\xC2\xB0");
            if (tab.Settled())
                tab.Commit();
            ui::DragFloat(Id("physics.test.wind_rise").c_str(), &force.rise, 1.0f, -90.0f, 90.0f, "%.0f\xC2\xB0");
            if (tab.Settled())
                tab.Commit();
            ui::DragFloat(Id("physics.test.gusts").c_str(), &force.gusts, 0.01f, 0.0f, 1.0f, "%.2f");
            if (tab.Settled())
                tab.Commit();
            ui::DragFloat(Id("physics.test.gust_speed").c_str(), &force.gustSpeed, 0.05f, 0.0f, 10.0f, "%.2f");
            if (tab.Settled())
                tab.Commit();
        } else {
            ui::DragFloat(Id("physics.test.blast_radius").c_str(), &force.radius, 0.01f, 0.01f, 20.0f, "%.2f");
            if (tab.Settled())
                tab.Commit();
            ui::DragFloat(Id("physics.test.blast_height").c_str(), &force.height, 0.01f, 0.0f, 2.0f, "%.2f");
            if (tab.Settled())
                tab.Commit();
        }
        // The World channel it pushes on, never none.
        u32 world = 0;
        while (world + 1 < edit::kWorldChannels && (force.channels & (1u << (edit::kFirstWorldChannel + world))) == 0)
            ++world;
        if (ImGui::BeginCombo(Id(wind ? "physics.test.wind_channel" : "physics.test.blast_channel").c_str(),
                              T(edit::WorldChannelKey(world)))) {
            for (u32 index = 0; index < edit::kWorldChannels; ++index)
                if (ImGui::Selectable(Id(edit::WorldChannelKey(index)).c_str(), index == world)) {
                    force.channels = 1u << (edit::kFirstWorldChannel + index);
                    tab.Commit();
                }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    if (removed) {
        clip_.world.erase(clip_.world.begin() + static_cast<std::ptrdiff_t>(*removed));
        tab.Commit();
    }
    const u32 playhead = static_cast<u32>(std::max(session.PhysicsView().sim.ms, 0));
    if (ImGui::Button(Id("physics.sim.menu.add_wind").c_str()))
        session.Commit(edit::SpanEdit(document, model, {c}, [&] {
            edit::AddWorldForce(document, c, wem::BakeWorldForce::Kind::Wind, playhead);
        }, false));
    ImGui::SameLine();
    if (ImGui::Button(Id("physics.sim.menu.add_blast").c_str()))
        session.Commit(edit::SpanEdit(document, model, {c}, [&] {
            edit::AddWorldForce(document, c, wem::BakeWorldForce::Kind::Blast, playhead);
        }, false));
}

// ---- More: the rates and the measure (§8.3) ----
void PhysicsPanel::BuildClipMore(const ClipTabFrame& tab) {
    if (ImGui::TreeNode(T("physics.clip.more"))) {
        const auto rate = [&](const char* key, u8& value, std::initializer_list<u8> choices) {
            if (ImGui::BeginCombo(Id(key).c_str(), std::to_string(value).c_str())) {
                for (const u8 choice : choices)
                    if (ImGui::Selectable(std::to_string(choice).c_str(), choice == value) && choice != value) {
                        value = choice;
                        tab.Commit();
                    }
                ImGui::EndCombo();
            }
        };
        rate("physics.clip.step_rate", clip_.stepRate, {60, 120, 240});
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.clip.step_rate.tip"));
        rate("physics.clip.key_rate", clip_.keyRate, {60, 30, 15});
        if (ImGui::Checkbox(Id("physics.clip.mesh_measure").c_str(), &clip_.meshMeasure))
            tab.Commit();
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.clip.mesh_measure.tip"));
        ImGui::TreePop();
    }
}

// ---- Result (§7.5, §8.3) ----
void PhysicsPanel::BuildClipResult(const ClipTabFrame& tab) {
    const wem::Clip& clip = tab.clip;
    // Asked again: Unbake above may have taken the record this frame.
    if (clip.physics && clip.physics->baked) {
        const wem::PhysicsBake& record = *clip.physics->baked;
        ImGui::SeparatorText(T("physics.clip.result"));
        if (!record.settling.empty()) {
            std::string settling;
            for (const f32 turn : record.settling) {
                char part[24];
                std::snprintf(part, sizeof(part), "%.1f\xC2\xB0", static_cast<double>(turn));
                settling += (settling.empty() ? "" : " \xC2\xB7 ") + std::string(part);
            }
            ImGui::TextDisabled("%s  %s", T("physics.clip.settling"), settling.c_str());
        }
        char text[160];
        i18n::Format(text, sizeof(text), "physics.clip.seam_change",
                     static_cast<double>(record.seamBefore), static_cast<double>(record.seamAfter));
        ImGui::TextDisabled("%s", text);
        i18n::Format(text, sizeof(text), "physics.clip.written", record.nodes, record.keys,
                     static_cast<double>(record.maxError));
        ImGui::TextDisabled("%s", text);
    }
}

void PhysicsPanel::BuildAtPlayhead(edit::EditSession& session) {
    const edit::PhysicsPick* primary = session.PhysicsPicks().Primary();
    const wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const u32 clip = session.Timeline().clip;
    if (primary == nullptr || !edit::IsModelClip(document, m, clip))
        return;
    EditService& editor = ctx_.app.Edit();
    edit::SwitchRow row;
    if (primary->kind == edit::PhysicsPick::Kind::Body) {
        const auto body = std::find_if(model.physics.bodies.begin(), model.physics.bodies.end(),
                                       [&](const wem::PhysicsBody& b) { return b.id == primary->id; });
        const std::span<const wem::BodySwitch> states = editor.SimulateSwitches();
        const usize index = static_cast<usize>(body - model.physics.bodies.begin());
        if (body == model.physics.bodies.end() || index >= states.size())
            return;
        // Dynamic: its ragdoll is dropped here; Follows: its State (§5.6).
        ImGui::SeparatorText(T("physics.sim.at_playhead"));
        ui::WrappedText(T(edit::SwitchWhyKey(states[index])));
        if (states[index].returning()) {
            char text[96];
            std::snprintf(text, sizeof(text), T("physics.sim.returning"),
                          static_cast<int>(std::lround(states[index].blend * 100.0f)));
            ImGui::TextDisabled("%s", text);
        }
        row = {edit::SwitchRow::Kind::Body, primary->id};
    } else if (primary->kind == edit::PhysicsPick::Kind::Rig) {
        u32 index = 0;
        while (index < model.physics.rigs.size() && model.physics.rigs[index].id != primary->id)
            ++index;
        if (index >= model.physics.rigs.size())
            return;
        const wem::SwitchReader reader(document, m, clip, wem::SwitchScope::Simulate);
        const f32 at = static_cast<f32>(std::max(session.PhysicsView().sim.ms, 0)) / 1000.0f;
        ImGui::SeparatorText(T("physics.sim.at_playhead"));
        ui::WrappedText(reader.dropped(index, at) ? T(edit::RigWhyKey(reader.keysRig(index)))
                                                  : T("physics.sim.why.rig_held"));
        row = {edit::SwitchRow::Kind::Rig, primary->id};
    } else {
        return;
    }
    // This clip's switches, as times: a click takes the playhead there.
    bool keyed = false;
    const std::vector<edit::KeyedSpan> spans = edit::KeyedSpans(document, m, clip, row, &keyed);
    if (!keyed)
        return;
    ImGui::TextDisabled("%s", T("physics.sim.keys"));
    for (const edit::KeyedSpan& span : spans) {
        char label[64];
        std::snprintf(label, sizeof(label), "%.3f - %.3f s##span%u", span.startMs / 1000.0, span.endMs / 1000.0,
                      span.startMs);
        if (ImGui::Selectable(label))
            editor.SeekSimulate(static_cast<i32>(span.startMs));
    }
}

} // namespace whiteout::flakes
