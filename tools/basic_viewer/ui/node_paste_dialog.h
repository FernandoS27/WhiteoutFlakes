#pragma once

// ============================================================================
// Copy and Paste in Nodes and in Mesh (edit/node_clipboard.h): the question a
// paste asks first when what comes from another model draws with materials or
// textures — bring them, link to this model's of the same name, or cancel —
// and, for meshes, how they are skinned there: a bone of their own, copies of
// the bones they had, or this model's bones picked one by one. What it says
// when a paste is refused, and the note each copy and paste leaves at the
// view's foot, so one that changed nothing in sight (a copy, a paste in
// place) is still seen to have happened.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class ElementOverlay;

namespace edit {
enum class PasteBones : u8;
struct PasteOptions;
} // namespace edit

class NodePasteDialog {
public:
    NodePasteDialog(UiContext& ctx, ElementOverlay& elements);

    /// Copy the active model's selected nodes, or in Mesh its selected meshes
    /// or polygons, to the clipboard.
    void Copy();
    /// Paste the clipboard into the active model, asking first when it has to.
    void Request();
    /// One frame: the question, or the refusal, and the note.
    void Build();

private:
    void Paste(const edit::PasteOptions& options);
    void Note(bool paste, std::string text, std::string detail);
    void BuildNote();
    /// The question's body for meshes: materials, then bones; false while an
    /// answer it needs is missing.
    bool BuildMeshQuestion();

    UiContext& ctx_;
    ElementOverlay& elements_;
    bool asking_ = false;
    bool openAsk_ = false;
    /// What the question says (`edit::PasteReview`).
    u32 nodes_ = 0;
    u32 meshes_ = 0;
    u32 slots_ = 0;
    u32 textures_ = 0;
    u32 texturesHere_ = 0;
    /// A mesh paste's answers: whether the materials come too, how the meshes
    /// are skinned, and for Assign, per node of the clipboard, the bone of
    /// ours it becomes (`rows_` are the ones the meshes name; `ours_` the
    /// bones a row may pick).
    bool copyMaterials_ = true;
    edit::PasteBones bones_{};
    std::vector<u32> rows_;
    std::vector<u32> assigned_;
    std::vector<u32> ours_;
    /// The session the question is about; another one up drops it.
    u64 session_ = 0;
    const char* refusal_ = nullptr;
    bool openRefusal_ = false;
    /// The last copy's or paste's note, and when it went up (ImGui's clock).
    std::string note_;
    std::string noteDetail_;
    bool notePaste_ = false;
    f64 noteAt_ = -1.0;
};

} // namespace whiteout::flakes
