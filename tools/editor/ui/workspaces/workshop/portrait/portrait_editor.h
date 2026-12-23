#pragma once

// ============================================================================
// The Workshop's Portrait Maker (edit/portrait.h), drawn in the Workshop panel
// as a photo studio: the camera (which one the game looks through, its name),
// its lens (field of view, a 35 mm focal length, the clip planes), where it
// stands and looks, and the subject's pose (the sequence the game plays). The
// viewport is the viewfinder (`PortraitOverlay`), and its Show menu has the
// portrait's lighting, the mask and the thirds. Each change is one undo step.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <filesystem>
#include <string>

namespace whiteout::models::wem {
enum class ProfileId : u32; // profile.h
}

namespace whiteout::flakes {

struct ToolFoot;
struct UiContext;

namespace edit {
class EditSession;
}

class PortraitEditor {
public:
    explicit PortraitEditor(UiContext& ctx);

    void Build(edit::EditSession& session, ToolFoot& foot);
    /// F2: the caret in the camera's name.
    void BeginRename() {
        focusName_ = true;
    }

private:
    void BuildCamera(edit::EditSession& session, u32 camera);
    void BuildLens(edit::EditSession& session, u32 camera);
    void BuildPlace(edit::EditSession& session, u32 camera);
    void BuildPose(::whiteout::models::wem::ProfileId profile);

    UiContext& ctx_;
    std::string name_;
    bool focusName_ = false;
    u32 nameOf_ = ~0u;
    /// Why the name typed was not taken, a catalog key, or null; and the clip
    /// planes', of the camera they were typed on.
    const char* nameWhy_ = nullptr;
    const char* nearWhy_ = nullptr;
    const char* farWhy_ = nullptr;
    u32 lensOf_ = ~0u;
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
