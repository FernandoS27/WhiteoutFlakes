#pragma once

// ============================================================================
// The Workshop's Portrait Maker (edit/portrait.h), drawn in the Workshop panel
// as a photo studio: the camera (which one the game looks through, its name),
// its lens (field of view, a 35 mm focal length, the clip planes), where it
// stands and looks, the subject's pose (the sequence the game plays), and the
// studio (the portrait's own lighting, the viewfinder's mask and thirds). The
// viewport is the viewfinder (`PortraitOverlay`). Each change is one undo
// step.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <filesystem>
#include <string>

namespace whiteout::models::wem {
enum class ProfileId : u32; // profile.h
}

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

class PortraitEditor {
public:
    explicit PortraitEditor(UiContext& ctx);

    void Build(edit::EditSession& session);

private:
    void BuildCamera(edit::EditSession& session, u32 camera);
    void BuildLens(edit::EditSession& session, u32 camera);
    void BuildPlace(edit::EditSession& session, u32 camera);
    void BuildPose(::whiteout::models::wem::ProfileId profile);
    void BuildStudio(::whiteout::models::wem::ProfileId profile);

    UiContext& ctx_;
    std::string name_;
    u32 nameOf_ = ~0u;
    bool nameRefused_ = false;
    /// Typed vectors, held while their field is being edited.
    f32 eye_[3] = {};
    f32 target_[3] = {};
    bool eyeActive_ = false;
    bool targetActive_ = false;
    /// The `_Portrait` model beside the file being edited (edit::PortraitSiblingOf),
    /// looked for once a file.
    std::filesystem::path siblingFor_;
    std::filesystem::path sibling_;
};

} // namespace whiteout::flakes
