#include "edit/edit_scope.h"

#include "documents/document.h"
#include "io/mdx_model_adapter.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "renderer/model/model_instance.h"
#if WDX_ENABLE_M3
#include "io/m3/m3_model_adapter.h"
#endif
#if WDX_ENABLE_D2R
#include "io/d2r/d2r_model_adapter.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_model_adapter.h"
#endif
#if WDX_ENABLE_D4
#include "io/d4/d4_model_adapter.h"
#endif

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace whiteout::flakes::edit {

const char* EditRefusalKey(EditRefusal refusal) {
    switch (refusal) {
    case EditRefusal::Profile:
        return "edit.refused.profile";
    case EditRefusal::Derived:
        return "edit.refused.derived";
    case EditRefusal::Retargeted:
        return "edit.refused.retargeted";
    case EditRefusal::NoModel:
        return "edit.refused.no_model";
    case EditRefusal::ViewOnly:
        return "edit.refused.view_only";
    case EditRefusal::ShowOnly:
        return "edit.refused.show_only";
    case EditRefusal::None:
        break;
    }
    return "";
}

bool EditableProfile(wem::ProfileId profile) {
    return wem::IsWc3(profile) || profile == wem::ProfileId::Generic || wem::IsStarCraft(profile);
}

wem::RigConvention EditedRig(wem::ProfileId profile) {
    return wem::IsStarCraft(profile) ? wem::RigConvention::ExplicitBind : wem::RigConvention::PivotRelative;
}

wem::ProfileId DrawnProfile(wem::ProfileId profile) {
    return profile == wem::ProfileId::Generic ? wem::ProfileId::Wc3Reforged : profile;
}

wem::ProfileId EntryProfile(const wem::Document& document, wem::ProfileId shown, bool hd) {
    // Only a profile of the main profile's game: entering never converts, so a
    // document made for another game is not opened as this one (§3.7).
    const wem::Game game = wem::GameOf(document.defaultProfile);
    const auto ofGame = [&](wem::ProfileId profile) {
        return document.carries(profile) && wem::GameOf(profile) == game;
    };
    if (EditableProfile(shown) && ofGame(shown))
        return shown;
    using enum wem::ProfileId;
    // The file's own game first: a document that carries both is the one it
    // was saved as.
    if (game == wem::Game::StarCraft) {
        for (const wem::ProfileId profile : {document.defaultProfile, Sc2, Heroes})
            if (EditableProfile(profile) && ofGame(profile))
                return profile;
        return wem::ProfileId::Count;
    }
    const std::array<wem::ProfileId, 4> order = hd ? std::array{Wc3Reforged, Wc3Definitive, Wc3Classic, Generic}
                                                   : std::array{Wc3Classic, Wc3Reforged, Wc3Definitive, Generic};
    for (const wem::ProfileId profile : order)
        if (ofGame(profile))
            return profile;
    return wem::ProfileId::Count;
}

bool CarriesWc3Hd(const wem::Document& document) {
    return document.carries(wem::ProfileId::Wc3Reforged) || document.carries(wem::ProfileId::Wc3Definitive);
}

EditRefusal EditRefusalFor(const wem::Document& document, wem::ProfileId profile) {
    if (!EditableProfile(profile))
        return EditRefusal::Profile;
    if (document.models.empty())
        return EditRefusal::NoModel;
    if (!document.carries(profile))
        return EditRefusal::Derived;
    // A Warcraft III rig keeps its pivots under StarCraft II (design D2): the
    // view restates it exactly and adds no node. The other way may add
    // `_stretch` helpers the drawn file cannot number, so the move to Warcraft
    // III restates the document itself (`MoveRestatesRig`).
    const wem::RigConvention rig = document.models.front().nodes.rig;
    if (rig != EditedRig(profile) && !(wem::IsStarCraft(profile) && rig == wem::RigConvention::PivotRelative))
        return EditRefusal::Retargeted;
    return EditRefusal::None;
}

EditRefusal EditRefusalForLoaded(const DocumentState& state, const renderer::model::Actor* actor,
                                 bool hd, wem::ProfileId* profile) {
    const auto answer = [&](EditRefusal refusal, wem::ProfileId id) {
        if (profile)
            *profile = id;
        return refusal;
    };

    // Asked of the document the tab was OPENED from, not of the adapter: a
    // `.wem` of an `.m3` opened as Warcraft III is drawn through an
    // `MdxModelAdapter` too, and that is exactly the retarget the rule forbids.
    const auto ofDocument = [&] {
        const wem::Document& document = state.interchangeDocument->document;
        const wem::ProfileId id = EntryProfile(document, state.interchangeProfile, hd);
        return answer(id == wem::ProfileId::Count ? EditRefusal::Profile : EditRefusalFor(document, id), id);
    };
    if (!actor || !actor->animation.HasSource()) {
        // A file being opened has no actor yet: this decides who makes it.
        if (state.interchangeDocument)
            return ofDocument();
        return answer(EditRefusal::NoModel, wem::ProfileId::Count);
    }
    const auto* source =
        dynamic_cast<const renderer::model::IModelSource*>(actor->animation.Source().get());
#if WDX_ENABLE_D2R
    // A model that exports through WEM but has no Edit Mode: said as such
    // rather than as "no model here", which would be the wrong reason.
    if (dynamic_cast<const io::D2rModelAdapter*>(source) != nullptr)
        return answer(EditRefusal::ViewOnly, wem::ProfileId::Count);
#endif
#if WDX_ENABLE_OVERWATCH
    if (dynamic_cast<const io::OwModelAdapter*>(source) != nullptr)
        return answer(EditRefusal::ViewOnly, wem::ProfileId::Count);
#endif
#if WDX_ENABLE_D4
    // Diablo IV exports as D2R does (design P9); a `.prt` opened alone does
    // not, so "view only"'s promise of an export would be false for it.
    if (dynamic_cast<const io::D4ModelAdapter*>(source) != nullptr)
        return answer(io::CanExportModelToWem(*source) ? EditRefusal::ViewOnly : EditRefusal::ShowOnly,
                      wem::ProfileId::Count);
#endif
    // An effect is not a model: `CanExportModelToWem` already says so, and
    // answering "the profile is out of scope" for a `.pkb` would be a lie about
    // which condition failed.
    if (!source || !io::CanExportModelToWem(*source))
        return answer(EditRefusal::NoModel, wem::ProfileId::Count);

    if (state.interchangeDocument)
        return ofDocument();

    if (dynamic_cast<const io::MdxModelAdapter*>(source) != nullptr) {
        // `fromMdx` declares up to two profiles and produces a `PivotRelative`
        // tree, so conditions two and three hold by construction and the render
        // mode picks which generation (§2).
        return answer(EditRefusal::None,
                      hd ? wem::ProfileId::Wc3Reforged : wem::ProfileId::Wc3Classic);
    }
#if WDX_ENABLE_M3
    // `fromM3` builds an `ExplicitBind` tree of the game the file was read
    // out of, or the one its version names (EDIT_MODE_SC2_PROFILE_PLAN.md P8).
    if (const auto* m3 = dynamic_cast<const io::M3ModelAdapter*>(source)) {
        const i32 version = m3->SourceModel().getVersion();
        return answer(EditRefusal::None, state.sourceGame != wem::ProfileId::Count
                                             ? state.sourceGame
                                             : wem::M3Converter::ProfileForVersion(
                                                   version < 0 ? 30u : static_cast<u32>(version)));
    }
#endif
    return answer(EditRefusal::Profile, wem::ProfileId::Count);
}

CameraConvention CameraConventionOf(wem::ProfileId profile) {
    CameraConvention convention;
    switch (profile) {
    case wem::ProfileId::Sc2:
    case wem::ProfileId::Heroes:
        convention.aimsAtTarget = false;
        convention.diagonalFov = false;
        convention.fovByRecord = true;
        convention.forward = Vector3f{0, 0, -1};
        convention.up = Vector3f{-1, 0, 0};
        break;
    case wem::ProfileId::Generic:
        convention.aimsAtTarget = false;
        convention.diagonalFov = false;
        convention.forward = Vector3f{-1, 0, 0};
        convention.up = Vector3f{0, 0, 1};
        break;
    default:
        // Warcraft III and WoW; Diablo III has no cameras of its own, and one
        // made in the editor is made with a target.
        break;
    }
    return convention;
}

f32 VerticalFovOf(const CameraConvention& convention, const wem::CameraPayload& camera, f32 fov, f32 aspect) {
    aspect = std::max(aspect, 0.01f);
    // The viewer's diagonal projection scales the angle, not its tangent
    // (`perspective_diag_sgcompat`).
    if (convention.diagonalFov)
        return fov / std::sqrt(aspect * aspect + 1.0f);
    if (convention.fovByRecord && !(camera.sc2 && camera.sc2->useVerticalFOV != 0))
        return 2.0f * std::atan(std::tan(0.5f * fov) / aspect);
    return fov;
}

} // namespace whiteout::flakes::edit
