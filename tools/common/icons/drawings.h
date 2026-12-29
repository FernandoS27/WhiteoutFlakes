#pragma once

// The icons drawn with the pen (pen.h), one function each, named as in `Icon`.
// draw_icon.cpp's table says which role each one's mark has.

#include "icon.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::ui::icons {

class Pen;

/// What draws @p icon, or null where it is still as it was before the pen.
using Drawing = void (*)(Pen&);
Drawing DrawingOf(Icon icon);

/// How many shapes DrawIcon has worked out and keeps: one an icon and size.
usize KeptShapes();

// document.cpp: files, undo and the tools every workspace has.
void Open(Pen& p);
void Save(Pen& p);
void Export(Pen& p);
void Frames(Pen& p);
void Restart(Pen& p);
void Undo(Pen& p);
void Redo(Pen& p);
void Storage(Pen& p);
void Settings(Pen& p);
void Pointer(Pen& p);
void File(Pen& p);
void Copy(Pen& p);
void Paste(Pen& p);
void List(Pen& p);
void Tracks(Pen& p);
void Link(Pen& p);
void Unlink(Pen& p);
void Person(Pen& p);
void Cross(Pen& p);
void More(Pen& p);
void PopOut(Pen& p);
void Voice(Pen& p);
void Edit(Pen& p);
void PasteNearest(Pen& p);
void Dice(Pen& p);

// workspaces.cpp: the rail.
void Cube(Pen& p);
void Nodes(Pen& p);
void Mesh(Pen& p);
void Texture(Pen& p);
void Skin(Pen& p);
void Physics(Pen& p);
void Material(Pen& p);
void Effects(Pen& p);
void Animation(Pen& p);
void Profiles(Pen& p);

// view.cpp: the strip under the view cube, and a gizmo's spaces.
void Extents(Pen& p);
void FrameSelected(Pen& p);
void Home(Pen& p);
void Orbit(Pen& p);
void OrbitSelected(Pen& p);
void Pan(Pen& p);
void PlacePoint(Pen& p);
void CameraAdd(Pen& p);
void Level(Pen& p);
void Zoom(Pen& p);
void Perspective(Pen& p);
void Orthographic(Pen& p);
void SpaceLocal(Pen& p);
void SpaceParent(Pen& p);
void SpaceWorld(Pen& p);
void SpaceView(Pen& p);

// playback.cpp: a timeline's buttons.
void Play(Pen& p);
void Pause(Pen& p);
void Stop(Pen& p);
void GoStart(Pen& p);
void GoEnd(Pen& p);
void StepBack(Pen& p);
void StepForward(Pen& p);
void PrevKey(Pen& p);
void NextKey(Pen& p);
void Loop(Pen& p);
void Magnet(Pen& p);
void Gamepad(Pen& p);

// states.cpp: what can be so about a node or a mesh.
void Visible(Pen& p);
void Hidden(Pen& p);
void Padlock(Pen& p);
void Unlocked(Pen& p);
void SeeThrough(Pen& p);
void Isolate(Pen& p);
void Nothing(Pen& p);

// select.cpp: the mesh levels and the selection's commands.
void Vertex(Pen& p);
void Edge(Pen& p);
void Border(Pen& p);
void Polygon(Pen& p);
void MeshLevel(Pen& p);
void SelectAll(Pen& p);
void SelectNone(Pen& p);
void SelectInvert(Pen& p);
void Grow(Pen& p);
void Shrink(Pen& p);
void Islands(Pen& p);
void SelectLoop(Pen& p);
void SelectRing(Pen& p);
void ShortestPath(Pen& p);
void SoftSelection(Pen& p);
void Transfer(Pen& p);
void RegionBox(Pen& p);
void RegionLasso(Pen& p);
void Through(Pen& p);
void PartialLoop(Pen& p);
void SelectSharp(Pen& p);
void PickPoint(Pen& p);
void PickFace(Pen& p);
void RegionBrush(Pen& p);
void ByBone(Pen& p);
void MirrorSelect(Pen& p);
void BonesHere(Pen& p);
void SelectSmooth(Pen& p);
void Sets(Pen& p);

// transform.cpp: what moves points and leaves the faces as they are.
void Move(Pen& p);
void Rotate(Pen& p);
void Scale(Pen& p);
void SnapVertex(Pen& p);
void EdgeSlide(Pen& p);
void MakePlanar(Pen& p);
void PreserveUvs(Pen& p);
void Symmetry(Pen& p);
void Lattice(Pen& p);
void Weld(Pen& p);
void RecomputeNormals(Pen& p);
void Smooth(Pen& p);
void Conform(Pen& p);
void SpaceEvenly(Pen& p);
void Circularize(Pen& p);
void Straighten(Pen& p);
void Flow(Pen& p);
void Aim(Pen& p);

// modelling.cpp: what makes, cuts and takes away faces.
void Extrude(Pen& p);
void Inset(Pen& p);
void Hinge(Pen& p);
void Bridge(Pen& p);
void Collapse(Pen& p);
void Delete(Pen& p);
void Flip(Pen& p);
void Cut(Pen& p);
void LoopSegment(Pen& p);
void Slice(Pen& p);
void Detach(Pen& p);
void Duplicate(Pen& p);
void Symmetrize(Pen& p);
void Primitive(Pen& p);
void ToQuads(Pen& p);
void ToPolygons(Pen& p);
void Triangulate(Pen& p);
void EditTriangulation(Pen& p);
void Retriangulate(Pen& p);
void Bevel(Pen& p);
void Array(Pen& p);
void Poke(Pen& p);
void CreatePolygon(Pen& p);
void Solidify(Pen& p);
void Cap(Pen& p);
void GridFill(Pen& p);
void Mirror(Pen& p);
void Radial(Pen& p);
void BooleanUnion(Pen& p);
void BooleanIntersect(Pen& p);
void BooleanSubtract(Pen& p);
void Merge(Pen& p);
void Retopology(Pen& p);
void Lods(Pen& p);

// edges.cpp: what is done to an edge, a loop of them or the points at their ends.
void LoopCut(Pen& p);
void SwiftLoop(Pen& p);
void DissolveLoop(Pen& p);
void Connect(Pen& p);
void InsertVertex(Pen& p);
void Divide(Pen& p);
void Turn(Pen& p);
void Hard(Pen& p);
void Soft(Pen& p);
void Chamfer(Pen& p);
void Remove(Pen& p);
void TargetWeld(Pen& p);
void CollapseFirst(Pen& p);
void CollapseLast(Pen& p);
void Stitch(Pen& p);

// weights.cpp: Skin, its points and their weights.
void Paint(Pen& p);
void Envelope(Pen& p);
void Pose(Pen& p);
void Rigid(Pen& p);
void Auto(Pen& p);
void SetWeight(Pen& p);
void Normalize(Pen& p);
void RemoveBone(Pen& p);
void NewPart(Pen& p);
void ReplaceBone(Pen& p);
void MirrorWeights(Pen& p);
void Soften(Pen& p);
void Prune(Pen& p);
void Limit(Pen& p);
void Unify(Pen& p);
void LockPoints(Pen& p);
void UnlockPoints(Pen& p);
void Heat(Pen& p);
void Geodesic(Pen& p);
void FrontFaces(Pen& p);
void ViewBone(Pen& p);
void ViewInfluences(Pen& p);
void ViewCount(Pen& p);
void ViewProblems(Pen& p);
void ViewStretch(Pen& p);
void Stress(Pen& p);

// brush.cpp: a brush's modes and its falloff.
void BrushAdd(Pen& p);
void BrushSubtract(Pen& p);
void BrushSet(Pen& p);
void BrushSmooth(Pen& p);
void BrushSharpen(Pen& p);
void FalloffSmooth(Pen& p);
void FalloffLinear(Pen& p);
void FalloffConstant(Pen& p);

// uv.cpp: seams, and islands put in their place
void SeamMark(Pen& p);
void SeamClear(Pen& p);
void SeamBrush(Pen& p);
void AutoSeams(Pen& p);
void Unwrap(Pen& p);
void Project(Pen& p);
void Pack(Pen& p);
void Orient(Pen& p);
void Rectify(Pen& p);
void Align(Pen& p);
void FlipIsland(Pen& p);
void DensityMatch(Pen& p);
void DensitySet(Pen& p);
void Overlaps(Pen& p);
void Transform(Pen& p);

// keys.cpp: keys, and the curves through them
void Curve(Pen& p);
void MoveKeys(Pen& p);
void MoveKeysTime(Pen& p);
void MoveKeysValue(Pen& p);
void AddKey(Pen& p);
void CopyKey(Pen& p);
void MulticopyKeys(Pen& p);
void ScaleTime(Pen& p);
void ScaleValues(Pen& p);
void TangentSmooth(Pen& p);
void TangentFlat(Pen& p);
void TangentLinear(Pen& p);
void FrameKeys(Pen& p);
void KeyedOnly(Pen& p);
void KeyProperties(Pen& p);
void Switch(Pen& p);
void Sequences(Pen& p);
void Purge(Pen& p);
void Bake(Pen& p);
void Unbake(Pen& p);
void AtPlayhead(Pen& p);
void FitSpan(Pen& p);
void Add(Pen& p);
void TPose(Pen& p);
void Rigging(Pen& p);

// bodies.cpp: the shapes a body can be, and what is done with bodies
void Capsule(Pen& p);
void Sphere(Pen& p);
void PhysBox(Pen& p);
void Cylinder(Pen& p);
void Hemisphere(Pen& p);
void Cone(Pen& p);
void Hull(Pen& p);
void TriMesh(Pen& p);
void Cloth(Pen& p);
void Pin(Pen& p);
void SoftBody(Pen& p);
void Ragdoll(Pen& p);
void BodyChain(Pen& p);
void PickBones(Pen& p);
void PickBodies(Pen& p);
void PickJoints(Pen& p);
void Separate(Pen& p);
void Drop(Pen& p);
void Tilt(Pen& p);

// forces.cpp: fields, a wind, a blast and what they break
void ForceField(Pen& p);
void ForceDirectional(Pen& p);
void ForceRadial(Pen& p);
void ForceDrag(Pen& p);
void ForceVortex(Pen& p);
void Wind(Pen& p);
void Blast(Pen& p);
void Taper(Pen& p);
void Fracture(Pen& p);
void SliceAdd(Pen& p);
void SliceSpread(Pen& p);
void PieceStatic(Pen& p);
void PieceDynamic(Pen& p);
void BelowHeight(Pen& p);
void OutsideRadius(Pen& p);
void OnGround(Pen& p);
void AllDynamic(Pen& p);
void Slump(Pen& p);
void Crumble(Pen& p);
void Implosion(Pen& p);
void ForceInward(Pen& p);

// joints.cpp: how one body moves on another
void ConeTwist(Pen& p);
void JointHinge(Pen& p);
void JointBall(Pen& p);
void JointWeld(Pen& p);
void JointSlider(Pen& p);
void JointDistance(Pen& p);

} // namespace whiteout::flakes::ui::icons
