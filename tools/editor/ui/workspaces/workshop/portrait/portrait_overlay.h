#pragma once

// ============================================================================
// The Workshop's Portrait Maker in the viewport: a viewfinder. The view looks
// through the portrait camera exactly as the game's console portrait does —
// the frame the game shows, centred where the projection is, the rest masked
// — and moving the view moves that camera: a right drag orbits it about what
// it looks at, a left or middle drag slides it, the wheel walks it in and out
// and Shift with the wheel zooms its lens. Each move is one journal entry.
//
// While the tool is up the document's scene is lit as the portrait is
// (`CPortraitButton`): the DNCLordaeronPortrait rig and the portrait
// environment map. Whatever the tool changed — that lighting, the view and the
// sequence it started on — goes back when it closes, unless the user changed
// it since.
// ============================================================================

#include "renderer/camera.h"
#include "settings_ini.h"
#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/nodes/tree.h>

#include <optional>
#include <string>

namespace whiteout::flakes {

struct UiContext;
class ViewerApp;
struct WorkshopState;

namespace edit {
class EditSession;
struct PortraitFrame; // portrait.h
} // namespace edit

class PortraitOverlay {
public:
    explicit PortraitOverlay(UiContext& ctx);

    void Build();

    bool WantsMouse() const {
        return wantsMouse_;
    }
    /// The view is a portrait camera's, which the view cube must not turn.
    bool Driving() const {
        return driving_;
    }
    /// The user's lighting where the tool holds its own, for the settings file.
    HeldSettings Held() const;
    /// Give back everything the tool holds, as closing it would.
    void Release();

    /// The camera the tool looks through: the one picked, by name, else the
    /// first, or none — of the cameras @p profile's file holds (`CameraNodes`).
    static u32 CameraOf(const ::whiteout::models::wem::NodeTree& tree, const WorkshopState& ws,
                        ::whiteout::models::wem::ProfileId profile);
    /// The tool's camera as it is shown: a field being dragged, else the
    /// viewfinder's move not yet journalled, else the document's. Every edit
    /// is made on this, so none takes back another.
    static const ::whiteout::models::wem::Node& ShownCamera(const ::whiteout::models::wem::NodeTree& tree,
                                                          const WorkshopState& ws, u32 camera);
    /// Replace the tool's camera with @p value, journalled. @p value is made
    /// on `ShownCamera`, so the viewfinder's open move goes with it. False when
    /// it changed nothing.
    static bool CommitCamera(ViewerApp& app, u32 node, ::whiteout::models::wem::Node value);
    /// Journal the viewfinder's open move now: before the tool looks through
    /// another camera, or the nodes renumber.
    static void CommitPending(ViewerApp& app);
    /// A new camera on the subject as the game's own portraits sit. It becomes
    /// the tool's and the portrait's: the first camera, the one the game uses.
    static void NewCamera(ViewerApp& app);
    /// The tool's camera aimed again at the subject's head from where it looks
    /// now, the subject filling the frame; a new camera when there is none.
    static void FrameSubject(ViewerApp& app);
    /// Whether the model has a camera for the tool to work on.
    static bool HasCamera(ViewerApp& app);

private:
    struct Frame {
        ImVec2 min{0, 0};
        ImVec2 max{0, 0};
        /// The frame's share of the view's height.
        f32 share = 1.0f;
    };
    /// The game's frame, @p aspect wide for its height, as large as the view
    /// has room for.
    Frame FrameRect(f32 aspect) const;
    void Begin(u32 scene, ::whiteout::models::wem::ProfileId profile);
    void End();
    /// Warcraft III's portrait rig and environment map, or StarCraft's
    /// portrait and menu rig (`LightingMode::Glue`).
    void HoldLighting(bool wanted, bool warcraft);
    void Navigate(edit::EditSession& session, WorkshopState& ws, u32 camera);
    /// @p movable: the mouse moves this camera, and the view says how.
    void Draw(const Frame& frame, const edit::PortraitFrame& game, bool hasCamera, bool movable,
              const char* warning) const;

    UiContext& ctx_;
    bool wantsMouse_ = false;
    bool driving_ = false;

    /// What the tool took over in its document's scene, to give back.
    struct Hold {
        u32 scene = 0;
        renderer::Camera camera;
        std::optional<i32> preset;
        bool locked = false;
        /// The view was the camera's at some point, so it goes back.
        bool drove = false;
        i32 sequence = -1;
        i32 picked = -1;
        bool lit = false;
        std::string dnc;
        std::string dncHeld;
        LightingMode lighting = LightingMode::InGame;
        IblMode ibl = IblMode::DayNight;
        /// The mode the tool lit in.
        LightingMode litMode = LightingMode::InGame;
    };
    std::optional<Hold> held_;

    /// The drag making the move not yet journalled (`WorkshopState::
    /// portraitPending`), and how long the wheel has been still.
    enum class Drag : u8 { None, Orbit, Pan };
    Drag drag_ = Drag::None;
    ImGuiMouseButton dragButton_ = ImGuiMouseButton_Left;
    f32 wheelIdle_ = 0.0f;
};

} // namespace whiteout::flakes
