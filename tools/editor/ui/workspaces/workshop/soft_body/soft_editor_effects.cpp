// The Soft Body panel's effects: the list, the one chosen and what it does.

#include "ui/workspaces/workshop/soft_body/soft_editor.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_sample.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/physics_problems.h"
#include "edit/physics_simulate.h"
#include "edit/scene_edits.h"
#include "edit/soft_edits.h"
#include "edit/soft_state.h"
#include "imgui_ribbon.h"
#include "ui/button_grid.h"
#include "ui/form_kit.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/soft_body/soft_overlay.h"
#include "ui/workspaces/workshop/soft_body/soft_widgets.h"
#include "ui/workspaces/workshop/tool_foot.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <whiteout/models/wem/physics/soft_step.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;
using form_kit::Id;
using form_kit::NoteText;
using form_kit::Tip;
using soft_ui::KeyOf;
using soft_ui::NameTaken;

/// The kinds, in the order *Add* lists them.
constexpr wem::SoftEffectKind kAddable[] = {wem::SoftEffectKind::Inflate, wem::SoftEffectKind::Bulge,
                                            wem::SoftEffectKind::Jiggle,  wem::SoftEffectKind::Wobble,
                                            wem::SoftEffectKind::Blobify, wem::SoftEffectKind::Drip,
                                            wem::SoftEffectKind::SquashStretch,
                                            wem::SoftEffectKind::Melt,    wem::SoftEffectKind::Ripple};

} // namespace

bool SoftEditor::BuildEffects(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const u32 modelIndex = session.ModelIndex();
    const wem::Document& document = session.Document();
    const wem::SoftBody& body = *document.models[modelIndex].physics.softBody(soft.body);
    if (soft.effect != 0 && body.effect(soft.effect) == nullptr) {
        soft.effect = 0;
        soft.placing = false;
    }
    char title[96];
    std::snprintf(title, sizeof title, T("soft.effects.title"), static_cast<unsigned>(body.effects.size()));
    // The ribbon's *Add effect* opens its menu here: folded, the header opens for it.
    if (soft.adding)
        ImGui::SetNextItemOpen(true);
    if (!ui::Section("soft.effects.title", ui::Icon::Effects, true, title))
        return false;
    const bool clipped = edit::IsModelClip(document, modelIndex, soft.clip);

    if (ui::KeyButton("soft.effect.add", ui::Icon::Effects) || soft.adding)
        ImGui::OpenPopup("##softaddeffect");
    soft.adding = false;
    Tip("soft.effect.add.tip");
    // §8.10: one click for a body's effects and where they act.
    if (ui::FlowButton("soft.quick", ui::Icon::Auto))
        ImGui::OpenPopup("##softquick");
    Tip("soft.quick.tip");
    edit::SoftQuickStart quick = edit::SoftQuickStart::Count;
    if (ImGui::BeginPopup("##softquick")) {
        for (u8 q = 0; q < static_cast<u8>(edit::SoftQuickStart::Count); ++q)
            if (ImGui::MenuItem(T(edit::SoftQuickStartKey(static_cast<edit::SoftQuickStart>(q)))))
                quick = static_cast<edit::SoftQuickStart>(q);
        ImGui::EndPopup();
    }
    if (quick != edit::SoftQuickStart::Count) {
        session.Settle();
        edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
        edit::SoftQuickReport report;
        if (session.Commit(edit::SoftQuickStartEdit(session.Document(), modelIndex, session.Profile(), soft.body, quick,
                                                    &report))) {
            char line[256];
            i18n::Format(line, sizeof line, "soft.quick.done", T(edit::SoftQuickStartKey(quick)),
                         report.effects, report.clips);
            soft.status.Done(line);
            SayUnbaked(report.unbaked);
            // Where it placed them, played.
            if (const u32 clip = edit::SoftClipToShow(session.Document(), modelIndex, soft.body, soft.clip);
                clip != soft.clip) {
                soft.clip = clip;
                soft.ms = 0;
            }
            Play(session);
        }
        return true;
    }
    wem::SoftEffectKind add = wem::SoftEffectKind::Count;
    if (ImGui::BeginPopup("##softaddeffect")) {
        for (const wem::SoftEffectKind kind : kAddable) {
            // One model for the body: it has one Jiggle. One mesh of strands: one Drip.
            const bool jiggles = kind == wem::SoftEffectKind::Jiggle && edit::SoftJiggleOf(body) != nullptr;
            const bool drips = kind == wem::SoftEffectKind::Drip && edit::SoftDripOf(body) != nullptr;
            if (ImGui::MenuItem(T(edit::SoftEffectKey(kind)), nullptr, false, !jiggles && !drips))
                add = kind;
            if (jiggles || drips)
                Tip(jiggles ? "soft.jiggle.one" : "soft.drip.one");
        }
        ImGui::EndPopup();
    }
    if (add != wem::SoftEffectKind::Count) {
        // Placed over the animation the strip is on, so it shows at once: one
        // undo step with the effect. At rest nothing acts, so the strip goes
        // to an animation first.
        session.Settle();
        if (!clipped)
            soft.clip = edit::SoftClipToShow(document, modelIndex, soft.body, soft.clip);
        const bool placed = edit::IsModelClip(document, modelIndex, soft.clip);
        session.BeginGroup(T("soft.effect.add"));
        u32 made = 0, unbaked = 0;
        edit::SoftDripReport strands;
        // A Drip comes with its strands: bones and a mesh.
        const bool added =
            add == wem::SoftEffectKind::Drip
                ? session.Commit(edit::AddSoftDrip(session.Document(), modelIndex, session.Profile(), soft.body,
                                                   &made, &strands))
                : session.Commit(
                      edit::AddSoftEffect(session.Document(), modelIndex, soft.body, add, &made, {}, &unbaked));
        if (added)
            SayUnbaked(unbaked);
        if (added && add == wem::SoftEffectKind::Drip) {
            char line[160];
            i18n::Format(line, sizeof line, "soft.drip.count", strands.strands, strands.bones);
            soft.status.Done(line);
            SayUnbaked(strands.unbaked);
        }
        // A Jiggle is on in every animation as it is added: it needs no span.
        if (added && placed && add != wem::SoftEffectKind::Jiggle) {
            const wem::SoftSpan whole{0.0f, session.Document().clips[soft.clip].duration, 0.0f, 0.0f};
            session.Commit(edit::SetSoftSpansIn(session.Document(), modelIndex, {soft.clip}, soft.body, made,
                                                {&whole, 1}));
        }
        session.EndGroup();
        if (made != 0)
            soft.effect = made;
        if (added)
            Play(session);
        return true;
    }
    if (body.effects.empty()) {
        NoteText(T("soft.effects.none"));
        return false;
    }

    // The animations that place each: counted when the document moves.
    if (const u64 key = KeyOf(session, body.id); placedFor_ != key || placedIn_.size() != body.effects.size()) {
        placedFor_ = key;
        placedIn_.assign(body.effects.size(), 0);
        const std::vector<u32> clips = edit::SoftClips(document, modelIndex);
        for (usize e = 0; e < body.effects.size(); ++e)
            for (const u32 clip : clips)
                if (!wem::SoftSpansOf(document, modelIndex, clip, body.id, body.effects[e].id).empty())
                    ++placedIn_[e];
    }
    const auto placeOf = [&](u32 id) {
        const auto at = std::find_if(body.effects.begin(), body.effects.end(),
                                     [id](const wem::SoftEffect& effect) { return effect.id == id; });
        return at == body.effects.end() ? wem::kInvalidIndex : static_cast<u32>(at - body.effects.begin());
    };
    effectPicks_.Follow(placeOf(soft.effect), body.effects.size(), (session.Serial() << 32) | body.id);
    const auto follow = [&] {
        const u32 primary = effectPicks_.Primary();
        soft.effect = primary < body.effects.size() ? body.effects[primary].id : 0;
        soft.placing = false;
    };
    std::vector<u32> removed;
    std::optional<std::string> renamed;
    u32 renamedId = 0;
    // The row moved in the order, and the place it takes.
    std::optional<std::pair<u32, u32>> moved;
    effectTicks_.Begin();
    effectNames_.Begin();
    for (u32 e = 0; e < body.effects.size(); ++e) {
        const wem::SoftEffect& effect = body.effects[e];
        ImGui::PushID(static_cast<int>(effect.id));
        effectTicks_.Tick("##on", effect.id, effect.enabled);
        Tip("soft.effect.on.tip");
        ImGui::SameLine();
        if (effectNames_.Renaming(effect.id)) {
            if (std::optional<std::string> name = effectNames_.Field(0.0f, [&](const std::string& typed) {
                    return NameTaken(body.effects, effect.id, typed) ? "field.name.taken" : nullptr;
                })) {
                renamed = std::move(name);
                renamedId = effect.id;
            }
            ImGui::PopID();
            continue;
        }
        // Its name, then where it acts.
        char where[96];
        if (placedIn_[e] > 0)
            std::snprintf(where, sizeof where, T("soft.effect.where.count"), placedIn_[e]);
        else
            std::snprintf(where, sizeof where, "%s",
                          T(effect.everywhere ? "soft.effect.where.every" : "soft.effect.where.none"));
        const f32 right = ImGui::GetContentRegionAvail().x;
        const bool shown = effectPicks_.Has(e);
        if (ui::PickRow(effect.name.c_str(), shown, 0,
                        ImVec2(std::max(right - ImGui::CalcTextSize(where).x - ImGui::GetStyle().ItemSpacing.x,
                                        ImGui::GetFontSize() * 4.0f),
                               0.0f))) {
            effectNames_.Pick();
            const ImGuiIO& io = ImGui::GetIO();
            // The one the panel is on, clicked again, is let go.
            if (shown && effectPicks_.Count() == 1 && !io.KeyShift) {
                soft.effect = 0;
                soft.placing = false;
            } else {
                effectPicks_.Click(e, io.KeyCtrl, io.KeyShift);
                follow();
            }
        }
        if (const ui::RowNames::Asked asked = effectNames_.Menu("soft.effect.remove"); asked.open) {
            if (!shown || soft.effect != effect.id) {
                effectPicks_.Menu(e);
                follow();
            }
            if (asked.rename)
                effectNames_.Rename(effect.id, effect.name);
            if (asked.remove)
                removed = PickedEffects(body);
            ImGui::Separator();
            if (ImGui::MenuItem(T("soft.effect.earlier"), nullptr, false, e > 0))
                moved = std::pair{effect.id, e - 1};
            Tip("soft.effect.earlier.tip");
            if (ImGui::MenuItem(T("soft.effect.later"), nullptr, false, e + 1 < body.effects.size()))
                moved = std::pair{effect.id, e + 2};
            Tip("soft.effect.later.tip");
            ui::RowNames::EndMenu();
        }
        ImGui::SameLine();
        ui::RowQuiet(shown, where);
        ImGui::PopID();
    }
    if (const std::optional<ui::TickList::Change> change = effectTicks_.End()) {
        session.Settle();
        edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
        session.BeginGroup(T("soft.effects.switch"));
        for (const u32 id : change->rows) {
            const wem::SoftBody* now = session.Document().models[modelIndex].physics.softBody(soft.body);
            const wem::SoftEffect* effect = now != nullptr ? now->effect(id) : nullptr;
            if (effect == nullptr || effect->enabled == change->on)
                continue;
            wem::SoftEffect value = *effect;
            value.enabled = change->on;
            session.Commit(edit::SetSoftEffect(session.Document(), modelIndex, soft.body, value));
        }
        session.EndGroup();
        return true;
    }
    if (renamed) {
        RenameEffect(session, renamedId, *renamed);
        return true;
    }
    if (moved) {
        session.Settle();
        edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
        session.Commit(edit::MoveSoftEffect(session.Document(), modelIndex, soft.body, moved->first, moved->second));
        return true;
    }
    if (!removed.empty()) {
        RemoveEffects(session, removed);
        return true;
    }
    const wem::SoftEffect* picked = soft.effect != 0 ? body.effect(soft.effect) : nullptr;
    if (picked == nullptr)
        shownEffect_ = 0;
    else
        ui::SeveralPicked(effectPicks_.Count(), picked->name.c_str());
    return picked != nullptr && BuildEffect(session, body, *picked);
}

std::vector<u32> SoftEditor::PickedEffects(const wem::SoftBody& body) const {
    std::vector<u32> ids;
    for (const u32 place : effectPicks_.Rows())
        if (place < body.effects.size())
            ids.push_back(body.effects[place].id);
    return ids;
}

void SoftEditor::RenameEffect(edit::EditSession& session, u32 id, const std::string& name) {
    const u32 modelIndex = session.ModelIndex();
    const u32 bodyId = ctx_.app.Edit().Workshop().soft.body;
    session.Settle();
    edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
    const wem::SoftBody* body = session.Document().models[modelIndex].physics.softBody(bodyId);
    const wem::SoftEffect* effect = body != nullptr ? body->effect(id) : nullptr;
    if (effect == nullptr)
        return;
    wem::SoftEffect value = *effect;
    value.name = name;
    session.Commit(edit::SetSoftEffect(session.Document(), modelIndex, bodyId, value));
}

void SoftEditor::RemoveEffects(edit::EditSession& session, const std::vector<u32>& ids) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const u32 modelIndex = session.ModelIndex();
    session.Settle();
    edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
    u32 unbaked = 0;
    session.BeginGroup(T("soft.effect.remove"));
    for (const u32 id : ids) {
        const wem::SoftBody* body = session.Document().models[modelIndex].physics.softBody(soft.body);
        const wem::SoftEffect* effect = body != nullptr ? body->effect(id) : nullptr;
        if (effect == nullptr)
            continue;
        // A Drip goes with its strands: their bones and their mesh. An
        // animation is unbaked once, by the first that needs it.
        u32 back = 0;
        if (effect->kind == wem::SoftEffectKind::Drip)
            session.Commit(
                edit::RemoveSoftDrip(session.Document(), modelIndex, session.Profile(), soft.body, id, &back));
        else
            session.Commit(edit::RemoveSoftEffect(session.Document(), modelIndex, soft.body, id, &back));
        unbaked += back;
    }
    session.EndGroup();
    if (unbaked > 0) {
        soft.status.Clear();
        SayUnbaked(unbaked);
    }
    effectNames_.Stop();
    soft.effect = 0;
    soft.placing = false;
}

bool SoftEditor::BuildEffect(edit::EditSession& session, const wem::SoftBody& body, const wem::SoftEffect& effect) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    const u32 modelIndex = session.ModelIndex();
    const wem::Document& document = session.Document();
    wem::SoftEffect value = effect;
    Held held;
    ImGui::PushID(static_cast<int>(effect.id));
    ImGui::SeparatorText(T(edit::SoftEffectKey(effect.kind)));
    // Picked or just added, its section is brought up from under the fold.
    if (shownEffect_ != effect.id) {
        shownEffect_ = effect.id;
        ImGui::SetScrollHereY(0.0f);
    }

    // The name follows the document while its field is not held.
    if (effectNameFor_ != effect.id)
        effectNameWhy_ = nullptr;
    if (effectNameFor_ != effect.id || !effectNameHeld_) {
        effectNameFor_ = effect.id;
        effectName_ = effect.name;
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    ImGui::InputText(Id("soft.effect.name").c_str(), &effectName_);
    effectNameHeld_ = ImGui::IsItemActive();
    if (ImGui::IsItemActivated())
        effectNameWhy_ = nullptr;
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        const bool taken = NameTaken(body.effects, effect.id, effectName_);
        effectNameWhy_ = effectName_.empty() ? "field.name.empty" : taken ? "field.name.taken" : nullptr;
        if (!effectName_.empty() && !taken && effectName_ != effect.name) {
            value.name = effectName_;
            held.changed = true;
        }
    }
    ui::RefusedUnder(effectNameWhy_);

    switch (effect.kind) {
    case wem::SoftEffectKind::Inflate:
        if (value.inflate)
            BuildInflate(session, value, held);
        break;
    case wem::SoftEffectKind::Bulge:
        if (value.bulge)
            BuildBulge(session, value, held);
        break;
    case wem::SoftEffectKind::Wobble:
        if (value.wobble)
            BuildWobble(session, value, held);
        break;
    case wem::SoftEffectKind::SquashStretch:
        if (value.squash)
            BuildSquash(session, value, held);
        break;
    case wem::SoftEffectKind::Jiggle:
        if (value.jiggle && BuildJiggle(session, body, value, held)) {
            ImGui::PopID();
            return true;
        }
        break;
    case wem::SoftEffectKind::Blobify:
        if (value.blobify)
            BuildBlobify(session, body, value, held);
        break;
    case wem::SoftEffectKind::Melt:
        if (value.melt)
            BuildMelt(session, value, held);
        break;
    case wem::SoftEffectKind::Ripple:
        if (value.ripple)
            BuildRipple(session, value, held);
        break;
    case wem::SoftEffectKind::Drip:
        if (value.drip && BuildDrip(session, body, value, held)) {
            ImGui::PopID();
            return true;
        }
        break;
    default:
        break;
    }

    // Where it acts with no span placed (§9). One that reads a span as a
    // progress has no everywhere: it is placed.
    if (!edit::SoftReadsProgress(value)) {
        held(ImGui::Checkbox(Id("soft.effect.everywhere").c_str(), &value.everywhere));
        Tip("soft.effect.everywhere.tip");
    }
    const usize index = static_cast<usize>(&effect - body.effects.data());
    if (!value.everywhere && index < placedIn_.size() && placedIn_[index] == 0)
        NoteText(T("soft.effect.unplaced"));

    // Its place in the order the effects run, and Remove.
    const bool first = index == 0;
    const bool last = index + 1 >= body.effects.size();
    ImGui::BeginDisabled(first);
    const bool earlier = ImGui::ArrowButton("##earlier", ImGuiDir_Up);
    ImGui::EndDisabled();
    Tip("soft.effect.earlier.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(last);
    const bool later = ImGui::ArrowButton("##later", ImGuiDir_Down);
    ImGui::EndDisabled();
    Tip("soft.effect.later.tip");
    const bool remove = ui::FlowButton("soft.effect.remove", ui::Icon::Delete);
    Tip("soft.effect.remove.tip");
    ImGui::PopID();

    effectActive_ = held.active;
    const u32 id = effect.id;
    if (remove) {
        RemoveEffects(session, PickedEffects(body));
        return true;
    }
    if (earlier || later) {
        session.Settle();
        edit::CancelSoftEffect(session.Document(), modelIndex, st.hold);
        session.Commit(edit::MoveSoftEffect(session.Document(), modelIndex, soft.body, id,
                                            static_cast<u32>(earlier ? index - 1 : index + 2)));
        return true;
    }
    if (held.changed)
        edit::TrySoftEffect(session.Document(), modelIndex, soft.body, value, st.hold);
    return false;
}

} // namespace whiteout::flakes
