#pragma once

// ============================================================================
// A ribbon for Dear ImGui: the Office-style top strip — a slim menu row, a body
// of captioned groups of large icon buttons, and a rail of mode tabs down the
// left edge with the application button at its head.
//
// ImGui ships no such widget and no third-party one is maintained (the wiki's
// extension list has toolbars, not ribbons), so this is the extension: plain
// ImGui calls plus a draw list, no new render state, nothing the hosts do not
// already link.
//
// Every size derives from ImGui::GetFrameHeight(), so the ribbon follows the
// host's DPI scale the way the rest of the UI does. The icons are drawn rather
// than typed for the same reason WhiteoutFlakes' old toolbar drew its transport
// glyphs: the hosts bake ONE static font atlas, so an icon font would be a
// second TTF merged into it and still missing on the Roboto fallback.
//
// One ribbon per frame: the group/caption geometry lives in file-static state
// that BeginRibbon resets.
//
// Shape of a frame:
//
//     if (ui::BeginRibbonRail()) {                  // the left column
//         ui::RailTile("##file");
//         ui::RailTab("##preview", Icon::Cube, "Preview", true);
//     }
//     ui::EndRibbonRail();
//
//     if (ui::BeginRibbon()) {                      // the strip to its right
//         if (ui::BeginRibbonMenus()) { ...menus...; ui::EndRibbonMenus(); }
//         ui::BeginRibbonGroup("Document");
//         ui::RibbonButton("##open", Icon::Open, "Open");
//         ui::EndRibbonGroup();
//     }
//     ui::EndRibbon();
// ============================================================================

#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <functional>

namespace whiteout::flakes::ui {

// ---- Icons ----

/// The ribbon's glyph set. Vector shapes, scaled to the button asking for them
/// and drawn in the theme's text colour unless a caller overrides it.
enum class Icon {
    None,
    Logo,   ///< The host's own mark as a glyph: a snowflake. The application tile draws its own.
    File,   ///< A page with a folded corner.
    Open,   ///< A folder.
    Save,   ///< A floppy disk, still what "save" looks like.
    Export, ///< An arrow leaving a tray.
    Frames, ///< Two offset cards: a sequence of images.
    Play,
    Pause,
    Restart,
    Tracks,   ///< Stacked bars: a timeline's track list.
    Settings, ///< A gear.
    Storage,  ///< A cylinder: an archive to browse.
    Person,   ///< A head and shoulders: what a character is wearing.
    Cube,     ///< A wireframe box: the 3D view.
    Nodes,    ///< A parent box over two children: the node hierarchy.
    Edit,     ///< A hammer raised over an anvil: into the editor.
    Move,     ///< A three-axis cross.
    Rotate,   ///< A ring around an axis.
    Undo,     ///< An arrow curving back on itself.
    Redo,     ///< The same arrow, mirrored.
    Delete,   ///< A bin.
    Link,     ///< Two links of a chain, closed on each other.
    Unlink,   ///< The same two, pulled apart.
    List,     ///< Three rows, two indented under the first: a tree as a list.
    Material, ///< A disc with a highlight crescent: a shaded sample sphere.
    Texture,  ///< A two-by-two checker.
    Copy,     ///< Two offset pages.
    Purge,    ///< A bin with a sweep line, so it does not read as Delete's.
    Animation, ///< A figure in mid-stride: a model in motion.
    Scale,    ///< A box in the corner of a larger one, an arrow between them.
    Extents,  ///< Corner brackets round a solid box: a model and its bounds.
    Curve,    ///< An S-curve through a key whose two handles stand out on a line.
    // The Curve Editor's, where a key is the graph's dot.
    MoveKeys,      ///< A key with an arrowhead each way: in time and in value.
    MoveKeysTime,  ///< A key with arrowheads left and right: in time only.
    MoveKeysValue, ///< A key with arrowheads up and down: in value only.
    AddKey,        ///< A key on a curve, and a plus.
    ScaleTime,     ///< A double arrow between two upright bars: a span stretched.
    ScaleValues,   ///< The same on its side.
    TangentSmooth, ///< Three keys, a curve bending through the middle one along its handle.
    TangentFlat,   ///< The same keys, the curve level at each and the handle flat.
    TangentLinear, ///< The same keys joined by straight lines.
    Normalize,     ///< A wave filling the band between two rules.
    FrameKeys,     ///< Corner brackets round a curve: fit it to the view.
    KeyedOnly,     ///< A key's diamond: only what is keyed.
    Pointer,       ///< A mouse pointer: what is selected in the view.
    KeyProperties, ///< A key beside the lines of a form.
    // A timeline's transport, beside Play and Pause, in 3ds Max's shapes.
    Stop,        ///< A square.
    GoStart,     ///< A bar, then two triangles pointing at it.
    GoEnd,       ///< Two triangles, then the bar they point at.
    StepBack,    ///< One triangle pointing back at a bar.
    StepForward, ///< A bar, then one triangle pointing away from it.
    PrevKey,     ///< A triangle pointing back, then a key.
    NextKey,     ///< A key, then a triangle pointing on.
    // The Mesh workspace's.
    Mesh,  ///< A quad cut into four triangles, its corners dotted.
    Merge, ///< Two small outlines flowing into one larger one.
    // The Skin workspace's (EDIT_MODE_SKIN_DESIGN.md §2.3).
    Skin,     ///< A bone inside the faint envelope of what it moves.
    Paint,    ///< A brush over a gradient.
    Envelope, ///< A capsule with a dashed inner capsule.
    Pose,     ///< A bent joint.
    Rigid,    ///< A solid block over a bone.
    Auto,     ///< The capsule with a spark.
    // The node wheel's two view states (EDIT_MODE_WHEEL_PLAN.md §3).
    Hidden, ///< An eye with a slash through it.
    Frozen, ///< A padlock, shackle closed.
    SeeThrough, ///< Two squares overlapping, the front one a pane the back shows through.
    // The Profiles workspace's.
    Profiles, ///< Three sheets stacked over one another, the top one solid: sets, one active.
    // The Skin workspace's ribbon, panel and wheel (EDIT_MODE_SKIN_UX_DESIGN.md
    // §3.6). What a click picks:
    PickPoint,  ///< A triangle with one corner a large dot.
    PickFace,   ///< A filled triangle between two outlined ones.
    PickIsland, ///< A filled piece apart from an outlined one: one connected part.
    PickMesh,   ///< The mesh quad, filled.
    // What a drag draws:
    RegionBox,   ///< A dashed rectangle.
    RegionLasso, ///< A dashed free loop and its tail.
    RegionBrush, ///< A brush ring over three dots.
    Visible,     ///< An open eye: what `Hidden` is with the slash taken off.
    // The selection's commands:
    SelectAll,    ///< A dashed frame full of dots.
    SelectNone,   ///< The same frame, empty.
    SelectInvert, ///< The frame, one half of its diagonal filled.
    Grow,         ///< A dot and four heads pointing away from it.
    Shrink,       ///< A dot and four heads pointing at it.
    Islands,      ///< Two separate filled pieces.
    ByBone,       ///< A bone with dots round it.
    MirrorSelect, ///< Dots, and their outlines across a dashed line.
    Sets,         ///< A sheet with a bookmark hung from its top edge.
    // The weight commands:
    Smooth,        ///< A hard step, and the ramp that softens it.
    RemoveBone,    ///< A bone and a minus.
    ReplaceBone,   ///< Two bones and an arrow from one to the other.
    MirrorWeights, ///< A solid wedge and its outline across a dashed line.
    Soften,        ///< Two blocks joined by fading rungs.
    Prune,         ///< Three bars, the smallest struck through.
    Limit,         ///< Five bars, the fifth faint.
    Unify,         ///< Two dots drawn into one.
    NewPart,       ///< A bone and a plus.
    LockPoints,    ///< A padlock over dots.
    UnlockPoints,  ///< An open padlock over dots.
    Unlocked,      ///< A padlock, shackle open.
    // Generate's:
    Paste,        ///< A clipboard.
    PasteNearest, ///< A clipboard and a target.
    Transfer,     ///< An arrow from one outline into another.
    Lods,         ///< Three triangles, each smaller than the last: a level-of-detail ladder.
    Heat,         ///< A flame.
    Geodesic,     ///< A grid of cells, a band of them filled.
    // The brush's modes and options:
    BrushAdd,        ///< The brush ring with a plus.
    BrushSubtract,   ///< ... a minus.
    BrushSet,        ///< ... an equals sign.
    BrushSmooth,     ///< ... a wave.
    BrushSharpen,    ///< ... a peak.
    Symmetry,        ///< Two outlines alike across a dashed line.
    FrontFaces,      ///< A face and the normal standing off it.
    Through,         ///< A ring cutting two layers.
    FalloffSmooth,   ///< A bell.
    FalloffLinear,   ///< A tent.
    FalloffConstant, ///< A box.
    // The weight views:
    ViewBone,       ///< A ramp bar filling from faint to full.
    ViewInfluences, ///< Three overlapping discs of different weight.
    ViewCount,      ///< Columns of one, two, three and four dots.
    ViewProblems,   ///< A warning triangle.
    ViewStretch,    ///< Two heads pulling apart between two bars.
    // The pose strip's and the wheel's:
    Stress,    ///< A lightning bolt.
    BonesHere, ///< A bone, and a pointer under it.
    SetWeight, ///< A bar filled to a level, a mark over the level.
    Cross,     ///< An x: take this away.
    // The Mesh workspace's levels and tools (EDIT_MODE_MODELLING_DESIGN.md §5.1).
    MeshLevel,     ///< A quad, filled: whole meshes.
    Vertex,        ///< The quad faint, one corner a large dot.
    Edge,          ///< The quad faint, one side solid.
    Border,        ///< An open surface: its outer loop solid, the open side dashed.
    Polygon,       ///< Two quads, one filled.
    Extrude,       ///< A face lifted off its footprint on walls, an arrow up.
    Inset,         ///< A quad, a filled one inside it, their corners joined.
    Hinge,         ///< A flap swung up off its footprint, the hinge edge solid.
    Chamfer,       ///< A square with a corner cut, the cut solid.
    Collapse,      ///< Three points drawn into one.
    TargetWeld,    ///< A point, an arrow, and the ringed point it lands on.
    Weld,          ///< Two points drawn together inside a threshold ring.
    Remove,        ///< A quad whose diagonal is dashed away, and a minus.
    Cap,           ///< A rim and the lid across it.
    Flip,          ///< A face and its normal, turned round.
    Turn,          ///< A quad whose diagonal swings to the other corners.
    ToQuads,       ///< Two triangles, an arrow, a quad.
    ToPolygons,    ///< A fan of triangles, an arrow, one polygon.
    Triangulate,   ///< A polygon cut into its triangles.
    Retopology,    ///< A round outline, a quad grid bending to follow it.
    Hard,          ///< Two planes meeting at a sharp crease.
    Soft,          ///< The same meeting in a curve.
    SnapVertex,    ///< A crosshair round a point, an arrow into it.
    Connect,       ///< Two edges, and a new one between them.
    LoopCut,       ///< A strip of quads and a dashed loop across it.
    InsertVertex,  ///< An edge with a dot on it, and a plus.
    Cut,           ///< A zigzag across a quad.
    Slice,         ///< A dashed plane across a box.
    Bridge,        ///< Two separate pieces and the walls between them.
    CreatePolygon, ///< Dots joined into a polygon, and a plus.
    Detach,        ///< A piece pulled off a surface.
    Symmetrize,    ///< A solid half, and its outline across a dashed axis.
    Primitive,     ///< A box and a ball: something new.
    PreserveUvs,   ///< A checker pinned under a point.
    EdgeSlide,     ///< An edge and an arrow along the edge beside it.
    MakePlanar,    ///< Points pressed down onto one line.
    // The Nodes workspace's T-pose (EDIT_MODE_TPOSE_DESIGN.md §6).
    TPose, ///< A figure with its arms level and its legs straight.
    // The Animations workspace's clip list.
    Sequences, ///< Three clips one after another, each a row lower.
    // The Mesh workspace's Control Gizmo and Mirror, after the rest so no value moves.
    Lattice, ///< A box of control points, one corner pulled out and the edges bent with it.
    Mirror,  ///< Two solid halves facing each other across a dashed axis, an arrow over it.
    // The Physics workspace (WEM_PHYSICS_DESIGN.md §9), after the rest so no value moves.
    Physics, ///< Newton's cradle: three balls hanging from a bar, the fourth swung out.
    Capsule, ///< One capsule, its axis drawn through it.
    Cloth,   ///< A sheet hanging from a pinned bar, its hem blowing.
    Pin,     ///< A push pin.
    // The Physics workspace's shapes, joints and tools
    // (EDIT_MODE_PHYSICS_REDESIGN.md §10), after the rest so no value moves.
    // The mesh tools already own `Hinge` and `Weld`, hence `Joint`.
    Sphere,        ///< A ball, its equator faint.
    PhysBox,       ///< A box seen from a corner.
    Cylinder,      ///< A can: two rims and its sides.
    Hull,          ///< An irregular hull, two facets marked.
    TriMesh,       ///< A triangle cut into three.
    ConeTwist,     ///< A cone from its apex, a twist arrow round its axis.
    JointHinge,    ///< Two bars on a pin, the arc they open through.
    JointBall,     ///< A ball in its socket.
    JointWeld,     ///< Two bars overlapped and welded.
    JointSlider,   ///< A block on a rail, both ways.
    JointDistance, ///< Two points held apart by a spring.
    Padlock,       ///< A padlock, shut.
    Ragdoll,       ///< A figure of capsules.
    PickBones,     ///< A chain of bone dots.
    PickBodies,    ///< A solid capsule.
    PickJoints,    ///< A joint's diamond.
    Drop,          ///< An arrow falling to the floor.
    Tilt,          ///< A block tipped over the floor, the way it turns.
    Kick,          ///< An arrow striking a ball.
    // Forces (EDIT_MODE_PHYSICS_REDESIGN.md §25).
    ForceField,       ///< A ring round its middle, an arrow out of it.
    ForceDirectional, ///< Three arrows side by side.
    ForceRadial,      ///< Arrows out of a dot.
    ForceDrag,        ///< An arrow stopped short at a wall.
    ForceVortex,      ///< A swirl with a head.
    Hemisphere,       ///< A dome on its base.
    Cone,             ///< A cone from its apex.
    Wind,             ///< Three streaks, curling at their ends.
    Blast,            ///< A burst of rays.
    Effects,          ///< A four-point spark, two smaller ones trailing it.
    BodyChain,        ///< Two capsules and the joint between them, the lower one hanging.
    Fracture,         ///< A box split down a jagged crack, its halves pulled apart.
    // The UV window's gizmo with every handle on it, after the rest so no value moves.
    Transform, ///< A frame with a handle on each corner and a knob on a stem over it.
    // The Animations timeline's toggles and its fold, after the rest so no value moves.
    Loop,    ///< A track run round by two arrows: play it on repeat.
    Magnet,  ///< A horseshoe magnet, its poles cut off from the bow: snap.
    Gamepad, ///< A controller with its two grips, a cross and a button on it: as the game shows it.
    More,    ///< Three dots in a row: what did not fit.
    // The Workshop's Soft Body, after the rest so no value moves.
    SoftBody, ///< A rounded blob with a highlight.
    // The Animations timeline's Copy Key, after the rest so no value moves.
    CopyKey, ///< A key's outline, and the key copied from it in front.
    // Its Multicopy Keys, likewise.
    MulticopyKeys, ///< A key's outline, and two keys copied from it in a row.
    // The Nodes workspace's Rigging, after the rest so no value moves.
    Rigging, ///< A joint lifted off its place, the bone below it left where it was.
    // The gizmo's spaces, for the side button's bar (Local, Parent, World, View), likewise.
    SpaceLocal,  ///< A block turned off level, two arrows along its own sides.
    SpaceParent, ///< A node, upright arrows off it, and the one under it faint.
    SpaceWorld,  ///< A globe: its rim, the equator and a meridian.
    SpaceView,   ///< A screen on its stand, arrows along its right and up.
    // Mesh ▸ Boolean's operations, likewise: two rings, the part kept solid.
    BooleanUnion,     ///< Both rings solid.
    BooleanIntersect, ///< The lens where they overlap.
    BooleanSubtract,  ///< The first ring with the second bitten out of it.
};

/// @p size is the box the glyph is drawn to fit, centred on @p centre.
void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 centre, f32 size, ImU32 col);

/// How many `Icon` values there are, and each one's enumerator as text — for
/// the `icons` capture, which draws every glyph under its name so the set is
/// reviewed as one picture. Debug text: ASCII, and never translated.
i32 IconCount();
const char* IconDebugName(Icon icon);

// ---- Popups hung off a ribbon item ----

/// Where a popup opened from a ribbon button goes. The default — at the pointer
/// — puts it nowhere near the button that owns it, and a headless UI capture has
/// no pointer at all.
///
/// Read with ItemPopupAnchor right after the button, applied with
/// SetNextPopupUnder right before BeginPopup, and never in between: a tooltip
/// submitted between the two would both overwrite the last item and eat the
/// pending window position.
struct PopupAnchor {
    ImVec2 min;
    ImVec2 max;
};
PopupAnchor ItemPopupAnchor();
/// Under the anchor, or hung from its right edge when there is no room to its
/// right — SetNextWindowPos opts out of ImGui's own clamping, so the flip is
/// this function's job.
void SetNextPopupUnder(const PopupAnchor& anchor);

// ---- Layout ----

/// Where the ribbon puts things, in pixels at the current frame height. A host
/// needs these to place whatever it draws under or beside the ribbon.
struct RibbonLayout {
    f32 menuH;    ///< The slim menu row at the top of the ribbon.
    f32 contentH; ///< A group's controls: three small rows, or one large button.
    f32 captionH; ///< The group caption under them.
    f32 bodyH;    ///< The ribbon body: contentH + captionH + padding.
    f32 topH;     ///< menuH + bodyH — where the content area starts.
    f32 railW;    ///< The mode rail down the left edge.
    f32 tileH;    ///< The application tile at the head of that rail.
    f32 tabH;     ///< One mode tab on that rail.
};
RibbonLayout RibbonMetrics();

/// Whether the chrome eases: a hover fading in, the tile's mark turning, the
/// rail's accent bar sliding, a wheel opening (imgui_wheel.h asks @ref Motion).
/// On by default. Off, each is drawn where it would come to rest, which is what
/// a capture wants: a still has no "partway".
void SetMotion(bool on);
bool Motion();

// ---- The rail: the application button, then the mode tabs ----

/// The left column, from the top of the viewport to its bottom. False when the
/// window is clipped; call EndRibbonRail either way. EndRibbonRail also rounds
/// the corner the rail and the ribbon make, so it wants the ribbon in the frame.
bool BeginRibbonRail();
void EndRibbonRail();

/// The application button at the head of the rail, railW by tileH: the host's
/// mark, a snowflake cut as ice, in a hexagonal medallion. Clicked opens the
/// host's file menu. It wears no word, so the host owes it a tooltip.
///
/// @p open holds it lit, for as long as that menu is up. @p busy keeps the mark
/// turning: the host is loading something.
bool RailTile(const char* id, bool open = false, bool busy = false);

/// One mode tab. @p selected wears the accent bar and the lit background.
bool RailTab(const char* id, Icon icon, const char* label, bool selected);

// ---- The ribbon: the menu row, then the groups ----

/// The strip right of the rail. False when clipped; call EndRibbon either way.
bool BeginRibbon();
void EndRibbon();

/// The slim menu row along the top of the ribbon. ImGui::BeginMenu inside it
/// lays out horizontally, exactly as in a main menu bar.
bool BeginRibbonMenus();
void EndRibbonMenus();
/// Right-aligned in the menu row, in the disabled colour: what the window is
/// showing. Call last, inside the menu row.
void RibbonMenuStatus(const char* text);

/// A captioned run of controls on a card of its own. The caption is centred
/// under whatever @p body drew, so a group is as wide as its contents.
///
/// @p body is a callback rather than a Begin/End pair because the ribbon may
/// draw it somewhere else: when the row runs out of width the group collapses
/// to a drop-down wearing @p icon, and the body is called inside that instead.
/// Everything from the first group that does not fit collapses, so the row
/// never re-flows into a different order.
///
/// Width is measured as the group draws, so a group the ribbon has not seen
/// before is laid out inline and can overflow for exactly one frame.
void RibbonGroup(const char* caption, Icon icon, const std::function<void()>& body);
/// RibbonGroup always drawn as its drop-down: for a group whose commands are
/// seldom used, so it never takes the room of the ones before it. It is not
/// what RibbonCollapsedFrom reports, which is about width.
void RibbonFoldedGroup(const char* caption, Icon icon, const std::function<void()>& body);
/// Two RibbonGroups at the end of the row that take one drop-down's room from
/// the groups before them: with room for both they are two groups, and with
/// room for one they share the last one's drop-down, side by side over their
/// captions. For a workspace's own tools beside the ones every workspace has,
/// so that adding the first folds nothing before it.
void RibbonGroupPair(const char* caption, Icon icon, const std::function<void()>& body,
                     const char* lastCaption, Icon lastIcon, const std::function<void()>& lastBody);

/// Hold the collapsed group whose caption is @p caption open, or nothing with
/// nullptr. For `--ui-shot`, which has no pointer to click a group's caret
/// with: a group the ribbon collapsed is otherwise a group no shot can show.
/// Re-requested every frame, as the ribbon's other held popups are.
void HoldGroupOpen(const char* caption);

/// The caption of the first group the last frame's ribbon collapsed, or empty
/// when every group was drawn open. What `--ui-shot` logs, so "which groups fit
/// at 1280" is an assertion rather than a look.
const char* RibbonCollapsedFrom();

/// A large button: the icon over the label, the group's full height. @p active
/// holds it in its pressed colour (a button that toggles a window).
bool RibbonButton(const char* id, Icon icon, const char* label, bool enabled = true, bool active = false);

/// A one-row button: the glyph, then the label beside it. What a group is built
/// from when its commands are worth a word each but not a third of the strip —
/// three of these stack into the height of one RibbonButton.
///
/// Inside BeginRibbonRows/EndRibbonRows, and without RibbonRow: each call takes
/// its own line. @p width 0 measures the label; pass the column's widest so a
/// stack of them lines up.
bool RibbonSmallButton(const char* id, Icon icon, const char* label, bool enabled = true,
                       bool active = false, f32 width = 0.0f);
/// The width a column of RibbonSmallButtons needs for @p labels.
f32 RibbonSmallButtonWidth(const char* const* labels, i32 count);

/// What a button that also has a menu reports this frame.
enum class RibbonPress : u8 { None, Main, Menu };

/// A frame-height square wearing one glyph and no word: for a group dense
/// enough that a label per command would not fit the strip, and in every
/// language the same width. Lined up three to a column inside
/// BeginRibbonRows, with `ImGui::SameLine(0, RibbonIconGap())` between cells.
///
/// @p tip is the command's name and key. It is drawn as the tooltip whether or
/// not the button is enabled — a glyph is only a command when its words are a
/// hover away — and null leaves the tooltip to the caller (a refusal, say).
///
/// @p menu widens the button by a ▾ zone that opens the command's options: a
/// click there, or a right click anywhere on it, answers Menu, and a click on
/// the glyph answers Main. The anchor for the menu is ItemPopupAnchor(), as for
/// every ribbon button.
RibbonPress RibbonIconButton(const char* id, Icon icon, const char* tip, bool enabled = true,
                             bool active = false, bool menu = false);

/// Opens a tooltip line that names a command's keys: TooltipText draws the rest
/// of that line in the key colour, so the shortcut stands out from the prose.
inline constexpr char kTooltipKeysMark = '\x1f';
/// @p text inside an open tooltip, its kTooltipKeysMark lines in the key colour.
void TooltipText(const char* text);
/// @p text as the hovered item's tooltip, as ImGui::SetTooltip("%s") would.
void Tooltip(const char* text);
/// Where the last RibbonIconButton was, for the popup its ▾ opens. Read this
/// rather than ItemPopupAnchor: the button draws its own tooltip after itself,
/// and ImGui's last item is then the tooltip's.
PopupAnchor RibbonIconAnchor();
/// The gap between two RibbonIconButtons in a row: tighter than ItemSpacing,
/// which is sized for words.
f32 RibbonIconGap();
/// A large button whose upper part runs the command and whose label band,
/// carrying a ▾, opens its variants — Office's split button, for a command
/// with one obvious default and a few alternatives.
RibbonPress RibbonSplitButton(const char* id, Icon icon, const char* label, bool enabled = true);

/// A stack of @p rows small controls inside a group, centred against the large
/// buttons beside them. @p labelWidth is the column the controls start at, so
/// they line up under each other. Three rows is what the body is sized for; a
/// fourth would run into the captions.
void BeginRibbonRows(i32 rows, f32 labelWidth);
/// Opens one such row: the caption, then the caller's widget on the same line.
void RibbonRow(const char* label);
void EndRibbonRows();

} // namespace whiteout::flakes::ui
