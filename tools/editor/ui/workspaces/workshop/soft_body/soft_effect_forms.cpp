// The settings of each of a soft body's effects (EDIT_MODE_SOFTBODY_DESIGN.md
// §8): SoftEditor's per-kind forms, which `BuildEffect` calls (soft_editor.h).

#include "ui/workspaces/workshop/soft_body/soft_editor.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/anim_clip_read.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/physics_simulate.h"
#include "edit/soft_edits.h"
#include "edit/soft_state.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/workspaces/workshop/soft_body/soft_overlay.h"
#include "ui/workspaces/workshop/soft_body/soft_widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <whiteout/models/wem/physics/soft_drip.h>
#include <whiteout/models/wem/physics/soft_lumps.h>
#include <whiteout/models/wem/physics/soft_step.h>

#include <algorithm>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;
using form_kit::Id;
using form_kit::NoteText;
using form_kit::Tip;
using soft_ui::KeyTip;
using soft_ui::Toggle;

/// One entry of a setting that is one of a few.
struct Option {
    int value;
    const char* key;
    /// Listed. One a later phase builds is shown only where a document holds it.
    bool built = true;
};

/// A combo over @p options; true when another was picked.
template <class E>
bool Choose(const char* key, E& value, std::span<const Option> options) {
    const char* shown = "";
    for (const Option& option : options)
        if (option.value == static_cast<int>(value))
            shown = T(option.key);
    bool changed = false;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (ImGui::BeginCombo(Id(key).c_str(), shown)) {
        for (const Option& option : options) {
            const bool current = option.value == static_cast<int>(value);
            if (!option.built && !current)
                continue;
            if (ImGui::Selectable(T(option.key), current) && !current) {
                value = static_cast<E>(option.value);
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

/// A share, shown as a percentage.
bool Share(const char* key, f32& value, f32 low, f32 high) {
    f32 shown = value * 100.0f;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (!ImGui::SliderFloat(Id(key).c_str(), &shown, low * 100.0f, high * 100.0f, "%.0f %%",
                            ImGuiSliderFlags_AlwaysClamp))
        return false;
    value = shown / 100.0f;
    return true;
}

bool Number(const char* key, f32& value, f32 low, f32 high, const char* format) {
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    return ImGui::SliderFloat(Id(key).c_str(), &value, low, high, format, ImGuiSliderFlags_AlwaysClamp);
}

constexpr Option kAlong[] = {{static_cast<int>(wem::SoftAlong::Surface), "soft.along.surface"},
                             {static_cast<int>(wem::SoftAlong::Bones), "soft.along.bones"}};

constexpr Option kPulse[] = {{static_cast<int>(wem::SoftPulse::None), "soft.pulse.none"},
                             {static_cast<int>(wem::SoftPulse::Breathe), "soft.pulse.breathe"},
                             {static_cast<int>(wem::SoftPulse::Heartbeat), "soft.pulse.heartbeat"},
                             {static_cast<int>(wem::SoftPulse::Rate), "soft.pulse.rate"}};

constexpr Option kShape[] = {{static_cast<int>(wem::SoftBulgeShape::Round), "soft.bulge.round"},
                             {static_cast<int>(wem::SoftBulgeShape::Ring), "soft.bulge.ring"}};

// Contact comes with the colliders (§8.2).
constexpr Option kFrom[] = {{static_cast<int>(wem::SoftComesFrom::Spans), "soft.from.spans"},
                            {static_cast<int>(wem::SoftComesFrom::Times), "soft.from.times"},
                            {static_cast<int>(wem::SoftComesFrom::Events), "soft.from.events"},
                            {static_cast<int>(wem::SoftComesFrom::Contact), "soft.from.contact"}};

constexpr Option kPattern[] = {{static_cast<int>(wem::SoftWobblePattern::Jelly), "soft.pattern.jelly"},
                               {static_cast<int>(wem::SoftWobblePattern::Sway), "soft.pattern.sway"},
                               {static_cast<int>(wem::SoftWobblePattern::Roll), "soft.pattern.roll"},
                               {static_cast<int>(wem::SoftWobblePattern::Random), "soft.pattern.random"}};

constexpr Option kMode[] = {{static_cast<int>(wem::SoftSquashMode::Auto), "soft.squash.auto"},
                            {static_cast<int>(wem::SoftSquashMode::Keyed), "soft.squash.keyed"}};

constexpr Option kAnchor[] = {{static_cast<int>(wem::SoftAnchor::Bottom), "soft.anchor.bottom"},
                              {static_cast<int>(wem::SoftAnchor::Centre), "soft.anchor.centre"},
                              {static_cast<int>(wem::SoftAnchor::Pivot), "soft.anchor.pivot"}};

constexpr Option kPresets[] = {
    {static_cast<int>(wem::SoftJigglePreset::Custom), "soft.jiggle.preset.custom"},
    {static_cast<int>(wem::SoftJigglePreset::Jelly), "soft.jiggle.preset.jelly"},
    {static_cast<int>(wem::SoftJigglePreset::Fat), "soft.jiggle.preset.fat"},
    {static_cast<int>(wem::SoftJigglePreset::Muscle), "soft.jiggle.preset.muscle"},
    {static_cast<int>(wem::SoftJigglePreset::Rubber), "soft.jiggle.preset.rubber"},
    {static_cast<int>(wem::SoftJigglePreset::WaterBalloon), "soft.jiggle.preset.water_balloon"},
    {static_cast<int>(wem::SoftJigglePreset::Water), "soft.jiggle.preset.water"},
    {static_cast<int>(wem::SoftJigglePreset::Slime), "soft.jiggle.preset.slime"}};

constexpr Option kMeltOrder[] = {{static_cast<int>(wem::SoftMeltOrder::Top), "soft.melt.order.top"},
                                 {static_cast<int>(wem::SoftMeltOrder::Bottom), "soft.melt.order.bottom"},
                                 {static_cast<int>(wem::SoftMeltOrder::AllAtOnce), "soft.melt.order.all"}};

constexpr Option kRipplePlays[] = {{static_cast<int>(wem::SoftRipplePlays::Once), "soft.ripple.plays.once"},
                                   {static_cast<int>(wem::SoftRipplePlays::Loops), "soft.ripple.plays.loops"}};

constexpr Option kThrough[] = {{static_cast<int>(wem::SoftThrough::Skin), "soft.ripple.through.skin"},
                               {static_cast<int>(wem::SoftThrough::Body), "soft.ripple.through.body"}};

constexpr Option kDripPresets[] = {{static_cast<int>(wem::SoftDripPreset::Custom), "soft.jiggle.preset.custom"},
                                   {static_cast<int>(wem::SoftDripPreset::Wax), "soft.drip.wax"},
                                   {static_cast<int>(wem::SoftDripPreset::Slime), "soft.jiggle.preset.slime"},
                                   {static_cast<int>(wem::SoftDripPreset::Blood), "soft.drip.blood"},
                                   {static_cast<int>(wem::SoftDripPreset::Paint), "soft.drip.paint"},
                                   {static_cast<int>(wem::SoftDripPreset::Chocolate), "soft.drip.chocolate"},
                                   {static_cast<int>(wem::SoftDripPreset::Honey), "soft.drip.honey"},
                                   {static_cast<int>(wem::SoftDripPreset::Water), "soft.jiggle.preset.water"}};

/// A place's radius, of the body's size: what its slider and its rim's handle
/// in the view both keep to.
constexpr f32 kLeastRadius = 0.02f;

constexpr f32 kMostRadius = 1.5f;

} // namespace

void SoftEditor::BuildPlace(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    overlay_.EnsurePoints(session, soft.body);
    const f32 size = std::max(session.State<edit::SoftState>().points.size, 1e-9f);
    if (Toggle("soft.place.set", soft.placing)) {
        soft.placing = !soft.placing;
        soft.painting = false;
    }
    Tip("soft.place.set.tip");
    if (soft.placing)
        NoteText(hotkeys::Expand(T("soft.place.arm")).c_str());
    else if (value.place.mesh == wem::kInvalidIndex)
        NoteText(T("soft.place.none"));
    // A place of no size takes the default where it is read (§8.2).
    f32 radius = (value.place.radius > 0.0f ? value.place.radius : 0.3f * size) / size;
    // The rim's handle in the view drags over the same range.
    if (held(Share("soft.place.radius", radius, kLeastRadius, kMostRadius)))
        value.place.radius = radius * size;
    Tip("soft.place.radius.tip");
}

void SoftEditor::BuildAxisBone(edit::EditSession& session, u32& bone, Held& held) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const std::vector<u32>& selected = session.Selection().Items();
    ImGui::TextUnformatted(bone < model.nodes.size() ? model.nodes.nodes[bone].name.c_str() : T("soft.axis.bone.unset"));
    ImGui::SameLine();
    ImGui::BeginDisabled(selected.empty());
    if (held(ImGui::SmallButton(Id("soft.axis.bone.take").c_str())) && !selected.empty())
        bone = selected.front();
    ImGui::EndDisabled();
    Tip(selected.empty() ? "soft.choose.bone.none" : "soft.axis.bone.take.tip");
}

void SoftEditor::BuildInflate(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const edit::SoftState& st = session.State<edit::SoftState>();
    wem::SoftInflate& inflate = *value.inflate;
    held(Share("soft.effect.amount", value.amount, -0.9f, 3.0f));
    Tip("soft.inflate.amount.tip");
    // A flat patch encloses nothing to take a share of (§8.1).
    const u64 current = edit::SoftPreview::KeyOf(session.Serial(), session.Generation());
    if (const wem::SoftStepper* stepper = st.preview.Current(current) ? st.preview.StepperOf(soft.body) : nullptr;
        stepper != nullptr && !stepper->empty() && !stepper->volume().encloses)
        NoteText(T("soft.inflate.flat"));
    held(Choose("soft.along", inflate.along, kAlong));
    Tip("soft.along.tip");
    held(ImGui::Checkbox(Id("soft.inflate.toward").c_str(), &inflate.towardPlace));
    Tip("soft.inflate.toward.tip");
    if (inflate.towardPlace) {
        BuildPlace(session, value, held);
        held(ImGui::Checkbox(Id("soft.keep_volume").c_str(), &inflate.keepVolume));
        Tip("soft.inflate.keep.tip");
    }
    if (held(Choose("soft.inflate.pulse", inflate.pulse, kPulse))) {
        // Each rhythm at its own pace, until the rate is set by hand.
        if (inflate.pulse == wem::SoftPulse::Breathe)
            inflate.rate = 0.25f;
        else if (inflate.pulse == wem::SoftPulse::Heartbeat)
            inflate.rate = 1.2f;
    }
    Tip("soft.inflate.pulse.tip");
    if (inflate.pulse != wem::SoftPulse::None) {
        held(Number("soft.inflate.rate", inflate.rate, 0.05f, 4.0f, "%.2f /s"));
        held(Share("soft.inflate.depth", inflate.depth, 0.0f, 1.0f));
        Tip("soft.inflate.depth.tip");
    }
    if (inflate.along == wem::SoftAlong::Surface) {
        int smooth = inflate.smooth;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        if (held(ImGui::SliderInt(Id("soft.inflate.smooth").c_str(), &smooth, 0, 8, "%d", ImGuiSliderFlags_AlwaysClamp)))
            inflate.smooth = static_cast<u8>(std::clamp(smooth, 0, 8));
        Tip("soft.inflate.smooth.tip");
        held(Share("soft.inflate.round", inflate.round, 0.0f, 1.0f));
        Tip("soft.inflate.round.tip");
    }
}

void SoftEditor::BuildBlobify(edit::EditSession& session, const wem::SoftBody& body, wem::SoftEffect& value,
                              Held& held) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const edit::SoftState& st = session.State<edit::SoftState>();
    wem::SoftBlobify& blobify = *value.blobify;
    held(Share("soft.effect.amount", value.amount, 0.0f, 1.0f));
    Tip("soft.blobify.amount.tip");
    held(Share("soft.blobify.roundness", blobify.roundness, 0.0f, 1.0f));
    Tip("soft.blobify.roundness.tip");
    // What fuses (§8.5), read from the blob the view shows at the playhead:
    // an arm sinks into the side only where it hangs there.
    const u64 current = edit::SoftPreview::KeyOf(session.Serial(), session.Generation());
    const wem::SoftStepper* stepper = st.preview.Current(current) ? st.preview.StepperOf(soft.body) : nullptr;
    const wem::SoftStepResult* shown = stepper != nullptr ? st.preview.ResultOf(soft.body) : nullptr;
    for (usize i = 0; shown != nullptr && !stepper->empty() && i < shown->fuses.size(); ++i) {
        if (shown->fuses[i].first != value.id || !(shown->fuses[i].second > 0.0f))
            continue;
        const f32 share = shown->fuses[i].second / std::max(stepper->rig().points().size, 1e-9f);
        if (share >= 1.0f) {
            NoteText(T("soft.blobify.fuses.all"));
        } else {
            char line[160];
            std::snprintf(line, sizeof line, T("soft.blobify.fuses"), static_cast<double>(share * 100.0f));
            NoteText(line);
        }
    }
    held(Share("soft.blobify.swell", blobify.swell, 0.0f, 0.3f));
    Tip("soft.blobify.swell.tip");
    held(ImGui::Checkbox(Id("soft.keep_volume").c_str(), &blobify.keepVolume));
    Tip("soft.blobify.keep.tip");
    // A ball a lump: few of them make a lumpy blob (§8.5).
    if (body.lumps.size() < 32)
        NoteText(T("soft.blobify.detail"));
}

void SoftEditor::BuildMelt(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const edit::SoftState& st = session.State<edit::SoftState>();
    wem::SoftMelt& melt = *value.melt;
    NoteText(T("soft.melt.span"));
    held(Share("soft.effect.amount", value.amount, 0.0f, 1.0f));
    Tip("soft.melt.amount.tip");
    held(Choose("soft.melt.order", melt.order, kMeltOrder));
    Tip("soft.melt.order.tip");
    held(Share("soft.melt.solidity", melt.solidity, 0.0f, 1.0f));
    Tip("soft.melt.solidity.tip");
    held(Number("soft.melt.puddle", melt.puddle, 1.0f, 4.0f, "x%.2f"));
    Tip("soft.melt.puddle.tip");
    // Its depth is read, not set (§8.8): from the body at rest, when the
    // document or the puddle's size moves.
    const u64 current = edit::SoftPreview::KeyOf(session.Serial(), session.Generation());
    const wem::SoftStepper* stepper = st.preview.Current(current) ? st.preview.StepperOf(soft.body) : nullptr;
    u32 sized = 0;
    std::memcpy(&sized, &melt.puddle, sizeof sized);
    if (const u64 key = current ^ (static_cast<u64>(sized) << 20) ^ (static_cast<u64>(value.id) << 52) ^
                        (static_cast<u64>(soft.body) << 36) ^ (melt.onGrid ? 0 : 1);
        stepper != nullptr && !stepper->empty() && (meltFor_ != key || meltDepth_ < 0.0f) && !held.active) {
        meltFor_ = key;
        const wem::SoftRig& rig = stepper->rig();
        const std::vector<Matrix44f> rest(session.Document().models[session.ModelIndex()].nodes.size(),
                                          Matrix44f::identity());
        std::vector<Vector3f> points;
        rig.carry(rest, points);
        const wem::SoftPool pool = wem::SoftMeltPool(rig, stepper->volume(), wem::SoftMeltColumns(rig), points,
                                                     melt.onGrid ? 0.0f : melt.floor, melt);
        meltDepth_ = pool.height > 0.0f ? pool.depth / pool.height : 0.0f;
    }
    if (meltDepth_ >= 0.0f) {
        char line[128];
        std::snprintf(line, sizeof line, T("soft.melt.depth"), static_cast<double>(meltDepth_ * 100.0f));
        NoteText(line);
    }
    held(ImGui::Checkbox(Id("soft.melt.floor.grid").c_str(), &melt.onGrid));
    Tip("soft.melt.floor.grid.tip");
    if (!melt.onGrid) {
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        held(ImGui::InputFloat(Id("soft.melt.floor").c_str(), &melt.floor, 0.0f, 0.0f, "%.2f"));
    }
    held(Share("soft.melt.uneven", melt.uneven, 0.0f, 1.0f));
    Tip("soft.melt.uneven.tip");
    if (melt.uneven > 0.0f) {
        int seed = static_cast<int>(value.seed);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.3f);
        if (held(ImGui::InputInt(Id("soft.seed").c_str(), &seed, 0)))
            value.seed = static_cast<u32>(std::max(seed, 1));
        ImGui::SameLine();
        if (held(ImGui::SmallButton(Id("soft.seed.roll").c_str())))
            value.seed = value.seed * 1664525u + 1013904223u;
        Tip("soft.seed.roll.tip");
    }
    held(ImGui::Checkbox(Id("soft.melt.backward").c_str(), &melt.backward));
    Tip("soft.melt.backward.tip");
    held(ImGui::Checkbox(Id("soft.melt.decay").c_str(), &melt.staysInDecay));
    Tip("soft.melt.decay.tip");
}

bool SoftEditor::BuildDrip(edit::EditSession& session, const wem::SoftBody& body, wem::SoftEffect& value,
                           Held& held) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    wem::SoftDrip& drip = *value.drip;
    NoteText(T("soft.drip.loop"));
    wem::SoftDripPreset preset = drip.preset;
    // A preset is its neck's law, its speed, its thickness and its stagger.
    if (held(Choose("soft.jiggle.preset", preset, kDripPresets)) && preset != wem::SoftDripPreset::Custom)
        drip = wem::SoftDripPresetOf(preset, drip);
    drip.preset = preset;
    Tip("soft.drip.preset.tip");
    held(Share("soft.effect.amount", value.amount, 0.0f, 1.0f));
    Tip("soft.drip.amount.tip");

    // Where the strands hang, and how many: found, unless they are placed by hand.
    ImGui::BeginDisabled(drip.sitesByHand);
    int sites = drip.sites;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (held(ImGui::SliderInt(Id("soft.drip.sites").c_str(), &sites, 1, 24, "%d", ImGuiSliderFlags_AlwaysClamp)))
        drip.sites = static_cast<u8>(std::clamp(sites, 1, 24));
    Tip("soft.drip.sites.tip");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    held(ImGui::SliderAngle(Id("soft.drip.overhang").c_str(), &drip.overhang, 0.0f, 90.0f, "%.0f deg",
                            ImGuiSliderFlags_AlwaysClamp));
    Tip("soft.drip.sites.tip");
    held(Share("soft.drip.spacing", drip.spacing, 0.02f, 0.5f));
    Tip("soft.drip.sites.tip");
    ImGui::EndDisabled();

    // By hand (§8.6): the drops in the view are dragged, added and taken away.
    {
        overlay_.EnsureSites(session, soft.body);
        const std::vector<edit::SoftSite>& placed = session.State<edit::SoftState>().sites;
        const u32 modelIndex = session.ModelIndex();
        bool byHand = drip.sitesByHand;
        const bool toggled = ImGui::Checkbox(Id("soft.drip.by_hand").c_str(), &byHand);
        Tip("soft.drip.by_hand.tip");
        ImGui::SameLine();
        if (Toggle("soft.drip.place", soft.siting)) {
            soft.siting = !soft.siting;
            soft.painting = false;
            soft.placing = false;
        }
        Tip("soft.drip.place.tip");
        if (soft.siting)
            NoteText(hotkeys::Expand(T("soft.drip.place.arm")).c_str());
        bool removed = false, thickened = false;
        if (soft.site < placed.size()) {
            char picked[96];
            std::snprintf(picked, sizeof picked, T("soft.drip.site"), static_cast<unsigned>(soft.site + 1),
                          static_cast<unsigned>(placed.size()));
            ImGui::TextUnformatted(picked);
            ImGui::SameLine();
            removed = ImGui::SmallButton(Id("soft.drip.site.remove").c_str());
            KeyTip("soft.drip.site.remove.tip", hotkeys::Hotkey::Delete);
            // Its own thickness follows the document while its slider is not held.
            if (!siteHeld_)
                siteThickness_ = placed[soft.site].thickness;
            Share("soft.drip.site.thickness", siteThickness_, 0.0f, 0.15f);
            siteHeld_ = ImGui::IsItemActive();
            thickened = ImGui::IsItemDeactivatedAfterEdit();
            Tip("soft.drip.site.thickness.tip");
        } else {
            siteHeld_ = false;
        }
        if (removed)
            return overlay_.RemoveSite(session, soft.site);
        if (toggled || thickened) {
            // Taken in hand they stay where they were found; let go, it finds its own.
            const bool letGo = toggled && !byHand;
            std::vector<edit::SoftSite> next = letGo ? std::vector<edit::SoftSite>{} : placed;
            if (thickened && soft.site < next.size())
                next[soft.site].thickness = siteThickness_;
            siteHeld_ = false;
            session.Settle();
            edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
            edit::SoftDripReport report;
            if (session.Commit(edit::SetSoftSites(session.Document(), modelIndex, session.Profile(), body.id, next,
                                                  &report))) {
                char built[160];
                std::snprintf(built, sizeof built, T("soft.drip.count"), report.strands, report.bones);
                soft.status = built;
                SayUnbaked(report.unbaked);
            }
            if (letGo) {
                soft.site = ~0u;
                soft.siting = false;
            }
            return true;
        }
    }

    // How far they fall, and how fast.
    held(ImGui::Checkbox(Id("soft.drip.ground").c_str(), &drip.toGround));
    Tip("soft.drip.length.tip");
    if (!drip.toGround) {
        held(Share("soft.drip.length", drip.length, 0.02f, 2.0f));
        Tip("soft.drip.length.tip");
    }
    bool slid = held(Share("soft.wobble.speed", drip.speed, 0.05f, 4.0f));
    Tip("soft.drip.speed.tip");

    // The strand's profile.
    slid = held(Share("soft.drip.thickness", drip.thickness, 0.005f, 0.15f)) || slid;
    Tip("soft.drip.profile.tip");
    held(Share("soft.drip.neck", drip.neckWidth, 0.05f, 1.0f));
    Tip("soft.drip.profile.tip");
    held(Share("soft.drip.tip_width", drip.tip, 0.5f, 3.0f));
    Tip("soft.drip.profile.tip");
    slid = held(Share("soft.drip.stagger", drip.stagger, 0.0f, 1.0f)) || slid;
    Tip("soft.drip.stagger.tip");
    if (slid)
        drip.preset = wem::SoftDripPreset::Custom;
    held(Share("soft.drip.sway", drip.sway, 0.0f, 1.0f));
    Tip("soft.drip.sway.tip");
    held(Share("soft.drip.pull", drip.pull, 0.0f, 1.0f));
    Tip("soft.drip.pull.tip");
    // *Pinch off*: on or off, then how often. Either way its strands are built
    // again when it is let go: a droplet is a bone and a ball of its own.
    bool pinches = drip.pinchEvery > 0.0f;
    if (held(ImGui::Checkbox(Id("soft.drip.pinch").c_str(), &pinches))) {
        drip.pinchEvery = pinches ? 2.0f : 0.0f;
        drip.preset = wem::SoftDripPreset::Custom;
    }
    Tip("soft.drip.pinch.tip");
    if (pinches) {
        if (held(Number("soft.drip.pinch.every", drip.pinchEvery, 0.2f, 10.0f, "%.1f s")))
            drip.preset = wem::SoftDripPreset::Custom;
        Tip("soft.drip.pinch.tip");
        if (drip.neck == wem::SoftNeckLaw::Sets)
            NoteText(T("soft.drip.pinch.sets"));
    }

    // What is built, and built again by hand when the body under it changed.
    char line[160];
    std::snprintf(line, sizeof line, T("soft.drip.count"), static_cast<unsigned>(drip.strandAt.size()),
                  static_cast<unsigned>(drip.strandNodes.size() + drip.dropNodes.size()));
    ImGui::TextUnformatted(line);
    ImGui::SameLine();
    const bool remake = ImGui::SmallButton(Id("soft.drip.remake").c_str());
    Tip("soft.drip.remake.tip");
    if (!remake)
        return false;
    const u32 modelIndex = session.ModelIndex();
    session.Settle();
    edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
    edit::SoftDripReport report;
    if (session.Commit(edit::RemakeSoftDrip(session.Document(), modelIndex, session.Profile(), body.id, &report))) {
        std::snprintf(line, sizeof line, T("soft.drip.count"), report.strands, report.bones);
        soft.status = line;
        SayUnbaked(report.unbaked);
    }
    return true;
}

void SoftEditor::BuildRipple(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    wem::SoftRipple& ripple = *value.ripple;
    NoteText(T("soft.ripple.weak"));
    BuildPlace(session, value, held);
    held(Share("soft.bulge.height", value.amount, 0.0f, 0.15f));
    Tip("soft.ripple.amount.tip");
    held(Choose("soft.along", ripple.along, kAlong));
    Tip("soft.along.tip");
    held(Choose("soft.ripple.plays", ripple.plays, kRipplePlays));
    Tip("soft.ripple.plays.tip");
    if (ripple.plays == wem::SoftRipplePlays::Once) {
        // A swell from each span's start, or at the animation's events of a name.
        static constexpr Option kStarts[] = {{static_cast<int>(wem::SoftComesFrom::Spans), "soft.from.spans"},
                                             {static_cast<int>(wem::SoftComesFrom::Times), "soft.from.times"},
                                             {static_cast<int>(wem::SoftComesFrom::Events), "soft.from.events"}};
        held(Choose("soft.bulge.from", ripple.from, kStarts));
        if (ripple.from == wem::SoftComesFrom::Events) {
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
            held(ImGui::InputText(Id("soft.bulge.event").c_str(), &ripple.event));
            Tip("soft.bulge.event.tip");
        }
    }
    held(Number("soft.ripple.wavelength", ripple.wavelength, 0.5f, 2.0f, "x%.2f"));
    Tip("soft.ripple.wavelength.tip");
    held(Number("soft.ripple.speed", ripple.speed, 0.2f, 5.0f, "%.2f /s"));
    Tip("soft.ripple.speed.tip");
    held(Choose("soft.ripple.through", ripple.through, kThrough));
    Tip("soft.ripple.through.tip");
    if (ripple.plays == wem::SoftRipplePlays::Once) {
        held(ImGui::Checkbox(Id("soft.ripple.water").c_str(), &ripple.water));
        Tip("soft.ripple.water.tip");
        if (ripple.water) {
            held(Number("soft.ripple.envelope", ripple.envelope, 0.25f, 2.0f, "x%.2f"));
            Tip("soft.ripple.envelope.tip");
        }
        held(Number("soft.ripple.fade_time", ripple.fadeTime, 0.0f, 3.0f, "%.2f s"));
        Tip("soft.ripple.fade.tip");
    }
    held(Share("soft.ripple.fade_distance", ripple.fadeDistance, 0.0f, 1.0f));
    Tip("soft.ripple.fade.tip");
}

void SoftEditor::BuildBulge(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    wem::SoftBulge& bulge = *value.bulge;
    held(Share("soft.bulge.height", value.amount, -1.0f, 1.0f));
    Tip("soft.bulge.height.tip");
    BuildPlace(session, value, held);
    held(Choose("soft.along", bulge.along, kAlong));
    Tip("soft.along.tip");
    held(Choose("soft.bulge.shape", bulge.shape, kShape));
    Tip("soft.bulge.shape.tip");
    held(ImGui::Checkbox(Id("soft.keep_volume").c_str(), &bulge.keepVolume));
    Tip("soft.bulge.keep.tip");
    held(Choose("soft.bulge.from", bulge.from, kFrom));
    Tip("soft.bulge.from.tip");
    if (bulge.from == wem::SoftComesFrom::Contact)
        NoteText(T("soft.bulge.contact.note"));
    if (bulge.from == wem::SoftComesFrom::Events) {
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        held(ImGui::InputText(Id("soft.bulge.event").c_str(), &bulge.event));
        Tip("soft.bulge.event.tip");
    }
    if (bulge.from == wem::SoftComesFrom::Times || bulge.from == wem::SoftComesFrom::Events) {
        held(Number("soft.bulge.rise", bulge.rise, 0.01f, 0.5f, "%.2f s"));
        held(Number("soft.bulge.fall", bulge.fall, 0.02f, 2.0f, "%.2f s"));
        Tip("soft.bulge.rise.tip");
    }
    held(ImGui::Checkbox(Id("soft.bulge.travels").c_str(), &bulge.travels));
    Tip("soft.bulge.travels.tip");
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    if (bulge.travels) {
        // Along a chain of bones (the ones selected in Nodes, in order), or
        // along a line drawn over the surface: the one set last.
        const std::vector<u32>& selected = session.Selection().Items();
        char line[128];
        if (bulge.chain.size() >= 2)
            std::snprintf(line, sizeof line, T("soft.bulge.chain.count"), static_cast<unsigned>(bulge.chain.size()));
        else if (bulge.line.size() >= 2)
            std::snprintf(line, sizeof line, T("soft.bulge.line.count"), static_cast<unsigned>(bulge.line.size()));
        else
            std::snprintf(line, sizeof line, "%s", T("soft.bulge.path.none"));
        ImGui::TextUnformatted(line);
        ImGui::BeginDisabled(selected.size() < 2);
        if (held(ImGui::SmallButton(Id("soft.bulge.chain").c_str())) && selected.size() >= 2) {
            bulge.chain = selected;
            bulge.line.clear();
            soft.lining = false;
        }
        ImGui::EndDisabled();
        Tip(selected.size() < 2 ? "soft.bulge.chain.need" : "soft.bulge.chain.tip");
        if (Toggle("soft.bulge.line.draw", soft.lining)) {
            soft.lining = !soft.lining;
            soft.placing = false;
            soft.painting = false;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", hotkeys::Expand(T("soft.bulge.line.draw.tip")).c_str());
        ImGui::SameLine();
        ImGui::BeginDisabled(bulge.line.empty());
        if (held(ImGui::SmallButton(Id("soft.bulge.line.clear").c_str())))
            bulge.line.clear();
        ImGui::EndDisabled();
        Tip("soft.bulge.line.clear.tip");
        if (soft.lining)
            NoteText(hotkeys::Expand(T("soft.bulge.line.arm")).c_str());
    } else {
        soft.lining = false;
    }
}

void SoftEditor::BuildWobble(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    wem::SoftWobble& wobble = *value.wobble;
    held(Choose("soft.wobble.pattern", wobble.pattern, kPattern));
    Tip("soft.wobble.pattern.tip");
    held(Share("soft.effect.amount", value.amount, 0.0f, 0.3f));
    Tip("soft.wobble.amount.tip");
    held(Number("soft.wobble.speed", wobble.speed, 0.2f, 4.0f, "%.2f /s"));
    Tip("soft.wobble.speed.tip");
    if (wobble.pattern == wem::SoftWobblePattern::Roll) {
        held(Number("soft.wobble.size", wobble.size, 0.5f, 4.0f, "%.2f"));
        Tip("soft.wobble.size.tip");
    }
    held(Number("soft.wobble.overlap", wobble.overlap, 0.0f, 1.0f, "%.2f"));
    Tip("soft.wobble.overlap.tip");
    static constexpr Option kAxes[] = {{static_cast<int>(wem::SoftAxis::Auto), "soft.axis.auto"},
                                       {static_cast<int>(wem::SoftAxis::Up), "soft.axis.up"},
                                       {static_cast<int>(wem::SoftAxis::X), "soft.axis.x"},
                                       {static_cast<int>(wem::SoftAxis::Y), "soft.axis.y"},
                                       {static_cast<int>(wem::SoftAxis::Z), "soft.axis.z"},
                                       {static_cast<int>(wem::SoftAxis::Bone), "soft.axis.bone"}};
    held(Choose("soft.axis", wobble.axis, kAxes));
    Tip("soft.axis.tip");
    if (wobble.axis == wem::SoftAxis::Bone)
        BuildAxisBone(session, wobble.axisBone, held);
    held(ImGui::Checkbox(Id("soft.keep_volume").c_str(), &wobble.keepVolume));
    Tip("soft.wobble.keep.tip");
    // The seed turns which way a Sway leans.
    int seed = static_cast<int>(value.seed);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.3f);
    if (held(ImGui::InputInt(Id("soft.seed").c_str(), &seed, 0)))
        value.seed = static_cast<u32>(std::max(seed, 1));
    ImGui::SameLine();
    if (held(ImGui::SmallButton(Id("soft.seed.roll").c_str())))
        value.seed = value.seed * 1664525u + 1013904223u;
    Tip("soft.seed.roll.tip");
}

bool SoftEditor::BuildJiggle(edit::EditSession& session, const wem::SoftBody& body, wem::SoftEffect& value,
                             Held& held) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    wem::SoftJiggle& jiggle = *value.jiggle;
    wem::SoftJigglePreset preset = jiggle.preset;
    if (held(Choose("soft.jiggle.preset", preset, kPresets)) && preset != wem::SoftJigglePreset::Custom) {
        // A preset is its five sliders: the rest stay as they stand.
        const wem::SoftJiggle from = wem::SoftJigglePresetOf(preset);
        jiggle.looseness = from.looseness;
        jiggle.bounce = from.bounce;
        jiggle.weight = from.weight;
        jiggle.holdShape = from.holdShape;
        jiggle.keepVolume = from.keepVolume;
    }
    jiggle.preset = preset;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        // Its five sliders by name: Amount and Limit are below it too, and are not its.
        char tip[640];
        std::snprintf(tip, sizeof tip, T("soft.jiggle.preset.tip"), T("soft.jiggle.looseness"), T("soft.jiggle.bounce"),
                      T("soft.jiggle.weight"), T("soft.jiggle.hold"), T("soft.keep_volume"));
        ImGui::SetTooltip("%s", tip);
    }
    held(Share("soft.effect.amount", value.amount, 0.0f, 2.0f));
    Tip("soft.jiggle.amount.tip");
    bool slid = held(Number("soft.jiggle.looseness", jiggle.looseness, 0.3f, 8.0f, "%.2f /s"));
    Tip("soft.jiggle.looseness.tip");
    slid = held(Share("soft.jiggle.bounce", jiggle.bounce, 0.0f, 1.0f)) || slid;
    Tip("soft.jiggle.bounce.tip");
    slid = held(Share("soft.jiggle.weight", jiggle.weight, 0.0f, 2.0f)) || slid;
    Tip("soft.jiggle.weight.tip");
    // These two are in the body's ways of swinging, which take a moment to find.
    slid = held(Share("soft.jiggle.hold", jiggle.holdShape, 0.0f, 1.0f)) || slid;
    bool finding = ImGui::IsItemActive();
    Tip("soft.jiggle.hold.tip");
    slid = held(Share("soft.keep_volume", jiggle.keepVolume, 0.0f, 1.0f)) || slid;
    finding = finding || ImGui::IsItemActive();
    Tip("soft.jiggle.volume.tip");
    if (slid)
        jiggle.preset = wem::SoftJigglePreset::Custom;
    held(Share("soft.jiggle.limit", jiggle.limit, 0.02f, 1.0f));
    Tip("soft.jiggle.limit.tip");
    held(ImGui::Checkbox(Id("soft.jiggle.in_place").c_str(), &jiggle.keepInPlace));
    Tip("soft.jiggle.in_place.tip");
    held(ImGui::Checkbox(Id("soft.jiggle.floor").c_str(), &jiggle.meetsFloor));
    Tip("soft.jiggle.floor.tip");
    ImGui::SameLine();
    held(ImGui::Checkbox(Id("soft.jiggle.world").c_str(), &jiggle.worldForces));
    Tip("soft.jiggle.world.tip");
    if (finding)
        NoteText(T("soft.jiggle.modes.held"));

    // What the sliders come to, and what the animation shown makes of them.
    char line[256];
    const f32 looseness = std::max(jiggle.looseness, 0.05f);
    std::snprintf(line, sizeof line, T("soft.jiggle.rate"), static_cast<double>(looseness),
                  static_cast<double>(std::log(100.0f) / (wem::SoftDampingOf(jiggle.bounce) * 6.2831853f * looseness)));
    NoteText(line);
    if (const wem::SoftRun* run = st.preview.RunOf(body.id)) {
        // How far, in the animation shown: one that moves slowly throws it
        // too little to see, and nothing else here says so.
        const f32 reach = edit::SoftSwingReach(value, run->swing.over);
        std::snprintf(line, sizeof line, T("soft.jiggle.reach"), static_cast<double>(reach * 100.0f));
        NoteText(line);
        if (reach < edit::kSoftSwingSeen)
            NoteText(T("soft.jiggle.quiet"));
        if (run->swing.over > 1.0f)
            NoteText(T("soft.jiggle.limited"));
        if (run->swing.atEnd > 0.1f)
            NoteText(T("soft.jiggle.at_end"));
    }

    if (BuildKicks(session, body))
        return true;

    // *Swings*: the bones used as they are, each on or off.
    u32 bones = 0, swinging = 0;
    edit::SoftSwingCount(body, bones, swinging);
    if (bones == 0)
        return false;
    std::snprintf(line, sizeof line, T("soft.jiggle.swings"), swinging, bones);
    ImGui::TextUnformatted(line);
    Tip("soft.jiggle.swings.tip");
    const std::vector<u32> selected = session.Selection().Items();
    ImGui::BeginDisabled(selected.empty());
    const bool on = ImGui::SmallButton(Id("soft.jiggle.swings.on").c_str());
    Tip(selected.empty() ? "soft.jiggle.swings.pick.tip" : "soft.jiggle.swings.tip");
    ImGui::SameLine();
    const bool off = ImGui::SmallButton(Id("soft.jiggle.swings.off").c_str());
    Tip(selected.empty() ? "soft.jiggle.swings.pick.tip" : "soft.jiggle.swings.tip");
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool reset = ImGui::SmallButton(Id("soft.jiggle.swings.reset").c_str());
    Tip("soft.jiggle.swings.tip");
    if (!on && !off && !reset)
        return false;
    const u32 modelIndex = session.ModelIndex();
    session.Settle();
    edit::CancelSoftEffect(session.Document(), modelIndex, st.hold);
    session.Commit(reset ? edit::ResetSoftSwings(session.Document(), modelIndex, soft.body)
                         : edit::SetSoftSwings(session.Document(), modelIndex, soft.body, selected, on));
    return true;
}

bool SoftEditor::BuildKicks(edit::EditSession& session, const wem::SoftBody& body) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    const u32 modelIndex = session.ModelIndex();
    const u32 id = body.id;
    const std::vector<edit::SoftKick> kicks = edit::SoftKicksOf(body);
    if (!edit::SoftIsKick(body, soft.kick)) {
        soft.kick = 0;
        soft.kicking = false;
    }
    ImGui::TextUnformatted(T("soft.kicks"));
    Tip("soft.kicks.tip");
    ImGui::SameLine();
    const bool add = ImGui::SmallButton(Id("soft.kick.add").c_str());
    Tip("soft.kicks.tip");
    // A setting of the Jiggle in the hand is put back first: one edit at a time.
    const auto settle = [&] {
        session.Settle();
        edit::CancelSoftEffect(session.Document(), modelIndex, st.hold);
    };
    if (add) {
        // It lands at once, as an effect added shows at once: on the body's
        // front, at the playhead of the animation the strip is on, one undo
        // step. The next click on the body moves it.
        settle();
        if (!edit::IsModelClip(session.Document(), modelIndex, soft.clip))
            soft.clip = edit::SoftClipToShow(session.Document(), modelIndex, id, soft.clip);
        const bool shown = edit::IsModelClip(session.Document(), modelIndex, soft.clip);
        u32 made = 0;
        session.BeginGroup(T("soft.kick.add"));
        const bool added = session.Commit(edit::AddSoftKick(session.Document(), modelIndex, id, edit::SoftKick{}, &made));
        if (added && shown) {
            const f32 mark[] = {static_cast<f32>(soft.ms) / 1000.0f};
            session.Commit(edit::SetSoftKickMarks(session.Document(), modelIndex, soft.clip, id, made, mark));
        }
        session.EndGroup();
        if (added) {
            soft.kick = made;
            soft.kicking = true;
            soft.placing = false;
            soft.painting = false;
            Play(session);
        }
        return true;
    }
    static constexpr struct {
        const char* key;
        Vector3f way;
    } kWays[] = {{"soft.kick.into", {0, 0, 0}}, {"soft.axis.up", {0, 0, 1}}, {"soft.kick.down", {0, 0, -1}},
                 {"+X", {1, 0, 0}},             {"-X", {-1, 0, 0}},          {"+Y", {0, 1, 0}},
                 {"-Y", {0, -1, 0}}};
    const auto wayName = [](const char* key) { return key[0] == '+' || key[0] == '-' ? key : T(key); };
    for (usize k = 0; k < kicks.size(); ++k) {
        edit::SoftKick kick = kicks[k];
        ImGui::PushID(static_cast<int>(kick.id));
        char name[64];
        std::snprintf(name, sizeof name, T("soft.kick.name"), static_cast<unsigned>(k + 1));
        if (ImGui::Selectable(name, soft.kick == kick.id)) {
            soft.kick = soft.kick == kick.id ? 0 : kick.id;
            soft.kicking = false;
        }
        if (soft.kick != kick.id) {
            ImGui::PopID();
            continue;
        }
        ImGui::Indent();
        bool changed = false;
        // Its strength is written when the slider is let go.
        f32 strength = kickHeld_ == kick.id ? kickStrength_ : kick.strength;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        if (ImGui::SliderFloat(Id("soft.kick.strength").c_str(), &strength, 0.5f, 50.0f, "%.1f g",
                               ImGuiSliderFlags_AlwaysClamp)) {
            kickHeld_ = kick.id;
            kickStrength_ = strength;
        }
        if (ImGui::IsItemDeactivated() && kickHeld_ == kick.id) {
            kick.strength = kickStrength_;
            kickHeld_ = 0;
            changed = true;
        }
        Tip("soft.kick.strength.tip");
        const char* shown = "";
        for (const auto& way : kWays)
            if ((way.way - kick.direction).length() < 1e-4f)
                shown = wayName(way.key);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        if (ImGui::BeginCombo(Id("soft.kick.direction").c_str(), shown)) {
            for (const auto& way : kWays) {
                const bool current = (way.way - kick.direction).length() < 1e-4f;
                if (ImGui::Selectable(wayName(way.key), current) && !current) {
                    kick.direction = way.way;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        Tip("soft.kick.direction.tip");
        if (Toggle("soft.place.set", soft.kicking)) {
            soft.kicking = !soft.kicking;
            soft.placing = false;
            soft.painting = false;
        }
        Tip("soft.kick.place.tip");
        const bool clipped = edit::IsModelClip(session.Document(), modelIndex, soft.clip);
        ImGui::SameLine();
        ImGui::BeginDisabled(!clipped);
        const bool here = ImGui::SmallButton(Id("soft.kick.here").c_str());
        ImGui::EndDisabled();
        Tip("soft.kick.here.tip");
        ImGui::SameLine();
        const bool remove = ImGui::SmallButton(Id("soft.kick.remove").c_str());
        if (soft.kicking)
            NoteText(hotkeys::Expand(T("soft.place.arm")).c_str());
        else if (kick.place.mesh == wem::kInvalidIndex)
            NoteText(T("soft.kick.unplaced"));
        else if (clipped && edit::SoftKickMarks(session.Document(), modelIndex, soft.clip, id, kick.id).empty())
            NoteText(T("soft.kick.unmarked"));
        ImGui::Unindent();
        ImGui::PopID();
        if (!changed && !here && !remove)
            continue;
        settle();
        if (remove) {
            session.Commit(edit::RemoveSoftKick(session.Document(), modelIndex, id, kick.id));
            soft.kick = 0;
            soft.kicking = false;
        } else if (here) {
            std::vector<f32> marks = edit::SoftKickMarks(session.Document(), modelIndex, soft.clip, id, kick.id);
            marks.push_back(static_cast<f32>(soft.ms) / 1000.0f);
            session.Commit(edit::SetSoftKickMarks(session.Document(), modelIndex, soft.clip, id, kick.id, marks));
        } else {
            session.Commit(edit::SetSoftKick(session.Document(), modelIndex, id, kick));
        }
        return true;
    }
    return false;
}

void SoftEditor::BuildSquash(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    wem::SoftSquash& squash = *value.squash;
    const bool wasAuto = squash.mode == wem::SoftSquashMode::Auto;
    if (held(Choose("soft.squash.mode", squash.mode, kMode))) {
        // Keyed has no motion to read an axis from.
        if (wasAuto && squash.axis == wem::SoftAxis::Motion)
            squash.axis = wem::SoftAxis::Up;
    }
    Tip("soft.squash.mode.tip");
    const bool automatic = squash.mode == wem::SoftSquashMode::Auto;
    if (automatic) {
        held(Share("soft.effect.amount", value.amount, 0.0f, 2.0f));
        Tip("soft.squash.amount.auto.tip");
    } else {
        held(Share("soft.effect.amount", value.amount, -1.0f, 1.0f));
        Tip("soft.squash.amount.keyed.tip");
    }
    const Option axes[] = {{static_cast<int>(wem::SoftAxis::Motion), "soft.axis.motion", automatic},
                           {static_cast<int>(wem::SoftAxis::Up), "soft.axis.up"},
                           {static_cast<int>(wem::SoftAxis::Bone), "soft.axis.bone"},
                           {static_cast<int>(wem::SoftAxis::X), "soft.axis.x", false},
                           {static_cast<int>(wem::SoftAxis::Y), "soft.axis.y", false},
                           {static_cast<int>(wem::SoftAxis::Z), "soft.axis.z", false},
                           {static_cast<int>(wem::SoftAxis::Auto), "soft.axis.auto", false}};
    held(Choose("soft.axis", squash.axis, axes));
    Tip("soft.axis.tip");
    if (squash.axis == wem::SoftAxis::Bone)
        BuildAxisBone(session, squash.axisBone, held);
    if (automatic) {
        held(Share("soft.squash.stretch", squash.stretch, 0.0f, 1.0f));
        Tip("soft.squash.stretch.tip");
        held(Share("soft.squash.squash", squash.squash, 0.0f, 1.0f));
        Tip("soft.squash.squash.tip");
        held(Share("soft.squash.turning", squash.turning, 0.0f, 1.0f));
        Tip("soft.squash.turning.tip");
        held(Number("soft.squash.drag", squash.drag, 0.0f, 1.0f, "%.2f"));
        Tip("soft.squash.drag.tip");
        held(Number("soft.squash.windup", squash.windUp, 0.0f, 1.0f, "%.2f"));
        Tip("soft.squash.windup.tip");
        held(Number("soft.squash.smoothing", squash.smoothing, 0.02f, 0.3f, "%.2f s"));
        Tip("soft.squash.smoothing.tip");
    }
    held(Choose("soft.squash.anchor", squash.anchor, kAnchor));
    Tip("soft.squash.anchor.tip");
}

} // namespace whiteout::flakes
