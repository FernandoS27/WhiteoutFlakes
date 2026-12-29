// ============================================================================
// The viewport bar's table (VIEWPORT_MENU_REDESIGN.md §10, its plan's V0).
//
// One table says which rows each workspace's menus hold, one state per
// workspace remembers its view, and one function turns the two into what the
// renderer is told. That function is the whole policy, so it is what is tested:
//
//   * a workspace's own surface (UV's checker, Normals' clay) is resolved for
//     that workspace and never written into another's state;
//   * a flag a workspace does not offer is what its profile holds, whatever
//     another workspace has ticked -- no particles in Mesh;
//   * the settings file stores the state, never a resolved frame, and a file
//     from before the bar lands where §10.5 says.
//
// Device-free: a document built in memory and an ini map.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/effect_view.h"
#include "edit/element_selection.h"
#include "edit/node_view.h"
#include "edit/normals_state.h"
#include "edit/physics_edits.h"
#include "edit/reference_planes.h"
#include "edit/skin_state.h"
#include "edit/uv_state.h"
#include "edit/viewport_profile.h"
#include "ini_file.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <set>
#include <string>

#ifndef WDX_LANG_DIR
#error "WDX_LANG_DIR must name resources/lang"
#endif

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

/// One bone: all a session needs to exist.
edit::EditSession Session() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "viewport_fixture";
    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    root.node.type = mdx::Node::NodeType::Bone;
    model.bones.push_back(std::move(root));
    model.pivotPoints = {{0, 0, 0}};
    wem::MdxConverter converter;
    wem::Result<wem::Document> document = converter.fromMdx(model);
    REQUIRE(document.ok());
    return edit::EditSession(std::move(*document), wem::ProfileId::Wc3Reforged);
}

std::set<std::string> EnglishKeys() {
    std::set<std::string> keys;
    std::ifstream in(std::string(WDX_LANG_DIR) + "/en.ini", std::ios::binary);
    REQUIRE(in.is_open());
    std::string line;
    while (std::getline(in, line)) {
        const auto eq = line.find('=');
        if (eq != std::string::npos && line[0] != '#' && line[0] != ';' && line[0] != '[')
            keys.insert(line.substr(0, eq));
    }
    return keys;
}

constexpr Workspace kEvery[] = {Workspace::Preview,  Workspace::Nodes,    Workspace::Materials, Workspace::Animations,
                                Workspace::Mesh,     Workspace::Skin,     Workspace::Profiles,  Workspace::Uv,
                                Workspace::Workshop, Workspace::Physics,  Workspace::Effects,   Workspace::Normals};
static_assert(std::size(kEvery) == kWorkspaceCount);

constexpr edit::ShowFlag kEveryFlag[] = {edit::kShowGrid,       edit::kShowParticles, edit::kShowRibbons,
                                         edit::kShowEvents,     edit::kShowCollisions, edit::kShowLights,
                                         edit::kShowPhysics,    edit::kShowReferences};

} // namespace

TEST_CASE("every workspace has rows, each row once, and nothing it offers is also held", "[viewport]") {
    for (const Workspace workspace : kEvery) {
        INFO(WorkspaceKey(workspace));
        const edit::ViewportProfile& profile = edit::ProfileOf(workspace);
        REQUIRE(!profile.rows.empty());
        std::set<edit::ViewRow> seen;
        for (const edit::ViewRow row : profile.rows)
            CHECK(seen.insert(row).second);
        // Every workspace looks through something, draws somehow, and has a grid.
        CHECK(edit::Offers(workspace, edit::ViewRow::Perspective));
        CHECK(edit::Offers(workspace, edit::ViewRow::ViewCube));
        CHECK(edit::Offers(workspace, edit::ViewRow::Sensitivity));
        CHECK(edit::Offers(workspace, edit::ViewRow::Grid));
        const u32 offered = edit::FlagsOffered(workspace);
        CHECK((offered & profile.held) == 0);
        // What it opens with ticked is something it can untick.
        CHECK((profile.shown & ~offered) == 0);
    }
}

TEST_CASE("every row's words are in the catalog", "[viewport]") {
    const std::set<std::string> keys = EnglishKeys();
    for (u32 r = 0; r < static_cast<u32>(edit::ViewRow::Count); ++r) {
        const edit::ViewRowInfo& info = edit::InfoOf(static_cast<edit::ViewRow>(r));
        INFO(info.key);
        CHECK(keys.count(info.key) == 1);
    }
    for (const edit::DebugViewRow& view : edit::DebugViewRows()) {
        CHECK(keys.count(view.pbrKey) == 1);
        CHECK(keys.count(view.legacyKey) == 1);
    }
}

TEST_CASE("the rows a user can reach are the design's count, per workspace", "[viewport]") {
    // VIEWPORT_MENU_REDESIGN.md §0's table, for a Reforged model drawn in HD;
    // since its first follow-up Geosets wherever a model is drawn and the
    // level in Mesh; since its second Vertices beside Edges, and the four
    // surfaces wherever a model is drawn; since its third Orthographic
    // beside Perspective, wherever the view is the model's; since the
    // StarCraft II profile the bind pose in Nodes; since the user's ask of
    // 2026-10-15 Backfaces wherever a level's cage is drawn; since
    // EDIT_MODE_SC2_EFFECTS_PLAN.md X7 StarCraft II's five lenses in Effects,
    // and since its X9 the Forces lens; since the user's ask of 2026-11-04
    // Auto Animate Camera in Animations; since EDIT_MODE_ANIMATION_NEXT_PLAN.md
    // P5 its six posing aids (trail, ghosts 0 to 4, their spacing of four and
    // style of three, pips, ring); since the user's ask of 2026-12-03 Camera
    // Sensitivity's four sliders and Reset everywhere; since the user's ask of
    // 2026-12-07 Solid Bones in Nodes and Animations; since the user's ask of
    // 2026-12-21 References (its tick and Set Up) wherever a model is drawn;
    // since EDIT_MODE_REFINEMENT_PLAN.md 6.0 the display options of four
    // Workshop tools, which the menu lists only for the tool that is up:
    // Extents' five, Soft Body's five, Fracture's three, Portrait Maker's three.
    // Since its phase 3 the Workshop's Bones and how they are drawn, four rows;
    // since its phase 7 how long Normals draws its lines and how stretched a face
    // is before UV says so, both sliders; since the user's ask of 2026-12-25 the
    // Background, and Exposure with its Reset, everywhere (Lighting's rows are
    // the game's, so they are not counted).
    const auto rows = [](Workspace workspace) { return edit::RowCount(workspace, DebugViewFamily::Pbr); };
    CHECK(rows(Workspace::Preview) == 47);
    CHECK(rows(Workspace::Nodes) == 36);
    CHECK(rows(Workspace::Mesh) == 29);
    CHECK(rows(Workspace::Uv) == 26);
    CHECK(rows(Workspace::Normals) == 31);
    CHECK(rows(Workspace::Skin) == 40);
    CHECK(rows(Workspace::Physics) == 26);
    CHECK(rows(Workspace::Materials) == 38);
    CHECK(rows(Workspace::Effects) == 34);
    CHECK(rows(Workspace::Animations) == 54);
    CHECK(rows(Workspace::Profiles) == 38);
    CHECK(rows(Workspace::Workshop) == 29 + 5 + 5 + 3 + 3);
    // A legacy model's Debug View is one row shorter (§5.4).
    CHECK(edit::RowCount(Workspace::Preview, DebugViewFamily::Legacy) == 46);
}

TEST_CASE("the background and what lights the view are every workspace's, and no wheel's", "[viewport]") {
    struct Row {
        edit::ViewRow row;
        edit::ViewMenu menu;
    };
    for (const Row& r : {Row{edit::ViewRow::Background, edit::ViewMenu::View},
                         Row{edit::ViewRow::Exposure, edit::ViewMenu::Shading},
                         Row{edit::ViewRow::Lighting, edit::ViewMenu::Shading}}) {
        INFO(edit::InfoOf(r.row).key);
        CHECK(edit::InfoOf(r.row).menu == r.menu);
        CHECK(!edit::InfoOf(r.row).wheel);
        for (const Workspace workspace : kEvery) {
            INFO(WorkspaceKey(workspace));
            CHECK(edit::Offers(workspace, r.row));
        }
    }
}

TEST_CASE("the free camera's lens is one for every workspace that draws the model, and is saved", "[viewport]") {
    edit::EditSession session = Session();
    edit::ViewportStates states;
    for (const Workspace workspace : kEvery) {
        INFO(WorkspaceKey(workspace));
        // The stage looks through a camera of its own.
        CHECK(edit::Offers(workspace, edit::ViewRow::Orthographic) == (workspace != Workspace::Effects));
        CHECK(!edit::ResolveViewport(workspace, states, &session).orthographic);
    }
    states.orthographic = true;
    for (const Workspace workspace : kEvery) {
        INFO(WorkspaceKey(workspace));
        CHECK(edit::ResolveViewport(workspace, states, &session).orthographic == (workspace != Workspace::Effects));
    }

    ini::IniMap file;
    edit::SaveViewport(file, states);
    REQUIRE(file.Get("Viewport.Orthographic"));
    CHECK(*file.Get("Viewport.Orthographic") == "1");
    edit::ViewportStates loaded;
    edit::LoadViewport(file, loaded);
    CHECK(loaded.orthographic);
}

TEST_CASE("the posing aids are Show rows of Animations alone, repeated on its wheel", "[viewport]") {
    // EDIT_MODE_ANIMATION_NEXT_PLAN.md P5. node_commands_test holds each to its
    // Animate ▸ entry.
    const edit::ViewRow aids[] = {edit::ViewRow::MotionTrail, edit::ViewRow::Ghosts,      edit::ViewRow::GhostEvery,
                                  edit::ViewRow::GhostStyle,  edit::ViewRow::ChannelPips, edit::ViewRow::KeyedRing};
    for (const edit::ViewRow row : aids) {
        INFO(edit::InfoOf(row).key);
        CHECK(edit::InfoOf(row).menu == edit::ViewMenu::Show);
        CHECK(edit::InfoOf(row).wheel);
        for (const Workspace workspace : kEvery)
            CHECK(edit::Offers(workspace, row) == (workspace == Workspace::Animations));
    }
}

TEST_CASE("Auto Animate Camera is the Animations workspace's alone and is never saved", "[viewport]") {
    for (const Workspace workspace : kEvery) {
        INFO(WorkspaceKey(workspace));
        CHECK(edit::Offers(workspace, edit::ViewRow::AutoCamera) == (workspace == Workspace::Animations));
    }
    edit::ViewportStates states;
    CHECK(!states.autoCamera);
    states.autoCamera = true;
    ini::IniMap file;
    edit::SaveViewport(file, states);
    edit::ViewportStates loaded;
    edit::LoadViewport(file, loaded);
    CHECK(!loaded.autoCamera);
}

TEST_CASE("the four surfaces, Edges and Vertices are offered wherever the model is drawn",
          "[viewport]") {
    for (const Workspace workspace : kEvery) {
        INFO(WorkspaceKey(workspace));
        // The stage draws no model, and a surface but Shaded would hide what it does draw.
        const bool model = workspace != Workspace::Effects;
        for (const edit::ViewRow row : {edit::ViewRow::Shaded, edit::ViewRow::Unshaded, edit::ViewRow::Clay,
                                        edit::ViewRow::SeeThrough})
            CHECK(edit::Offers(workspace, row) == model);
        CHECK(edit::Offers(workspace, edit::ViewRow::Edges) == model);
        CHECK(edit::Offers(workspace, edit::ViewRow::Vertices) == model);
    }
    // The weights lie over the surface Skin has up, and UV's leaves its checker.
    edit::EditSession session = Session();
    edit::ViewportStates states;
    states.Of(Workspace::Skin).view = DebugView::SeeThrough;
    states.Of(Workspace::Uv).view = DebugView::LightingGrey;
    states.Of(Workspace::Normals).view = DebugView::Albedo;
    CHECK(edit::ResolveViewport(Workspace::Skin, states, &session).view == DebugView::SeeThrough);
    CHECK(edit::ResolveViewport(Workspace::Uv, states, &session).view == DebugView::LightingGrey);
    session.State<edit::NormalsViewOptions>().clay = false;
    CHECK(edit::ResolveViewport(Workspace::Normals, states, &session).view == DebugView::Albedo);
}

TEST_CASE("particles and ribbons are offered where a model plays and nowhere else", "[viewport]") {
    // The request's own example.
    for (const Workspace workspace : kEvery) {
        INFO(WorkspaceKey(workspace));
        const bool plays = workspace == Workspace::Preview || workspace == Workspace::Materials ||
                           workspace == Workspace::Animations || workspace == Workspace::Profiles ||
                           workspace == Workspace::Workshop;
        CHECK(edit::Offers(workspace, edit::ViewRow::Particles) == plays);
        CHECK(edit::Offers(workspace, edit::ViewRow::Ribbons) == plays);
    }
}

TEST_CASE("geosets can be hidden wherever the model is drawn, and a level picked where it is looked at",
          "[viewport]") {
    for (const Workspace workspace : kEvery) {
        INFO(WorkspaceKey(workspace));
        // The stage draws no model.
        CHECK(edit::Offers(workspace, edit::ViewRow::Geosets) == (workspace != Workspace::Effects));
        CHECK(edit::Offers(workspace, edit::ViewRow::Lod) ==
              (workspace == Workspace::Preview || workspace == Workspace::Mesh));
    }
}

TEST_CASE("a workspace at rest draws no effects, markers or physics, whatever Preview has ticked", "[viewport]") {
    edit::EditSession session = Session();
    edit::ViewportStates states;
    for (const edit::ShowFlag flag : kEveryFlag)
        states.SetShown(Workspace::Preview, flag, true);
    const edit::ViewportFrame preview = edit::ResolveViewport(Workspace::Preview, states, nullptr);
    CHECK(preview.particles);
    CHECK(preview.ribbons);
    CHECK(preview.events);
    CHECK(preview.collisions);
    CHECK(preview.lights);
    CHECK(preview.physics);

    for (const Workspace workspace : {Workspace::Nodes, Workspace::Mesh, Workspace::Uv, Workspace::Normals,
                                      Workspace::Skin, Workspace::Physics}) {
        INFO(WorkspaceKey(workspace));
        const edit::ViewportFrame frame = edit::ResolveViewport(workspace, states, &session);
        CHECK(!frame.particles);
        CHECK(!frame.ribbons);
        CHECK(!frame.events);
        CHECK(!frame.collisions);
        CHECK(!frame.lights);
        CHECK(!frame.physics);
        CHECK(frame.grid);
    }
}

TEST_CASE("what a workspace holds is on though it offers no row for it", "[viewport]") {
    edit::EditSession session = Session();
    edit::ViewportStates states;
    // The stage is made of effects, whatever any tick says.
    states.SetShown(Workspace::Preview, edit::kShowParticles, false);
    states.SetShown(Workspace::Preview, edit::kShowRibbons, false);
    const edit::ViewportFrame stage = edit::ResolveViewport(Workspace::Effects, states, &session);
    CHECK(stage.particles);
    CHECK(stage.ribbons);
    // And it is never under a debug view, which would hide them.
    states.Of(Workspace::Effects).view = DebugView::Roughness;
    CHECK(edit::ResolveViewport(Workspace::Effects, states, &session).view == DebugView::Off);
    // Its grid is its own.
    session.EffectView().grid = false;
    CHECK(!edit::ResolveViewport(Workspace::Effects, states, &session).grid);
    CHECK(edit::ResolveViewport(Workspace::Preview, states, nullptr).grid);

    // Materials and Profiles play the model as the game plays it.
    CHECK(edit::ResolveViewport(Workspace::Materials, states, &session).events);
    CHECK(edit::ResolveViewport(Workspace::Profiles, states, &session).events);
}

TEST_CASE("UV's checker is UV's surface, and no other workspace's view moves for it", "[viewport]") {
    edit::EditSession session = Session();
    edit::ViewportStates states;
    // A view left up in Preview: the leak was that UV then showed no checker.
    states.Of(Workspace::Preview).view = DebugView::SeeThrough;
    const edit::ViewportStates before = states;

    session.UvView().backdrop = edit::UvBackdrop::Checker;
    CHECK(edit::ResolveViewport(Workspace::Uv, states, &session).view == DebugView::UvChecker);
    // Any set past the first rides the second stream.
    session.UvView().set = 1;
    CHECK(edit::ResolveViewport(Workspace::Uv, states, &session).view == DebugView::UvChecker2);
    session.UvView().set = 0;

    // Preview resolves what Preview had, and nothing wrote a state.
    CHECK(edit::ResolveViewport(Workspace::Preview, states, &session).view == DebugView::SeeThrough);
    CHECK(edit::ResolveViewport(Workspace::Mesh, states, &session).view == DebugView::Off);
    for (const Workspace workspace : kEvery)
        CHECK(states.Of(workspace).view == before.Of(workspace).view);

    // Off the checker, UV shows its own state's view.
    session.UvView().backdrop = edit::UvBackdrop::Texture;
    CHECK(edit::ResolveViewport(Workspace::Uv, states, &session).view == DebugView::Off);
    states.Of(Workspace::Uv).view = DebugView::Albedo;
    CHECK(edit::ResolveViewport(Workspace::Uv, states, &session).view == DebugView::Albedo);
}

TEST_CASE("Normals' clay is Normals' surface, and leaving it leaves Preview as it was", "[viewport]") {
    edit::EditSession session = Session();
    edit::ViewportStates states;
    states.Of(Workspace::Preview).view = DebugView::Albedo;

    edit::NormalsViewOptions& normals = session.State<edit::NormalsViewOptions>();
    REQUIRE(normals.clay);
    CHECK(edit::ResolveViewport(Workspace::Normals, states, &session).view == DebugView::LightingGrey);
    CHECK(edit::ResolveViewport(Workspace::Preview, states, &session).view == DebugView::Albedo);
    CHECK(states.Of(Workspace::Preview).view == DebugView::Albedo);

    normals.clay = false;
    CHECK(edit::ResolveViewport(Workspace::Normals, states, &session).view == DebugView::Off);
    states.Of(Workspace::Normals).view = DebugView::SeeThrough;
    CHECK(edit::ResolveViewport(Workspace::Normals, states, &session).view == DebugView::SeeThrough);
}

TEST_CASE("a shared row is one tick for every workspace, and the rest are each workspace's own", "[viewport]") {
    REQUIRE(edit::InfoOf(edit::ViewRow::Grid).shared);
    edit::ViewportStates states;
    states.SetShown(Workspace::Mesh, edit::kShowGrid, false);
    for (const Workspace workspace : kEvery) {
        INFO(WorkspaceKey(workspace));
        CHECK(!states.Shown(workspace, edit::kShowGrid));
    }
    // Particles off in Animations stay on in Preview.
    states.SetShown(Workspace::Animations, edit::kShowParticles, false);
    CHECK(states.Shown(Workspace::Preview, edit::kShowParticles));
    CHECK(!edit::ResolveViewport(Workspace::Animations, states, nullptr).particles);
    CHECK(edit::ResolveViewport(Workspace::Preview, states, nullptr).particles);
}

TEST_CASE("the LOD pick is a parsed file's, and Edges and Vertices only where the profile has them", "[viewport]") {
    edit::EditSession session = Session();
    edit::ViewportStates states;
    states.Of(Workspace::Preview).lod = 2;
    CHECK(edit::ResolveViewport(Workspace::Preview, states, nullptr).lod == 2);
    // An edited document holds level 0 alone: the level its row pins is the
    // document's own preview, never the saved state's.
    CHECK(edit::ResolveViewport(Workspace::Preview, states, &session).lod == -1);
    states.Of(Workspace::Mesh).lod = 2;
    CHECK(edit::ResolveViewport(Workspace::Mesh, states, &session).lod == -1);

    states.Of(Workspace::Mesh).edges = true;
    states.Of(Workspace::Effects).edges = true;
    CHECK(edit::ResolveViewport(Workspace::Mesh, states, &session).edges);
    CHECK(!edit::ResolveViewport(Workspace::Effects, states, &session).edges);
    // Each is its own tick.
    CHECK(!edit::ResolveViewport(Workspace::Mesh, states, &session).vertices);
    states.Of(Workspace::Mesh).vertices = true;
    states.Of(Workspace::Effects).vertices = true;
    states.Of(Workspace::Mesh).edges = false;
    CHECK(edit::ResolveViewport(Workspace::Mesh, states, &session).vertices);
    CHECK(!edit::ResolveViewport(Workspace::Mesh, states, &session).edges);
    CHECK(!edit::ResolveViewport(Workspace::Effects, states, &session).vertices);
}

TEST_CASE("Edges and Vertices switch a level's cage where there is one, which opens with both", "[viewport]") {
    edit::EditSession session = Session();
    edit::ViewportStates states;
    const auto now = [&](Workspace workspace) { return edit::ResolveViewport(workspace, states, &session); };
    const auto rows = [&](Workspace workspace) { return edit::CageOf(workspace, states, &session); };

    // The Mesh level has no cage, and its rows are the whole model's.
    session.SetLevel(edit::MeshLevel::Mesh);
    CHECK(!rows(Workspace::Mesh).edges);
    CHECK(!now(Workspace::Mesh).cage);
    CHECK(!now(Workspace::Mesh).edges);
    // A level has its lines, and at points its dots.
    session.SetLevel(edit::MeshLevel::Edge);
    CHECK(now(Workspace::Mesh).cage);
    CHECK(!now(Workspace::Mesh).dots);
    session.SetLevel(edit::MeshLevel::Vertex);
    CHECK(now(Workspace::Mesh).cage);
    CHECK(now(Workspace::Mesh).dots);
    CHECK(now(Workspace::Normals).dots);

    // UV's own level says which, not the Mesh workspace's.
    session.UvView().level = edit::UvLevel::Face;
    CHECK(now(Workspace::Uv).cage);
    CHECK(!now(Workspace::Uv).dots);
    session.UvView().level = edit::UvLevel::Vertex;
    CHECK(now(Workspace::Uv).dots);
    session.UvView().meshLevel = true;
    CHECK(!now(Workspace::Uv).dots);
    session.UvView().meshLevel = false;

    // Physics and the Workshop have one while faces, or points, are chosen.
    CHECK(!now(Workspace::Physics).cage);
    session.PhysicsView().chooseFaces = true;
    CHECK(now(Workspace::Physics).cage);
    CHECK(!now(Workspace::Workshop).cage);
    states.choosingPoints = true;
    CHECK(now(Workspace::Workshop).cage);
    // No document being edited, no cage.
    CHECK(!edit::ResolveViewport(Workspace::Uv, states, nullptr).cage);

    // Unticked in UV, the model is bare there and nowhere else.
    edit::EdgesTick(states.Of(Workspace::Uv), rows(Workspace::Uv)) = false;
    edit::VerticesTick(states.Of(Workspace::Uv), rows(Workspace::Uv)) = false;
    CHECK(!now(Workspace::Uv).cage);
    CHECK(!now(Workspace::Uv).dots);
    CHECK(!now(Workspace::Uv).edges);
    CHECK(!now(Workspace::Uv).vertices);
    CHECK(now(Workspace::Mesh).cage);

    // The whole model's edges go with the cage at a level, and are back above it.
    states.Of(Workspace::Mesh).edges = true;
    edit::EdgesTick(states.Of(Workspace::Mesh), rows(Workspace::Mesh)) = false;
    CHECK(!now(Workspace::Mesh).cage);
    CHECK(!now(Workspace::Mesh).edges);
    session.SetLevel(edit::MeshLevel::Mesh);
    CHECK(now(Workspace::Mesh).edges);

    // Saved apart, so a file from before opens with its cages up.
    ini::IniMap file;
    edit::SaveViewport(file, states);
    REQUIRE(file.Get("Viewport.uv.CageEdges"));
    CHECK(!file.Get("Viewport.preview.CageEdges"));
    edit::ViewportStates loaded;
    edit::LoadViewport(file, loaded);
    CHECK(!loaded.Of(Workspace::Uv).cageEdges);
    CHECK(!loaded.Of(Workspace::Uv).cageVertices);
    CHECK(!loaded.Of(Workspace::Mesh).cageEdges);
    CHECK(loaded.Of(Workspace::Mesh).cageVertices);
    CHECK(loaded.Of(Workspace::Normals).cageEdges);
    ini::IniMap old;
    old.Set("Viewport.mesh.Edges", "0");
    edit::ViewportStates opened;
    edit::LoadViewport(old, opened);
    CHECK(opened.Of(Workspace::Mesh).cageEdges);
}

TEST_CASE("Backfaces is its own row where a level's cage is drawn, off until ticked, and saved", "[viewport]") {
    // The user's ask of 2026-10-15: Select Through picks behind the surface,
    // and whether the cage's far side is drawn is the viewport's to say.
    edit::EditSession session = Session();
    edit::ViewportStates states;
    for (const Workspace workspace : kEvery) {
        INFO(WorkspaceKey(workspace));
        CHECK(edit::Offers(workspace, edit::ViewRow::Backfaces) ==
              (workspace == Workspace::Mesh || workspace == Workspace::Uv || workspace == Workspace::Normals ||
               workspace == Workspace::Physics));
        CHECK(!edit::ResolveViewport(workspace, states, &session).backfaces);
    }
    states.Of(Workspace::Mesh).backfaces = true;
    states.Of(Workspace::Skin).backfaces = true;
    CHECK(edit::ResolveViewport(Workspace::Mesh, states, &session).backfaces);
    CHECK(!edit::ResolveViewport(Workspace::Uv, states, &session).backfaces);
    CHECK(!edit::ResolveViewport(Workspace::Skin, states, &session).backfaces);

    ini::IniMap file;
    edit::SaveViewport(file, states);
    REQUIRE(file.Get("Viewport.mesh.Backfaces"));
    CHECK(!file.Get("Viewport.skin.Backfaces"));
    edit::ViewportStates loaded;
    edit::LoadViewport(file, loaded);
    CHECK(loaded.Of(Workspace::Mesh).backfaces);
    CHECK(!loaded.Of(Workspace::Uv).backfaces);
}

TEST_CASE("the state survives the settings file, and it is the state that is saved", "[viewport]") {
    edit::EditSession session = Session();
    edit::ViewportStates states;
    states.Of(Workspace::Preview).view = DebugView::Roughness;
    states.Of(Workspace::Preview).lod = 1;
    states.Of(Workspace::Mesh).view = DebugView::SeeThrough;
    states.Of(Workspace::Mesh).edges = true;
    states.Of(Workspace::Skin).view = DebugView::LightingGrey;
    states.Of(Workspace::Skin).vertices = true;
    states.SetShown(Workspace::Preview, edit::kShowCollisions, true);
    states.SetShown(Workspace::Preview, edit::kShowPhysics, true);
    states.SetShown(Workspace::Animations, edit::kShowRibbons, false);
    states.SetShown(Workspace::Preview, edit::kShowGrid, false);

    // Saved while Mesh is up, which holds particles off: Preview's tick is
    // still what the file gets.
    REQUIRE(!edit::ResolveViewport(Workspace::Mesh, states, &session).particles);
    ini::IniMap file;
    edit::SaveViewport(file, states);
    REQUIRE(file.Get("Viewport.preview.Particles"));
    CHECK(*file.Get("Viewport.preview.Particles") == "1");
    // A row a workspace does not offer has no key of its own.
    CHECK(!file.Get("Viewport.mesh.Particles"));
    // The level is a setting for a parsed file alone, and that is Preview's.
    CHECK(file.Get("Viewport.preview.Lod"));
    CHECK(!file.Get("Viewport.mesh.Lod"));
    CHECK(file.Get("Viewport.Grid"));

    edit::ViewportStates loaded;
    edit::LoadViewport(file, loaded);
    for (const Workspace workspace : kEvery) {
        INFO(WorkspaceKey(workspace));
        CHECK(loaded.Of(workspace).view == states.Of(workspace).view);
        CHECK(loaded.Of(workspace).edges == states.Of(workspace).edges);
        CHECK(loaded.Of(workspace).vertices == states.Of(workspace).vertices);
        CHECK(loaded.Of(workspace).lod == states.Of(workspace).lod);
        for (const edit::ShowFlag flag : kEveryFlag)
            if (edit::FlagsOffered(workspace) & flag)
                CHECK(loaded.Shown(workspace, flag) == states.Shown(workspace, flag));
    }
    // The eye is a session's, never the file's.
    states.overlaysOff = true;
    ini::IniMap again;
    edit::SaveViewport(again, states);
    edit::ViewportStates fresh;
    edit::LoadViewport(again, fresh);
    CHECK(!fresh.overlaysOff);
}

TEST_CASE("a settings file from before the bar opens into the picture it left", "[viewport]") {
    ini::IniMap file;
    file.Set("Display.HdDebugMode", "10"); // Roughness
    file.Set("Display.ShowGrid", "0");
    file.Set("Display.ShowParticles", "0");
    file.Set("Display.ShowRibbons", "1");
    file.Set("Display.ShowEvents", "0");
    file.Set("Display.ShowCollisions", "1");
    file.Set("Display.ShowLights", "0");
    file.Set("Display.ShowPhysicsDynamic", "0");
    file.Set("Display.ShowPhysicsCloth", "1");
    file.Set("Display.LodOverride", "2");

    edit::ViewportStates states;
    edit::LoadViewport(file, states);
    const edit::ViewportFrame preview = edit::ResolveViewport(Workspace::Preview, states, nullptr);
    CHECK(preview.view == DebugView::Roughness);
    CHECK(!preview.grid);
    CHECK(!preview.particles);
    CHECK(preview.ribbons);
    CHECK(!preview.events);
    CHECK(preview.collisions);
    CHECK(!preview.lights);
    // Four overlays were four toggles: any of them is the one row.
    CHECK(preview.physics);
    CHECK(preview.lod == 2);
    // The one tick there was is every workspace's that offers the row.
    CHECK(!states.Shown(Workspace::Animations, edit::kShowParticles));
    CHECK(!states.Shown(Workspace::Workshop, edit::kShowEvents));
    // The view was one global, and it was Preview's: no other workspace opens on it.
    CHECK(states.Of(Workspace::Mesh).view == DebugView::Off);

    // A checker saved while the UV workspace was up was never Preview's pick.
    ini::IniMap checker;
    checker.Set("Display.HdDebugMode", "25");
    edit::ViewportStates fromChecker;
    edit::LoadViewport(checker, fromChecker);
    CHECK(fromChecker.Of(Workspace::Preview).view == DebugView::Off);

    // Once the bar has saved, the old keys are not read again.
    ini::IniMap both;
    both.Set("Display.HdDebugMode", "10");
    both.Set("Viewport.preview.View", "1");
    edit::ViewportStates fromBoth;
    edit::LoadViewport(both, fromBoth);
    CHECK(fromBoth.Of(Workspace::Preview).view == DebugView::Albedo);
    // And a number that is no view is no view.
    ini::IniMap bad;
    bad.Set("Viewport.preview.View", "99");
    edit::ViewportStates fromBad;
    edit::LoadViewport(bad, fromBad);
    CHECK(fromBad.Of(Workspace::Preview).view == DebugView::Off);
}

TEST_CASE("Skin draws its own rig, and the node view Nodes and Animations share is not rewritten", "[viewport]") {
    edit::EditSession session = Session();
    // What a user left in Nodes.
    session.View().showHelpers = true;
    session.View().showBones = false;
    session.View().depth = edit::SkeletonDepth::Ghost;
    session.View().hierarchyRadius = 2;

    const edit::NodeViewOptions rig = edit::SkinRigView(session);
    // Skin opens on bones, always over the mesh, and no other kind.
    CHECK(rig.showBones);
    CHECK(rig.depth == edit::SkeletonDepth::Always);
    CHECK(!rig.showHelpers);
    CHECK(!rig.showAttachments);
    CHECK(!rig.showCollision);
    // Emphasis stays the shared view's; its bones are lines, as it offers
    // no Solid Bones row.
    CHECK(rig.hierarchyRadius == 2);
    session.View().solidBones = true;
    CHECK(!edit::SkinRigView(session).solidBones);
    // And Nodes still has what it had.
    CHECK(session.View().showHelpers);
    CHECK(!session.View().showBones);
    CHECK(session.View().depth == edit::SkeletonDepth::Ghost);

    session.SkinView().bones = false;
    session.SkinView().depth = static_cast<u8>(edit::SkeletonDepth::Occlude);
    const edit::NodeViewOptions put = edit::SkinRigView(session);
    CHECK(!put.showBones);
    CHECK(put.depth == edit::SkeletonDepth::Occlude);
}

TEST_CASE("the old wireframe views open as a surface with Edges", "[viewport]") {
    // VIEWPORT_MENU_REDESIGN.md §5.2: four views existed for edges alone. A
    // file that holds one opens on the pair that draws it now.
    struct Was {
        const char* number;
        DebugView view;
    };
    const Was cases[] = {
        {"20", DebugView::SeeThrough},   // Wireframe
        {"21", DebugView::Albedo},       // Unshaded + Wireframe + Vertices
        {"22", DebugView::Off},          // Team Color + Wireframe
        {"23", DebugView::LightingGrey}, // Wireframe + White Mesh
    };
    for (const Was& was : cases) {
        INFO(was.number);
        ini::IniMap legacy;
        legacy.Set("Display.HdDebugMode", was.number);
        edit::ViewportStates states;
        edit::LoadViewport(legacy, states);
        CHECK(states.Of(Workspace::Preview).view == was.view);
        CHECK(states.Of(Workspace::Preview).edges);
        // One of the four drew the points too.
        CHECK(states.Of(Workspace::Preview).vertices == (was.view == DebugView::Albedo));

        // And from a file the bar's first build saved.
        ini::IniMap saved;
        saved.Set("Viewport.mesh.View", was.number);
        edit::ViewportStates again;
        edit::LoadViewport(saved, again);
        CHECK(again.Of(Workspace::Mesh).view == was.view);
        CHECK(again.Of(Workspace::Mesh).edges);
    }
    // See-Through alone was never a wireframe.
    ini::IniMap through;
    through.Set("Display.HdDebugMode", "24");
    edit::ViewportStates states;
    edit::LoadViewport(through, states);
    CHECK(states.Of(Workspace::Preview).view == DebugView::SeeThrough);
    CHECK(!states.Of(Workspace::Preview).edges);
}

TEST_CASE("a workspace opens only on a view its Shading can leave again", "[viewport]") {
    ini::IniMap file;
    // A material channel: Preview, Materials and Profiles have the submenu.
    for (const char* workspace : {"preview", "materials", "profiles", "mesh", "nodes", "uv", "skin"})
        file.Set(std::string("Viewport.") + workspace + ".View", "10");
    // Clay in Normals, where it is the session's option; an Edges and a
    // Vertices tick in Effects, which has no such row, and in UV, which has.
    file.Set("Viewport.normals.View", "6");
    for (const char* workspace : {"effects", "uv"})
        for (const char* row : {".Edges", ".Vertices"})
            file.Set(std::string("Viewport.") + workspace + row, "1");
    file.Set("Viewport.physics.View", "6");
    edit::ViewportStates states;
    edit::LoadViewport(file, states);
    CHECK(states.Of(Workspace::Preview).view == DebugView::Roughness);
    CHECK(states.Of(Workspace::Materials).view == DebugView::Roughness);
    CHECK(states.Of(Workspace::Profiles).view == DebugView::Roughness);
    CHECK(states.Of(Workspace::Mesh).view == DebugView::Off);
    CHECK(states.Of(Workspace::Nodes).view == DebugView::Off);
    CHECK(states.Of(Workspace::Uv).view == DebugView::Off);
    CHECK(states.Of(Workspace::Skin).view == DebugView::Off);
    CHECK(states.Of(Workspace::Normals).view == DebugView::Off);
    CHECK(!states.Of(Workspace::Effects).edges);
    CHECK(!states.Of(Workspace::Effects).vertices);
    CHECK(states.Of(Workspace::Uv).edges);
    CHECK(states.Of(Workspace::Uv).vertices);
    // Clay is one of the four where a workspace has the four.
    CHECK(states.Of(Workspace::Physics).view == DebugView::LightingGrey);
}

TEST_CASE("the chip counts what the workspace can hide: meshes where there are meshes", "[viewport]") {
    edit::EditSession session = Session();
    // Three meshes; the second was built as two geosets, and one geoset of the
    // third is hidden without the other.
    const std::vector<std::vector<u32>> meshes = {{0}, {1, 2}, {3, 4}};
    const std::vector<i32> hidden = {1, 2, 3};

    // An edited document: a mesh is hidden when all of it is.
    CHECK(edit::HiddenCount(Workspace::Mesh, &session, hidden, meshes).hidden == 1);
    // A parsed file has geosets and nothing else to count.
    CHECK(edit::HiddenCount(Workspace::Preview, nullptr, hidden, {}).hidden == 3);
    CHECK(edit::HiddenCount(Workspace::Preview, nullptr, {}, {}).hidden == 0);

    // The rig, where its bodies are drawn, and never where they are not.
    session.View().hidden.Add(0);
    session.View().frozen.Add(0);
    const edit::HiddenNote nodes = edit::HiddenCount(Workspace::Nodes, &session, {}, meshes);
    CHECK(nodes.hidden == 1);
    CHECK(nodes.frozen == 1);
    CHECK(edit::HiddenCount(Workspace::Animations, &session, {}, meshes).hidden == 1);
    CHECK(edit::HiddenCount(Workspace::Skin, &session, hidden, meshes).hidden == 2);
    const edit::HiddenNote mesh = edit::HiddenCount(Workspace::Mesh, &session, {}, meshes);
    CHECK(mesh.hidden == 0);
    CHECK(mesh.frozen == 0);
}

TEST_CASE("the eye takes the overlays away and leaves every tick where it was", "[viewport]") {
    edit::EditSession session = Session();
    edit::ViewportStates states;
    for (const edit::ShowFlag flag : kEveryFlag)
        states.SetShown(Workspace::Preview, flag, true);
    const edit::ViewportStates before = states;
    const edit::ViewportFrame on = edit::ResolveViewport(Workspace::Preview, states, nullptr);

    states.overlaysOff = true;
    const edit::ViewportFrame off = edit::ResolveViewport(Workspace::Preview, states, nullptr);
    // What is drawn over the model goes.
    CHECK(!off.grid);
    CHECK(!off.references);
    CHECK(!off.collisions);
    CHECK(!off.lights);
    CHECK(!off.physics);
    // The model's own effects are the model: a clean look still has them.
    CHECK(off.particles);
    CHECK(off.ribbons);
    CHECK(off.events);
    CHECK(off.view == on.view);
    // The stage's ground grid is an overlay too.
    CHECK(!edit::ResolveViewport(Workspace::Effects, states, &session).grid);
    // No tick moved, so on again is where it was.
    CHECK(states.shared == before.shared);
    for (const Workspace workspace : kEvery)
        CHECK(states.Of(workspace).shown == before.Of(workspace).shown);
    states.overlaysOff = false;
    CHECK(edit::ResolveViewport(Workspace::Preview, states, nullptr) == on);

    // What it hides is every Show row but the model's own: its effects, its
    // geosets, the ghosts of its hidden meshes and how a tool draws it.
    for (u32 r = 0; r < static_cast<u32>(edit::ViewRow::Count); ++r) {
        const edit::ViewRow row = static_cast<edit::ViewRow>(r);
        const bool effects = row == edit::ViewRow::Particles || row == edit::ViewRow::Ribbons ||
                             row == edit::ViewRow::Events || row == edit::ViewRow::Geosets ||
                             row == edit::ViewRow::HiddenMeshes || row == edit::ViewRow::ExplodedView ||
                             row == edit::ViewRow::PieceLook || row == edit::ViewRow::PortraitLighting;
        INFO(edit::InfoOf(row).key);
        CHECK(edit::EyeHides(row) == (edit::InfoOf(row).menu == edit::ViewMenu::Show && !effects));
    }
}

// ---- Reference planes (edit/reference_planes.h) ----------------------------------

namespace {

bool Near(const Vector3f& a, const Vector3f& b) {
    return std::abs(a.x - b.x) < 1.0e-4f && std::abs(a.y - b.y) < 1.0e-4f && std::abs(a.z - b.z) < 1.0e-4f;
}
bool Near(const Vector2f& a, const Vector2f& b) {
    return std::abs(a.x - b.x) < 1.0e-5f && std::abs(a.y - b.y) < 1.0e-5f;
}

} // namespace

TEST_CASE("the reference planes are one tick for every workspace that draws a model", "[viewport][refplane]") {
    REQUIRE(edit::InfoOf(edit::ViewRow::References).shared);
    for (const Workspace workspace : kEvery) {
        INFO(WorkspaceKey(workspace));
        CHECK(edit::Offers(workspace, edit::ViewRow::References) == (workspace != Workspace::Effects));
    }
    edit::ViewportStates states;
    // On until the user says otherwise: nothing is drawn before a plane is set up.
    CHECK(edit::ResolveViewport(Workspace::Mesh, states, nullptr).references);
    states.SetShown(Workspace::Mesh, edit::kShowReferences, false);
    CHECK(!edit::ResolveViewport(Workspace::Preview, states, nullptr).references);
    CHECK(!edit::ResolveViewport(Workspace::Effects, states, nullptr).references);
}

TEST_CASE("a reference view's axes are the view cube camera's", "[refplane]") {
    // Renderer space: +X forward, +Y left, +Z up. Front looks back along +X.
    const edit::ReferenceBasis front = edit::BasisOf(edit::ReferenceView::Front);
    CHECK(Near(front.back, {1, 0, 0}));
    CHECK(Near(front.right, {0, 1, 0}));
    CHECK(Near(front.up, {0, 0, 1}));
    const edit::ReferenceBasis right = edit::BasisOf(edit::ReferenceView::Right);
    CHECK(Near(right.back, {0, 1, 0}));
    CHECK(Near(right.right, {-1, 0, 0}));
    CHECK(Near(right.up, {0, 0, 1}));
    const edit::ReferenceBasis top = edit::BasisOf(edit::ReferenceView::Top);
    CHECK(Near(top.back, {0, 0, 1}));
    CHECK(Near(top.right, {0, 1, 0}));
    CHECK(Near(top.up, {-1, 0, 0}));
    // Each a right-handed frame, seen from the front of its picture.
    for (u8 v = 0; v < static_cast<u8>(edit::ReferenceView::Count); ++v) {
        const edit::ReferenceBasis b = edit::BasisOf(static_cast<edit::ReferenceView>(v));
        const Vector3f cross{b.right.y * b.up.z - b.right.z * b.up.y, b.right.z * b.up.x - b.right.x * b.up.z,
                             b.right.x * b.up.y - b.right.y * b.up.x};
        CHECK(Near(cross, b.back));
    }
}

TEST_CASE("a plane shows its measured region at its size, standing on its anchor", "[refplane]") {
    edit::ReferencePlane plane = edit::DefaultPlane(edit::ReferenceView::Front);
    REQUIRE(plane.anchor == edit::ReferenceAnchor::Bottom);
    // The sheet's front view: 400 by 600 pixels, 100 from the left, 50 down.
    plane.cropX = 100.0f;
    plane.cropY = 50.0f;
    plane.cropW = 400.0f;
    plane.cropH = 600.0f;
    const f32 aspect = edit::SeenAspect(plane, 1600, 1000);
    CHECK(std::abs(aspect - 400.0f / 600.0f) < 1.0e-6f);
    edit::SetHeight(plane, 300.0f, aspect);
    CHECK(std::abs(plane.width - 200.0f) < 1.0e-4f);

    const edit::ReferenceQuad quad = edit::QuadOf(plane, 1600, 1000);
    // Feet on the origin, centred: bottom-left, bottom-right, top-right, top-left.
    CHECK(Near(quad.corners[0], {0, -100, 0}));
    CHECK(Near(quad.corners[1], {0, 100, 0}));
    CHECK(Near(quad.corners[2], {0, 100, 300}));
    CHECK(Near(quad.corners[3], {0, -100, 300}));
    // The picture upright: its region's bottom-left at the plane's.
    CHECK(Near(quad.uv[0], {100.0f / 1600.0f, 650.0f / 1000.0f}));
    CHECK(Near(quad.uv[2], {500.0f / 1600.0f, 50.0f / 1000.0f}));
    // A grid of 10 units: the corners' places in cells, on the origin's lines.
    CHECK(Near(quad.grid[0], {-10.0f, 0.0f}));
    CHECK(Near(quad.grid[2], {10.0f, 30.0f}));

    // Pushed back, it stays square to its view.
    plane.distance = 50.0f;
    CHECK(Near(edit::QuadOf(plane, 1600, 1000).corners[0], {-50, -100, 0}));
    // Seen from its back, it is not drawn.
    const edit::ReferenceQuad back = edit::QuadOf(plane, 1600, 1000);
    CHECK(edit::FacesEye(back, {500, 0, 100}, {-1, 0, 0}, false));
    CHECK(!edit::FacesEye(back, {-500, 0, 100}, {1, 0, 0}, false));
    CHECK(!edit::FacesEye(back, {0, 0, 0}, {1, 0, 0}, true));
}

TEST_CASE("a turned or mirrored plane shows its region turned, and a sideways one swaps its shape",
          "[refplane]") {
    edit::ReferencePlane plane = edit::DefaultPlane(edit::ReferenceView::Top);
    plane.keepAspect = true;
    // A 200 by 100 picture, turned a quarter clockwise: seen 100 wide, 200 high.
    plane.turns = 1;
    CHECK(std::abs(edit::SeenAspect(plane, 200, 100) - 0.5f) < 1.0e-6f);
    const edit::ReferenceQuad turned = edit::QuadOf(plane, 200, 100);
    // Its picture's top-left now at the top-right; its bottom-left at the top-left.
    CHECK(Near(turned.uv[2], {0.0f, 0.0f}));
    CHECK(Near(turned.uv[3], {0.0f, 1.0f}));
    // Half a turn: upside down.
    plane.turns = 2;
    const edit::ReferenceQuad half = edit::QuadOf(plane, 200, 100);
    CHECK(Near(half.uv[0], {1.0f, 0.0f}));
    CHECK(Near(half.uv[2], {0.0f, 1.0f}));
    // Mirrored, upright: left and right trade.
    plane.turns = 0;
    plane.mirror = true;
    const edit::ReferenceQuad mirrored = edit::QuadOf(plane, 200, 100);
    CHECK(Near(mirrored.uv[0], {1.0f, 1.0f}));
    CHECK(Near(mirrored.uv[2], {0.0f, 0.0f}));
}

TEST_CASE("the model's origin and axes fall on the picture where the plane lays them", "[refplane]") {
    edit::ReferencePlane plane = edit::DefaultPlane(edit::ReferenceView::Front);
    plane.cropX = 100.0f;
    plane.cropY = 50.0f;
    plane.cropW = 400.0f;
    plane.cropH = 600.0f;
    edit::SetHeight(plane, 300.0f, edit::SeenAspect(plane, 1600, 1000));
    // Standing on its bottom middle: the origin is there, right runs along a
    // row and up runs up the picture.
    edit::ReferencePictureAxes axes = edit::PictureAxesOf(plane, 1600, 1000);
    CHECK(std::abs(axes.origin.x - 300.0f) < 1.0e-2f);
    CHECK(std::abs(axes.origin.y - 650.0f) < 1.0e-2f);
    CHECK(Near(axes.right, {1.0f, 0.0f}));
    CHECK(Near(axes.up, {0.0f, -1.0f}));
    // Half a unit a pixel: the anchor 50 units right puts the origin 100
    // pixels left of it.
    plane.right = 50.0f;
    axes = edit::PictureAxesOf(plane, 1600, 1000);
    CHECK(std::abs(axes.origin.x - 200.0f) < 1.0e-2f);
    CHECK(std::abs(axes.origin.y - 650.0f) < 1.0e-2f);
}

TEST_CASE("a plane sized by its object box lays the box on the object's size", "[refplane]") {
    edit::ReferenceObject object;
    object.size.data[0] = 300.0f; // length, X
    object.size.data[1] = 100.0f; // width, Y
    object.size.data[2] = 300.0f; // height, Z

    // Front: the box spans the width across and the height up, on the ground.
    edit::ReferencePlane front = edit::DefaultPlane(edit::ReferenceView::Front);
    front.boxX = 400.0f;
    front.boxY = 200.0f;
    front.boxW = 200.0f;
    front.boxH = 600.0f;
    front.fitBox = true;
    edit::FitToObject(front, object, 1000, 1000);
    CHECK(std::abs(front.width - 500.0f) < 1.0e-3f);
    CHECK(std::abs(front.height - 500.0f) < 1.0e-3f);
    const edit::ReferenceQuad quad = edit::QuadOf(front, 1000, 1000);
    const auto at = [](const edit::ReferenceQuad& q, f32 u, f32 v) {
        return q.corners[0] + (q.corners[1] - q.corners[0]) * u + (q.corners[3] - q.corners[0]) * v;
    };
    // Hundreds of units through a few products: a hundredth is exact enough.
    const auto close = [](const Vector3f& a, const Vector3f& b) {
        return std::abs(a.x - b.x) < 1.0e-2f && std::abs(a.y - b.y) < 1.0e-2f && std::abs(a.z - b.z) < 1.0e-2f;
    };
    CHECK(close(at(quad, 0.4f, 0.2f), {0, -50, 0}));
    CHECK(close(at(quad, 0.6f, 0.8f), {0, 50, 300}));

    // Right: across is back along X, so the box's left is the object's front.
    edit::ReferencePlane side = edit::DefaultPlane(edit::ReferenceView::Right);
    side.boxX = 100.0f;
    side.boxY = 100.0f;
    side.boxW = 800.0f;
    side.boxH = 300.0f;
    side.fitBox = true;
    object.size.data[0] = 400.0f;
    object.size.data[2] = 150.0f;
    edit::FitToObject(side, object, 1000, 500);
    CHECK(std::abs(side.width - 500.0f) < 1.0e-3f);
    CHECK(std::abs(side.height - 250.0f) < 1.0e-3f);
    const edit::ReferenceQuad seen = edit::QuadOf(side, 1000, 500);
    CHECK(close(at(seen, 0.1f, 0.2f), {200, 0, 0}));
    CHECK(close(at(seen, 0.9f, 0.8f), {-200, 0, 150}));

    // Without the switch, the plane stays as it was set by hand.
    side.fitBox = false;
    side.width = 7.0f;
    edit::FitToObject(side, object, 1000, 500);
    CHECK(side.width == 7.0f);
}

TEST_CASE("the object's other sizes follow the boxes' shapes from the one typed", "[refplane]") {
    edit::ReferencePlane top = edit::DefaultPlane(edit::ReferenceView::Top);
    top.boxW = 200.0f; // across: Y
    top.boxH = 600.0f; // up: X
    top.fitBox = true;
    edit::ReferencePlane side = edit::DefaultPlane(edit::ReferenceView::Right);
    side.boxW = 600.0f; // across: X
    side.boxH = 300.0f; // up: Z
    side.fitBox = true;
    edit::ReferenceObject object;
    object.size.data[0] = 300.0f;
    object.keep = 0;
    edit::ProportionObject(object, {top, side});
    CHECK(std::abs(object.size.data[1] - 100.0f) < 1.0e-3f);
    CHECK(std::abs(object.size.data[2] - 150.0f) < 1.0e-3f);
    // Typed freely, they stay.
    object.proportional = false;
    object.size.data[1] = 7.0f;
    edit::ProportionObject(object, {top, side});
    CHECK(object.size.data[1] == 7.0f);
}

TEST_CASE("a plane sized by its box keeps its place, then the next view comes to match it", "[refplane]") {
    std::vector<edit::ReferencePlane> planes = {edit::DefaultPlane(edit::ReferenceView::Front),
                                                edit::DefaultPlane(edit::ReferenceView::Right)};
    // Both the whole of a 1000 by 500 picture, set by hand at two scales.
    planes[0].width = 100.0f;
    planes[0].height = 50.0f;
    planes[1].width = 200.0f;
    planes[1].height = 100.0f;
    edit::ReferenceObject object;
    edit::StartFitting(planes[0], object, planes, 1000, 500);
    CHECK(planes[0].fitBox);
    CHECK(planes[0].boxW == 1000.0f);
    CHECK(planes[0].boxH == 500.0f);
    // Nothing else sizes the object yet: the front's width and height are its.
    CHECK(object.size.data[1] == 100.0f);
    CHECK(object.size.data[2] == 50.0f);
    CHECK(object.keep == 2);

    // The side sees the height the front gave: it is held, and the side scales to it.
    edit::StartFitting(planes[1], object, planes, 1000, 500);
    CHECK(object.keep == 2);
    edit::ProportionObject(object, planes);
    for (edit::ReferencePlane& plane : planes)
        edit::FitToObject(plane, object, 1000, 500);
    CHECK(std::abs(object.size.data[0] - 100.0f) < 1.0e-3f);
    CHECK(std::abs(planes[1].height - 50.0f) < 1.0e-3f);
    CHECK(std::abs(planes[1].width - 100.0f) < 1.0e-3f);
    CHECK(std::abs(planes[0].height - 50.0f) < 1.0e-3f);
}
