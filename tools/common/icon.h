#pragma once

// The ribbon's glyph names, apart from the ribbon that draws them (imgui_ribbon.h),
// so a file that only names an icon -- a wheel's rows in edit/ -- needs no Dear ImGui.

namespace whiteout::flakes::ui {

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
    // The navigation strip under the view cube, likewise. Frame All is Extents.
    FrameSelected, ///< Extents' brackets round a diamond: frame the selection.
    Home,          ///< A house: the view put back.
    Orbit,         ///< A path round a point, a head on it.
    OrbitSelected, ///< The same path round a diamond: orbit the selection.
    Pan,           ///< An open hand.
    Zoom,          ///< A magnifier.
    Perspective,   ///< A floor whose sides meet beyond it.
    Orthographic,  ///< The same floor, its sides parallel.
    // The dope sheet's way back to the track bar, likewise.
    Switch, ///< Two arrows, one over the other, pointing opposite ways.
    PopOut, ///< A frame open at a corner, an arrow leaving through it: shown in a window of its own.
    // The Face group's voice, likewise.
    Voice, ///< A speaker, two waves leaving it.
    // The mesh tools that borrowed a neighbour's, likewise: the panel sets every
    // tool's glyph beside its name, so no two tools of a level may share one.
    ShortestPath,      ///< Two points, and the way between them along the edges.
    PartialLoop,       ///< A loop, solid between two of its points.
    SwiftLoop,         ///< A strip of quads, a loop across it under the pointer.
    DissolveLoop,      ///< A strip of quads, its loop dashed away, and a minus.
    LoopSegment,       ///< A strip of quads, the segment between two cuts solid.
    Divide,            ///< An edge parted evenly by two points.
    Bevel,             ///< A face raised and drawn in, its walls sloping.
    Array,             ///< A square and the copies it steps off into.
    Poke,              ///< A face fanned from a point in its middle.
    GridFill,          ///< A rim filled with quads.
    Stitch,            ///< Two edges and the thread between them.
    CollapseFirst,     ///< Two points, the right one drawn onto the left.
    CollapseLast,      ///< Two points, the left one drawn onto the right.
    EditTriangulation, ///< A polygon, one diagonal between two marked corners.
    Retriangulate,     ///< A quad's diagonal, an arrow running round it.
    Straighten,        ///< A crooked run, and the straight one it becomes.
    SpaceEvenly,       ///< Points at even steps, the steps measured off.
    Circularize,       ///< A square run, and the circle it becomes.
    Flow,              ///< A curve running between two others.
    Conform,           ///< Points dropped onto a surface's curve.
    Solidify,          ///< A bent surface with its thickness.
};

} // namespace whiteout::flakes::ui
