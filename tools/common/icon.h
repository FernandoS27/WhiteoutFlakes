#pragma once

// The ribbon's glyph names, apart from the ribbon that draws them (imgui_ribbon.h),
// so a file that only names an icon -- a wheel's rows in edit/ -- needs no Dear ImGui.

namespace whiteout::flakes::ui {

/// The ribbon's glyph set. Vector shapes, scaled to the button asking for them
/// and drawn in ink, with one part of some in a colour of the theme's
/// (icon_paint.h). What an icon may look like: ICON_ART_DIRECTION.md.
enum class Icon {
    None,
    File,   ///< A page with a folded corner.
    Open,   ///< A folder.
    Save,   ///< A floppy disk, still what "save" looks like.
    Export, ///< An arrow leaving a tray.
    Frames, ///< Two offset cards: a sequence of images.
    Play,
    Pause,
    Restart,
    Tracks,    ///< Three bars, each starting where it starts: a timeline's tracks.
    Settings,  ///< A gear.
    Storage,   ///< A cylinder: an archive to browse.
    Person,    ///< A head and shoulders: what a character is wearing.
    Cube,      ///< A box seen from its corner: the 3D view.
    Nodes,     ///< A box over two others: the node hierarchy.
    Edit,      ///< A hammer over an anvil: into the editor.
    Move,      ///< A three-axis cross.
    Rotate,    ///< A ring around an axis.
    Undo,      ///< An arrow curving back on itself.
    Redo,      ///< The same arrow, mirrored.
    Delete,    ///< A bin.
    Link,      ///< Two links of a chain, joined.
    Unlink,    ///< The same two, parted.
    List,      ///< Three rows, two hung under the first: a tree as a list.
    Material,  ///< A ball with a highlight: a sample sphere.
    Texture,   ///< A two-by-two checker.
    Copy,      ///< A page, and the one behind it.
    Purge,     ///< A broom and what it sweeps away.
    Animation, ///< A figure in mid-stride: a model in motion.
    Scale,     ///< A box in the corner of a larger one, an arrow between them.
    Extents,   ///< A view's corners round a box: all of the model.
    Curve,     ///< An S-curve through a key.
    // The Curve Editor's, where a key is the graph's dot.
    MoveKeys,      ///< A key with an arrowhead each way: in time and in value.
    MoveKeysTime,  ///< A key with arrowheads left and right: in time only.
    MoveKeysValue, ///< A key with arrowheads up and down: in value only.
    AddKey,        ///< A key's outline, and a plus.
    ScaleTime,     ///< Two keys side by side, over a double arrow.
    ScaleValues,   ///< The same on its side.
    TangentSmooth, ///< A key, a curve bending through it.
    TangentFlat,   ///< A key on its level handle, a curve just under it.
    TangentLinear, ///< A key where two straight lines meet.
    Normalize,     ///< A wave filling the band between two rules.
    FrameKeys,     ///< Corner brackets round a curve: fit it to the view.
    KeyedOnly,     ///< A key: only what is keyed.
    Pointer,       ///< A mouse pointer: what is selected in the view.
    KeyProperties, ///< A key beside the lines of a form.
    // A timeline's transport, beside Play and Pause, in 3ds Max's shapes.
    Stop,        ///< A square.
    GoStart,     ///< A bar, then two triangles pointing at it.
    GoEnd,       ///< Two triangles, then the bar they point at.
    StepBack,    ///< A triangle pointing back, then a bar.
    StepForward, ///< A bar, then a triangle pointing on.
    PrevKey,     ///< A triangle pointing back, then a key.
    NextKey,     ///< A key, then a triangle pointing on.
    // The Mesh workspace's.
    Mesh,  ///< A tile, its corners dotted and its diagonals faint.
    Merge, ///< Two points, their ways joining into one arrow.
    // The Skin workspace's (EDIT_MODE_SKIN_DESIGN.md §2.3).
    Skin,     ///< A bone inside the faint outline of what it moves.
    Paint,    ///< A brush, and the stroke it leaves.
    Envelope, ///< A bone, and the capsule round it.
    Pose,     ///< Two bones at a joint, the lower one turned.
    Rigid,    ///< A solid block over a bone.
    Auto,     ///< A wand, a spark at its tip.
    // The node wheel's two view states (EDIT_MODE_WHEEL_PLAN.md §3).
    Hidden,     ///< The eye, faint, and a slash across it.
    Frozen,     ///< The same padlock: what cannot be picked.
    SeeThrough, ///< A square, and a pane in front that it shows through.
    // The Profiles workspace's.
    Profiles, ///< Three sheets over one another, the top one solid: sets, one active.
    // The Skin workspace's ribbon, panel and wheel (EDIT_MODE_SKIN_UX_DESIGN.md
    // §3.6). What a click picks:
    PickPoint,  ///< A triangle, one corner a large dot.
    PickFace,   ///< A filled triangle between two outlined ones.
    PickIsland, ///< Islands' two pieces: one connected part.
    PickMesh,   ///< The mesh level's box: the whole mesh.
    // What a drag draws:
    RegionBox,   ///< A dashed box, a pointer in it.
    RegionLasso, ///< A loop of rope and its tail.
    RegionBrush, ///< A round of dashes, a pointer in it.
    Visible,     ///< An open eye.
    // The selection's commands:
    SelectAll,    ///< A dashed frame full of dots.
    SelectNone,   ///< The same frame, empty.
    SelectInvert, ///< The frame, one half of its diagonal filled.
    Grow,         ///< A dot and four heads pointing away from it.
    Shrink,       ///< A dot and four heads pointing at it.
    Islands,      ///< Two separate filled pieces.
    ByBone,       ///< A bone with points round it.
    MirrorSelect, ///< Points, and their images across a dashed line.
    Sets,         ///< A sheet with a bookmark hung from its top edge.
    // The weight commands:
    Smooth,        ///< A hard peak, and the round one it becomes.
    RemoveBone,    ///< A bone and a minus.
    ReplaceBone,   ///< Two bones, an arrow from the faint one to the other.
    MirrorWeights, ///< Bars, and their images across a dashed line.
    Soften,        ///< Two levels, a slope from the one to the other.
    Prune,         ///< Four bars, the two under a threshold marked.
    Limit,         ///< Four bars, and a fifth dashed away.
    Unify,         ///< Two points drawn into one.
    NewPart,       ///< A bone and a plus.
    LockPoints,    ///< A padlock over points.
    UnlockPoints,  ///< An open padlock over points.
    Unlocked,      ///< A padlock, its shackle swung out.
    // Generate's:
    Paste,        ///< A clipboard.
    PasteNearest, ///< A clipboard and a target.
    Transfer,     ///< An arrow from one outline into another.
    Lods,         ///< Three triangles, each smaller than the last: a level-of-detail ladder.
    Heat,         ///< A flame over a bone.
    Geodesic,     ///< Cells, a path of them filled.
    // The brush's modes and options:
    BrushAdd,        ///< The brush's ring round a plus.
    BrushSubtract,   ///< ... a minus.
    BrushSet,        ///< ... an equals sign.
    BrushSmooth,     ///< ... a wave.
    BrushSharpen,    ///< ... a peak.
    Symmetry,        ///< Two outlines alike across a dashed line.
    FrontFaces,      ///< A face and the normal standing off it.
    Through,         ///< An arrow out of the far side of a pane.
    FalloffSmooth,   ///< Two axes, the strength easing down between them.
    FalloffLinear,   ///< ... falling straight.
    FalloffConstant, ///< ... holding to the rim.
    // The weight views:
    ViewBone,       ///< Three blocks, full, half and empty.
    ViewInfluences, ///< Three rings overlapping.
    ViewCount,      ///< Columns of one, two and three dots.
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
    TargetWeld,    ///< A point, an arrow, and the point it lands on.
    Weld,          ///< Two points drawn together inside a threshold ring.
    Remove,        ///< Two tiles, the edge between them dashed away.
    Cap,           ///< A rim and the lid over it.
    Flip,          ///< A face and its normal, turned round.
    Turn,          ///< An edge, two arrows turning it.
    ToQuads,       ///< Two triangles, an arrow, a quad.
    ToPolygons,    ///< A fan of triangles, an arrow, one polygon.
    Triangulate,   ///< A polygon cut into its triangles.
    Retopology,    ///< A round outline, quads fitted into it.
    Hard,          ///< Two planes meeting in a peak.
    Soft,          ///< The same meeting in an arch.
    SnapVertex,    ///< A crosshair round a point, an arrow into it.
    Connect,       ///< Two edges, and a new one between their middles.
    LoopCut,       ///< Tiles, a level line through all of them.
    InsertVertex,  ///< An edge between two points, a new point on it.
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
    // The Mesh workspace's Control Gizmo and Mirror.
    Lattice, ///< A box of control points, one corner pulled out and the edges bent with it.
    Mirror,  ///< A shape over a dashed line, and its reflection under it.
    // The Physics workspace (WEM_PHYSICS_DESIGN.md §9).
    Physics, ///< Newton's cradle: balls hanging from a bar, one swung out.
    Capsule, ///< A capsule standing on its end.
    Cloth,   ///< A sheet hung from a rod.
    Pin,     ///< A push pin.
    // The Physics workspace's shapes, joints and tools
    // (EDIT_MODE_PHYSICS_REDESIGN.md §10).
    // The mesh tools already own `Hinge` and `Weld`, hence `Joint`.
    Sphere,        ///< A ball and its equator.
    PhysBox,       ///< A box from its corner, a little to the right and above.
    Cylinder,      ///< A can.
    Hull,          ///< An uneven body of flat sides.
    TriMesh,       ///< A triangle cut into four.
    ConeTwist,     ///< The cone a bone may swing in, an arrow turning over it.
    JointHinge,    ///< Two bars on a pin, the arc they open through.
    JointBall,     ///< A ball in a cup, a rod on either side.
    JointWeld,     ///< Two plates and the weld between them.
    JointSlider,   ///< A block on a rail, a double arrow over it.
    JointDistance, ///< Two points and a spring between them.
    Padlock,       ///< A padlock, shut.
    Ragdoll,       ///< A figure gone limp, one arm hanging, one flung up.
    PickBones,     ///< Three bones, the middle one marked.
    PickBodies,    ///< Two capsules, one of them solid.
    PickJoints,    ///< Two bodies' ends and the joint between them.
    Drop,          ///< A ball coming down on a floor.
    Tilt,          ///< A block tipped over a floor.
    // Forces (EDIT_MODE_PHYSICS_REDESIGN.md §25).
    ForceField,       ///< A region, and the way it pushes.
    ForceDirectional, ///< Three arrows side by side: one way everywhere.
    ForceRadial,      ///< Four arrows out of a point.
    ForceDrag,        ///< An arrow running into what slows it.
    ForceVortex,      ///< A swirl with a head.
    Hemisphere,       ///< A dome on its base.
    Cone,             ///< A cone on its base.
    Wind,             ///< Three streaks, curling at their ends.
    Blast,            ///< A burst of eight points.
    Effects,          ///< A four-point spark and a small one.
    BodyChain,        ///< Two capsules and the joint between them.
    Fracture,         ///< A block and the shard come off it.
    // The UV window's gizmo with every handle on it.
    Transform, ///< A box's four corners and the knob it turns by: Move, Rotate and Scale at once.
    // The Animations timeline's toggles and its fold.
    Loop,    ///< Two arrows round a track: play it on repeat.
    Magnet,  ///< A horseshoe magnet, its poles cut off from the bow: snap.
    Gamepad, ///< A controller, a cross and a button on it: as the game shows it.
    More,    ///< Three dots in a row: what did not fit.
    // The Workshop's Soft Body.
    SoftBody, ///< A blob, and the light on its skin.
    // The Animations timeline's Copy Key.
    CopyKey,       ///< A key's outline, and the key copied from it in front.
    MulticopyKeys, ///< A key's outline, and two keys copied from it in a row.
    // The Nodes workspace's Rigging.
    Rigging, ///< A joint lifted off its place, the bone left where it was.
    // The gizmo's spaces, for the side button's bar (Local, Parent, World, View).
    SpaceLocal,  ///< A block turned off level, two arrows along its own sides.
    SpaceParent, ///< A node, upright arrows off it, and the one under it faint.
    SpaceWorld,  ///< A globe.
    SpaceView,   ///< A screen on its stand, arrows along its right and up.
    // Mesh ▸ Boolean's operations: two discs, the part kept marked.
    BooleanUnion,     ///< Two discs, the one rim they come to share.
    BooleanIntersect, ///< The lens where they overlap.
    BooleanSubtract,  ///< The first with the second bitten out of it.
    // The navigation strip under the view cube. Frame All is Extents.
    FrameSelected, ///< The same corners round a diamond: the selection.
    Home,          ///< A house: the view put back.
    Orbit,         ///< A path round a point, a head on it.
    OrbitSelected, ///< The same path, faint, round a diamond: the selection.
    Pan,           ///< An open hand.
    Zoom,          ///< A magnifier.
    Perspective,   ///< A floor whose sides meet beyond it.
    Orthographic,  ///< The same floor, its sides parallel.
    // The dope sheet's way back to the track bar.
    Switch, ///< Two arrows, one over the other, pointing opposite ways.
    PopOut, ///< A frame open at a corner, an arrow leaving it: a window of its own.
    // The Face group's voice.
    Voice, ///< A speaker, two waves leaving it.
    // The mesh tools that borrowed a neighbour's: the panel sets every
    // tool's glyph beside its name, so no two tools of a level may share one.
    ShortestPath,      ///< Two points, and the way between them along the edges.
    PartialLoop,       ///< A loop, heavy between two of its points.
    SwiftLoop,         ///< A tile, the line across it under the pointer.
    DissolveLoop,      ///< Two rows, the line between them dashed away.
    LoopSegment,       ///< A strip of quads, the segment between two cuts solid.
    Divide,            ///< An edge, parted evenly by two strokes.
    Bevel,             ///< A face raised and drawn in, its walls sloping.
    Array,             ///< A square and the copies it steps off into.
    Poke,              ///< A face fanned from a point in its middle.
    GridFill,          ///< A rim, the grid that fills it.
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
    // Commands that wore a neighbour's icon and would have worn its colour with
    // it (ICON_REDRAW_PLAN.md section 5).
    SelectLoop,       ///< Two rows of tiles, the line running between them.
    SelectRing,       ///< Two rails, the edges across them.
    RecomputeNormals, ///< A curved surface, its normals standing off it.
    Duplicate,        ///< A piece, and the copy of it in front.
    SelectSharp,      ///< The dashed frame round a peak: every hard edge.
    Radial,           ///< A tile, and its copies round a centre.
    Isolate,          ///< One piece, its neighbours faint: shown on its own.
    SelectSmooth,     ///< The dashed frame round an arch: a whole smoothing group.
    Aim,              ///< A target, an arrow at it.
    SeamMark,         ///< Two faces and the cut between them.
    SeamClear,        ///< One sheet, and the last of a seam across it.
    SeamBrush,        ///< Scissors, and the line they cut along.
    AutoSeams,        ///< A ball and its seams.
    Unwrap,           ///< A box with its sides folded down.
    Project,          ///< A light over a sheet.
    Pack,             ///< Two pieces, one in the other's corner.
    Orient,           ///< A tilted outline round a level block.
    Rectify,          ///< A crooked outline round a straight block.
    Align,            ///< Two bars against one line.
    FlipIsland,       ///< A triangle turned over a line.
    DensityMatch,     ///< Two checkers of one cell size.
    DensitySet,       ///< A checker over a length.
    Overlaps,         ///< Two frames, solid where they cross.
    Add,              ///< Lines of a list and a plus.
    Separate,         ///< Two bodies under a double arrow: pushed clear of each other.
    Taper,            ///< A strip widening from its tip, handles at its wide end.
    SoftSelection,    ///< A sheet lifted by its middle, the crown solid.
    Nothing,          ///< A ring with a bar across it: the choice of none.
    // The Workshop's (Fracture, Soft Body, Layers, Portrait): what their buttons do.
    Dice,          ///< A die's face, five pips on it: another draw at random.
    SliceAdd,      ///< A cutting plane and a plus.
    SliceSpread,   ///< A block, two level planes through it.
    PieceStatic,   ///< A shard on hatched ground: it stays.
    PieceDynamic,  ///< The shard in flight, its streaks behind it.
    BelowHeight,   ///< A level line, the piece under it solid.
    OutsideRadius, ///< A round reach, the piece outside it solid.
    OnGround,      ///< Two pieces, the one on the floor solid.
    AllDynamic,    ///< Three shards thrown up, their streaks under them.
    Slump,         ///< A block broken at its foot, coming down on its rubble.
    Crumble,       ///< A wall broken off at its top, pieces falling from it.
    Implosion,     ///< Four wedges driving into one point.
    ForceInward,   ///< Four arrows into a point.
    Bake,          ///< A motion, and the keys it is written down as.
    Unbake,        ///< The motion and a minus: its keys taken out.
    AtPlayhead,    ///< A playhead, and the mark put on the track under it.
    FitSpan,       ///< A width measured between two stops, the bar under it as wide.
    PlacePoint,    ///< A map's pin: put it here.
    CameraAdd,     ///< A film camera and a plus.
    Level,         ///< A spirit level, its bubble in the middle.
};

} // namespace whiteout::flakes::ui
