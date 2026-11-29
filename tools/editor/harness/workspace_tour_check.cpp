#include "harness/workspace_tour_check.h"

#include "app/viewer_app.h"
#include "documents/document.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "documents/workspace.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/mesh_pose.h"
#include "edit/physics_mode.h"
#include "edit/skin_pose.h"
#include "harness/ui_shot.h"
#include "io/load_task.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/document.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr i32 kQuietFrames = 3;
constexpr auto kSettleTimeout = std::chrono::seconds(180);
constexpr u64 kFnvBasis = 0xcbf29ce484222325ull;

u64 Fnv(u64 h, const void* data, usize size) {
    const auto* p = static_cast<const unsigned char*>(data);
    for (usize i = 0; i < size; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

template <class... A>
std::string Fmt(const char* format, A... args) {
    char text[512];
    std::snprintf(text, sizeof text, format, args...);
    return text;
}

/// The pose the actor was handed, each override's fields one by one (the
/// struct's padding is no one's).
u64 PoseHash(const renderer::model::Actor& actor) {
    u64 h = kFnvBasis;
    for (const NodeOverride& o : actor.hostOverrides) {
        h = Fnv(h, &o.node, sizeof o.node);
        h = Fnv(h, &o.m, sizeof o.m);
        h = Fnv(h, &o.replace, sizeof o.replace);
        h = Fnv(h, &o.space, sizeof o.space);
    }
    return h;
}

u64 DeformHash(const renderer::model::Actor& actor) {
    u64 h = kFnvBasis;
    for (const auto& d : actor.hostDeforms) {
        h = Fnv(h, &d.geoset, sizeof d.geoset);
        h = Fnv(h, d.positions.data(), d.positions.size_bytes());
        h = Fnv(h, d.normals.data(), d.normals.size_bytes());
    }
    return h;
}

usize CountOf(const std::vector<std::vector<u32>>& lists) {
    usize n = 0;
    for (const auto& list : lists)
        n += list.size();
    return n;
}

/// What the actor was told, as one line.
std::string Told(ViewerApp& app) {
    const DocumentState& state = app.Documents().ActiveState();
    EditService& edit = app.Edit();
    std::string line = state.mode == ViewerMode::Edit ? WorkspaceKey(state.workspace) : "(viewing)";
    if (state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop && state.workshop)
        line += Fmt("/%d", static_cast<int>(state.workshop->tool));
    const edit::EditSession* session = edit.Session();
    line += Fmt(" | rebuild %s | physics %s, mode %d", session && session->RebuildSerial() != state.builtRequest ? "asked" : "no",
                edit.PhysicsPreviewPlaying() ? "playing" : "still", static_cast<int>(edit.PhysicsModeNow()));
    line += Fmt(" | transport %s, clip %d | level %u", app.Playback().IsPaused() ? "paused" : "playing",
                app.Playback().ActiveSequence(), state.lodPreview);
    // The element map by its serial, which mapping and clearing both move.
    if (const edit::DrawnFile* drawn = state.drawn.get())
        line += Fmt(" | maps: %zu vertices in %zu, %zu nodes, elements %u", CountOf(drawn->Vertices()),
                    drawn->Vertices().size(), drawn->NodeHandles().size(), drawn->ElementsSerial());
    // In the document's own scene: between frames the service's active scene
    // need not be it, which is the one `FocusActor` looks in.
    const renderer::model::Actor* actor =
        app.Service().SceneAt(app.Documents().ActiveScene()).Actors().Find(state.focusActor);
    if (!actor)
        return line + " | no actor";
    const std::string clock = actor->globalClockMs ? Fmt("%d", *actor->globalClockMs) : std::string("free");
    line += Fmt(" | rest %d, cloth held %d, bodies held %u | clock %s%s, clip %d at %.3f, loops %d", actor->restPose,
                actor->holdClothDeform, static_cast<unsigned>(actor->pausedNativeStages), clock.c_str(),
                actor->globalClockHoldsEnd ? " (end)" : "", actor->animation.ActiveSequenceIndex(),
                static_cast<double>(actor->animation.TimeMs()), actor->ignoreNonLooping);
    line += Fmt(" | lod pin %d | live skin %d | cloth world %d, %zu blasts | aim %d", actor->lodPin,
                app.Service().HasLiveSkin(actor->handle), actor->hostClothWorld.set,
                actor->hostClothWorld.blasts.size(), actor->aimTarget.has_value());
    line += Fmt(" | pose %zu %016llx | deforms %zu %016llx", actor->hostOverrides.size(),
                static_cast<unsigned long long>(PoseHash(*actor)), actor->hostDeforms.size(),
                static_cast<unsigned long long>(DeformHash(*actor)));
    return line;
}

struct Tour {
    ViewerApp& app;
    const std::function<void()>& place;
    std::ofstream& out;

    void Tick() {
        place();
        app.Tick(0.0f);
    }
    /// Ticks until what the last switch started has landed: the app's tasks,
    /// and Simulate's and the Fracture's recordings, which have workers of
    /// their own.
    void Settle() {
        const auto until = std::chrono::steady_clock::now() + kSettleTimeout;
        u64 last = ~0ull;
        i32 quiet = 0;
        while (quiet < kQuietFrames && std::chrono::steady_clock::now() < until) {
            Tick();
            const u64 activity = app.Service().AssetActivityCounter();
            const bool working =
                app.Tasks().Busy() || app.Edit().SimulateRunning() || app.Edit().FractureRecording();
            quiet = (activity == last && !working) ? quiet + 1 : 0;
            last = activity;
        }
    }
    void Line(const std::string& label) {
        out << label << "\t" << Told(app) << "\n";
    }
    /// Into @p to: a frame, a line; settled, a line.
    void Enter(Workspace to, const std::string& label) {
        app.Edit().SetWorkspace(to);
        Tick();
        Line(label + ", first frame");
        Settle();
        Line(label + ", settled");
    }
    void PutUp(WorkshopState::Tool tool) {
        app.Edit().Workshop().tool = tool;
        app.Edit().TouchWorkshop();
    }
};

const char* KeyOf(u32 w) {
    return WorkspaceKey(static_cast<Workspace>(w));
}

} // namespace

i32 RunWorkspaceTour(ViewerApp& app, const UiShotOptions& options, const std::function<void()>& place) {
    edit::EditSession* session = app.Edit().Session();
    if (!session) {
        std::fprintf(stderr, "[tour] '%s' leaves no edit session\n", options.panel.c_str());
        return 2;
    }
    std::ofstream out(options.tour, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::fprintf(stderr, "[tour] cannot write %s\n", io::PathToUtf8(options.tour).c_str());
        return 2;
    }
    // A switch that saves a setting saves it into a copy beside the tour,
    // never into the file every run starts from.
    {
        std::filesystem::path copy = options.tour;
        copy += ".ini";
        std::error_code ec;
        std::filesystem::remove(copy, ec);
        if (std::filesystem::exists(SettingsIniPath(), ec))
            std::filesystem::copy_file(SettingsIniPath(), copy, ec);
        SetSettingsIniPathOverride(copy);
    }
    Tour tour{app, place, out};

    // The transport at a fixed time in a fixed clip: a third of the way into
    // the model's first animation, for the timeline and the pose strips alike.
    const wem::Document& document = session->Document();
    u32 clip = ~0u;
    for (u32 c = 0; c < document.clips.size() && clip == ~0u; ++c)
        if (document.clips[c].model == session->ModelIndex())
            clip = c;
    const u32 ms = clip < document.clips.size() ? wem::ClipMs(document.clips[clip]) / 3 : 0u;
    out << "# " << options.panel << ": clip " << (clip == ~0u ? -1 : static_cast<i64>(clip)) << " at " << ms
        << " ms\n";
    if (clip != ~0u) {
        app.Edit().SetWorkspace(Workspace::Animations);
        tour.Settle();
        app.Edit().SetTimelineClip(clip);
        app.Edit().SeekTimeline(ms);
    }
    app.Edit().SetWorkspace(Workspace::Preview);
    tour.Settle();
    tour.Line("start");

    // Every ordered pair.
    for (u32 a = 0; a < kWorkspaceCount; ++a)
        for (u32 b = 0; b < kWorkspaceCount; ++b) {
            if (a == b)
                continue;
            const std::string pair = std::string(KeyOf(a)) + " > " + KeyOf(b);
            app.Edit().SetWorkspace(static_cast<Workspace>(a));
            tour.Tick();
            tour.Line(pair + ": " + KeyOf(a) + ", first frame");
            tour.Enter(static_cast<Workspace>(b), pair + ": " + KeyOf(b));
        }

    // The Workshop's tools, each put up in turn, the next taking it down.
    tour.Enter(Workspace::Preview, "workshop: preview");
    tour.PutUp(WorkshopState::Tool::AnimTransfer);
    tour.Enter(Workspace::Workshop, "workshop: entered");
    for (u32 t = 0; t <= static_cast<u32>(WorkshopState::Tool::ReduceBones); ++t) {
        tour.PutUp(static_cast<WorkshopState::Tool>(t));
        tour.Tick();
        tour.Line(Fmt("workshop: tool %u up, first frame", t));
        tour.Settle();
        tour.Line(Fmt("workshop: tool %u up, settled", t));
    }
    tour.PutUp(WorkshopState::Tool::AnimTransfer);
    tour.Enter(Workspace::Preview, "workshop: left");

    // Skin's pose strip off Rest, and left so.
    for (const Workspace to : {Workspace::Preview, Workspace::Animations}) {
        tour.Enter(Workspace::Skin, "skin posed: skin");
        if (clip != ~0u) {
            edit::PoseStripState& strip = session->PoseStrip();
            edit::SetTestPose(strip, true);
            strip.rest = false;
            strip.clip = clip;
            strip.ms = ms;
            strip.playing = false;
        }
        tour.Tick();
        tour.Line("skin posed: strip off rest, first frame");
        tour.Settle();
        tour.Line("skin posed: strip off rest, settled");
        tour.Enter(to, std::string("skin posed: left for ") + WorkspaceKey(to));
    }

    // The Mesh bar posed, and left so.
    tour.Enter(Workspace::Mesh, "mesh posed: mesh");
    if (clip != ~0u) {
        edit::MeshPose& pose = session->State<edit::MeshPose>();
        pose.rest = false;
        pose.clip = clip;
        pose.ms = ms;
    }
    tour.Tick();
    tour.Line("mesh posed: bar posed, first frame");
    tour.Settle();
    tour.Line("mesh posed: bar posed, settled");
    tour.Enter(Workspace::Preview, "mesh posed: left for preview");
    session->State<edit::MeshPose>() = edit::MeshPose{};

    // Reposing open, and left so.
    tour.Enter(Workspace::Nodes, "repose: nodes");
    app.Edit().SetReposeOpen(true);
    tour.Tick();
    tour.Line("repose: open, first frame");
    tour.Settle();
    tour.Line("repose: open, settled");
    tour.Enter(Workspace::Animations, "repose: left for animations");
    tour.Enter(Workspace::Nodes, "repose: back");
    app.Edit().SetReposeOpen(false);
    tour.Settle();

    // Physics left with its Test playing, and with Simulate on, for every
    // workspace it can be left for.
    for (const edit::PhysicsMode mode : {edit::PhysicsMode::Test, edit::PhysicsMode::Simulate}) {
        const char* name = mode == edit::PhysicsMode::Test ? "test playing" : "simulate on";
        for (u32 w = 0; w < kWorkspaceCount; ++w) {
            if (static_cast<Workspace>(w) == Workspace::Physics)
                continue;
            tour.Enter(Workspace::Physics, std::string("physics ") + name + ": physics");
            app.Edit().SetPhysicsMode(mode);
            if (mode == edit::PhysicsMode::Test)
                app.Edit().SetPhysicsPreview(true);
            tour.Tick();
            tour.Line(std::string("physics ") + name + ": set");
            tour.Enter(static_cast<Workspace>(w), std::string("physics ") + name + ": left for " + KeyOf(w));
        }
        tour.Enter(Workspace::Physics, std::string("physics ") + name + ": back");
        app.Edit().SetPhysicsMode(edit::PhysicsMode::Rig);
        tour.Settle();
    }
    tour.Enter(Workspace::Preview, "end");
    std::printf("[tour] %s -> %s\n", options.panel.c_str(), io::PathToUtf8(options.tour).c_str());
    return 0;
}

} // namespace whiteout::flakes
