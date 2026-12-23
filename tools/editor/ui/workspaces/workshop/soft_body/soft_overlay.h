#pragma once

// ============================================================================
// The Workshop's Soft Body view (EDIT_MODE_SOFTBODY_DESIGN.md §4.3, §5.1).
//
// With *Choose points* armed, the Mesh workspace's own polygon selection is
// picked here through the element levels' views, as the cloth's *Choose faces*
// picks it in Physics: a click, a marquee or a lasso, a double-click's
// connected part, a brush. Or by whole meshes, as the Fracture's view picks
// its own: the one under the pointer lit, a click its every face. The points
// of the chosen faces are the region.
//
// With a body: its points tinted by softness, or by how many lanes their
// weights leave them (§5.3); its lumps, each drawn by its kind, the picked one
// repainted; the parts it keeps clear of; and the softness brush. A click on a
// soft point picks its body. Z frames the region; Esc steps back.
//
// At the strip's playhead the body is drawn where its lumps put it: a line
// joins where a lump's carrier has it to where the effects put it, and *The
// goal* dots where the effects ask each point to be. The picked effect's place
// is a disc on the surface: its middle is dragged over the body, its rim sizes
// it, and with *Place on the body* armed a click puts it there.
//
// A picked Drip's sites are drops (§8.6): one is dragged over the body, Delete
// takes the picked one away, and with *Place sites* armed a click adds one. A
// picked Bulge's line is drawn over the surface, a click a point.
// ============================================================================

#include "camera_project.h"
#include "edit/physics_edits.h"
#include "ui/services/physics_cloth_tool.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/physics/soft_region.h>

#include <imgui.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class ViewerApp;
class ElementOverlay;

namespace edit {
class EditSession;
struct SoftState;
} // namespace edit

class SoftOverlay {
public:
    SoftOverlay(UiContext& ctx, ElementOverlay& elements);

    void Build();

    bool WantsMouse() const {
        return wantsMouse_;
    }
    /// A place is being dragged, or its rim: the effect it is of is held
    /// (`edit::SoftEffectHold`) until the button is let go.
    bool Dragging() const {
        return placeDrag_ != PlaceDrag::None;
    }

    /// The chosen faces' points, a part a mesh, in the document's numbering:
    /// what Make takes. Made again when the selection or the document moves.
    const std::vector<::whiteout::models::wem::SoftMeshPoints>& Chosen(edit::EditSession& session);

    // The ways to choose (§5.1), over every mesh the levels offer; each
    // replaces the choice unless @p add.
    void ChooseModel(edit::EditSession& session);
    void ChooseMeshes(edit::EditSession& session, std::span<const u32> meshes, bool add);
    /// @p meshes' faces out of the choice.
    void LetMeshesGo(edit::EditSession& session, std::span<const u32> meshes);
    /// Per mesh, whether the view shows it: what a choice can take.
    std::vector<u8> Pickable(edit::EditSession& session) const;
    /// The meshes a row of the panel's lists is on, lit in the view for the
    /// frame as the one a click would take is: a body's, or one mesh.
    void LightFromList(std::span<const u32> meshes) {
        listed_.assign(meshes.begin(), meshes.end());
    }
    /// @p slots' faces into the choice, or with @p on false out of it.
    void ChooseMaterials(edit::EditSession& session, std::span<const u32> slots, bool on);
    /// Per material slot, how much of what it draws is chosen: 0 none, 1 some
    /// of it, 2 all of it.
    std::vector<u8> MaterialsChosen(edit::EditSession& session) const;
    /// The faces whose points take at least half their weight from @p bones.
    void ChooseBones(edit::EditSession& session, std::span<const u32> bones, bool add);
    /// A saved selection's faces, or the faces its points enclose.
    void ChooseSaved(edit::EditSession& session, const std::string& set, bool add);
    /// Grow, Shrink, None, Invert, Linked, on the chosen faces.
    void Command(edit::EditSession& session, edit::ElementCommand command);
    /// A stroke in flight is put back: the brush was put down, or the body went.
    void EndStroke(edit::EditSession& session, bool commit);

    /// The view's points of the body the panel is on, made again when the
    /// document moves, with the parts found in or against its solid.
    void EnsurePoints(edit::EditSession& session, u32 body);
    /// The sites of that body's Drip, read again when the document moves.
    void EnsureSites(edit::EditSession& session, u32 body);
    /// Site @p site of the body's Drip taken away with its strand, as one
    /// entry. False when the body's Drip has no such site.
    bool RemoveSite(edit::EditSession& session, u32 site);
    /// Delete: the picked site. False when none is picked.
    bool DeleteSite();

    /// Z: the camera to the body's points, else to the chosen ones, with
    /// @p margin of their box's size left around them.
    void FrameRegion(f32 margin = 0.0f);
    /// Esc: the place put down, then the picked lump let go, then the brush put
    /// down, then the choosing.
    void StepBack();

private:
    enum class PlaceDrag : u8 { None, Move, Rim };

    void StandDown(edit::EditSession* session);
    /// The mesh a click would take whole, with the ones a list's row is on,
    /// lit as the Fracture's view lights its own; none puts the light out.
    void LightMesh(u32 mesh);
    /// The picked effect's place as a disc, and which of its handles the
    /// pointer is on.
    void DrawPlace(edit::EditSession& session);
    /// Its handles and the armed click. True when it has the mouse.
    bool RunPlace(edit::EditSession& session, bool blocked);
    /// The body's Jiggle's kicks, each an arrow that ends at its place, while
    /// the Jiggle or one of them is picked.
    void DrawKicks(edit::EditSession& session);
    /// The armed click that puts the picked kick on the body. True when it has the mouse.
    bool RunKick(edit::EditSession& session, bool blocked);
    /// The picked Drip's sites, each a drop.
    void DrawSites(edit::EditSession& session);
    /// A drop dragged over the body, and the armed click that adds one. True
    /// when it has the mouse.
    bool RunSites(edit::EditSession& session, bool blocked);
    /// The picked Bulge's line over the surface.
    void DrawLine(edit::EditSession& session);
    /// The armed clicks that draw it. True when it has the mouse.
    bool RunLine(edit::EditSession& session, bool blocked);
    /// The soft face under @p mouse as the view draws it, of @p only or of any
    /// body (0): where on it, as a place is stored, and whose it is. Mesh
    /// @p without is passed over: a Drip's strands are not where one hangs.
    /// @p hit receives where the view has it, in render space.
    bool PickSoft(const edit::EditSession& session, u32 only, ImVec2 mouse,
                  ::whiteout::models::wem::SoftPlace& place, u32* body, u32 without = ~0u,
                  Vector3f* hit = nullptr) const;
    void ChooseFacesOf(edit::EditSession& session, const std::vector<std::vector<u32>>& faces, bool add);
    void Draw(edit::EditSession& session);
    void RunBrush(edit::EditSession& session, bool blocked);
    void RunPick(edit::EditSession& session, bool blocked);
    /// Where the view has point @p vertex of @p mesh, in render space: where
    /// the lumps put it this frame, else its bind position.
    Vector3f PointAt(const ::whiteout::models::wem::Model& model, u32 mesh, u32 vertex) const;

    UiContext& ctx_;
    ElementOverlay& elements_;
    ClothFaceTool chooser_;
    tools::CameraProjection camera_;
    Matrix44f toRender_ = Matrix44f::identity();
    bool wantsMouse_ = false;

    struct Key {
        u64 session = 0;
        u32 generation = ~0u;
        u32 selection = ~0u;
        bool operator==(const Key&) const = default;
    };
    Key chosenKey_;
    std::vector<::whiteout::models::wem::SoftMeshPoints> chosen_;

    /// The lump under the pointer: its index in the body shown, or none.
    u32 hovered_ = ~0u;
    /// Where each lump of the body shown is drawn, in pixels; off screen is unset.
    std::vector<ImVec2> lumpAt_;
    std::vector<u8> lumpSeen_;

    /// The tool was up last frame: what it holds is put back when it goes.
    bool up_ = false;
    /// The actor whose geosets hold the hovered mesh's light, or 0.
    u32 litActor_ = 0;
    /// What the panel's lists asked lit, until the next frame draws it.
    std::vector<u32> listed_;
    /// The picked effect's place this frame, in render space and in pixels.
    struct PlaceView {
        bool valid = false;
        Vector3f at{0, 0, 0};
        Vector3f normal{0, 0, 1};
        f32 radius = 0.0f;
        ImVec2 centre{0.0f, 0.0f};
        ImVec2 rim{0.0f, 0.0f};
    } place_;
    PlaceDrag placeHover_ = PlaceDrag::None;
    PlaceDrag placeDrag_ = PlaceDrag::None;
    /// Where the handle in the hand was pressed, and whether the pointer has
    /// left there: until it has, nothing is tried.
    ImVec2 placeDown_{0.0f, 0.0f};
    bool placeMoved_ = false;
    /// The session the gestures in flight belong to: another one, and they are dropped.
    u64 session_ = 0;

    /// Where each site of the picked Drip is drawn, in pixels; off screen is
    /// unset. The one under the pointer, or none.
    std::vector<ImVec2> siteAt_;
    std::vector<u8> siteSeen_;
    u32 siteHover_ = ~0u;
    /// A drop in the hand: which, where it was pressed, where the pointer has
    /// it on the body, and whether it has left where it was.
    u32 siteDrag_ = ~0u;
    ImVec2 siteDown_{0.0f, 0.0f};
    ::whiteout::models::wem::SoftPlace siteTo_;
    bool siteMoved_ = false;

    /// A softness stroke in flight: what it journals, and where it last
    /// dabbed, once it has.
    bool stroking_ = false;
    bool strokeFirst_ = false;
    edit::PhysicsState strokeBefore_;
    u32 strokeBody_ = 0;
    ImVec2 lastDab_{0.0f, 0.0f};
};

} // namespace whiteout::flakes
