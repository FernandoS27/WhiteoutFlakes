#include "edit/edit_scope.h"

#include "documents/document.h"
#include "io/mdx_model_adapter.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "renderer/model/model_instance.h"

#include <whiteout/models/wem/document.h>

#include <array>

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
    case EditRefusal::None:
        break;
    }
    return "";
}

bool EditableProfile(wem::ProfileId profile) {
    return wem::IsWc3(profile) || profile == wem::ProfileId::Generic;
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
    if (document.models.front().nodes.rig != wem::RigConvention::PivotRelative)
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

    if (!actor || !actor->animation.HasSource())
        return answer(EditRefusal::NoModel, wem::ProfileId::Count);
    const auto* source =
        dynamic_cast<const renderer::model::IModelSource*>(actor->animation.Source().get());
    // An effect is not a model: `CanExportModelToWem` already says so, and
    // answering "the profile is out of scope" for a `.pkb` would be a lie about
    // which condition failed.
    if (!source || !io::CanExportModelToWem(*source))
        return answer(EditRefusal::NoModel, wem::ProfileId::Count);

    // Asked of the document the tab was OPENED from, not of the adapter: a
    // `.wem` of an `.m3` opened as Warcraft III is drawn through an
    // `MdxModelAdapter` too, and that is exactly the retarget the rule forbids.
    if (state.interchangeDocument) {
        const wem::Document& document = state.interchangeDocument->document;
        const wem::ProfileId id = EntryProfile(document, state.interchangeProfile, hd);
        if (id == wem::ProfileId::Count)
            return answer(EditRefusal::Profile, id);
        return answer(EditRefusalFor(document, id), id);
    }

    if (dynamic_cast<const io::MdxModelAdapter*>(source) != nullptr) {
        // `fromMdx` declares up to two profiles and produces a `PivotRelative`
        // tree, so conditions two and three hold by construction and the render
        // mode picks which generation (§2).
        return answer(EditRefusal::None,
                      hd ? wem::ProfileId::Wc3Reforged : wem::ProfileId::Wc3Classic);
    }
    return answer(EditRefusal::Profile, wem::ProfileId::Count);
}

} // namespace whiteout::flakes::edit
