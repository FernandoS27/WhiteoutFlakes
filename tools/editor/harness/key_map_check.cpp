#include "harness/key_map_check.h"

#include "app/viewer_app.h"
#include "documents/document.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/repose_state.h"
#include "documents/workshop_state.h"
#include "documents/workspace.h"
#include "edit/anim_sample.h"
#include "edit/edit_document.h"
#include "edit/edit_journal.h"
#include "edit/edit_session.h"
#include "edit/edit_step.h"
#include "edit/effect_view.h"
#include "edit/element_selection.h"
#include "edit/index_selection.h"
#include "edit/node_view.h"
#include "edit/normals_state.h"
#include "edit/physics_edits.h"
#include "edit/physics_mode.h"
#include "edit/physics_select.h"
#include "edit/skin_state.h"
#include "edit/timeline_state.h"
#include "edit/transform_options.h"
#include "edit/uv_edit.h"
#include "edit/uv_state.h"
#include "edit/viewport_profile.h"
#include "harness/ui_shot.h"
#include "ini_file.h"
#include "io/load_task.h"
#include "settings_ini.h"
#include "renderer/camera.h"
#include "renderer/render_service.h"
#include "ui/hotkeys.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>
#include <imgui_internal.h> // the window list, the popups, the active widget

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace whiteout::flakes {

namespace {

using hotkeys::Hotkey;

/// What a run that has to be picked up again exits with.
constexpr i32 kResume = 4;
/// Frames with no asset activity and no task that end a key's settle: few,
/// since a key's work is small next to opening the panel.
constexpr i32 kQuietFrames = 3;
constexpr auto kKeyTimeout = std::chrono::seconds(120);
constexpr u64 kFnvBasis = 0xcbf29ce484222325ull;

u64 Fnv(u64 h, const void* data, usize size) {
    const auto* p = static_cast<const unsigned char*>(data);
    for (usize i = 0; i < size; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

std::string Hex(u64 v) {
    char text[24];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(v));
    return text;
}

template <class... A>
std::string Fmt(const char* format, A... args) {
    char text[256];
    std::snprintf(text, sizeof text, format, args...);
    return text;
}

/// What Dear ImGui drew last frame: its vertices, indices and clipping, and
/// not the textures it drew with, whose handles are the device's.
u64 DrawnUi() {
    u64 h = kFnvBasis;
    const ImDrawData* data = ImGui::GetDrawData();
    if (!data)
        return h;
    for (const ImDrawList* list : data->CmdLists) {
        h = Fnv(h, list->VtxBuffer.Data, static_cast<usize>(list->VtxBuffer.Size) * sizeof(ImDrawVert));
        h = Fnv(h, list->IdxBuffer.Data, static_cast<usize>(list->IdxBuffer.Size) * sizeof(ImDrawIdx));
        for (const ImDrawCmd& cmd : list->CmdBuffer) {
            h = Fnv(h, &cmd.ClipRect, sizeof cmd.ClipRect);
            h = Fnv(h, &cmd.ElemCount, sizeof cmd.ElemCount);
            h = Fnv(h, &cmd.IdxOffset, sizeof cmd.IdxOffset);
            h = Fnv(h, &cmd.VtxOffset, sizeof cmd.VtxOffset);
        }
    }
    return h;
}

/// The windows and popups up, by name, tooltips and child windows aside.
std::string OpenWindows() {
    std::vector<std::string> names;
    for (const ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
        if (!window->Active || window->Hidden ||
            (window->Flags & (ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Tooltip)) != 0)
            continue;
        names.emplace_back(window->Name);
    }
    std::sort(names.begin(), names.end());
    std::string out;
    for (const std::string& name : names)
        out += (out.empty() ? "" : " | ") + name;
    return out;
}

std::vector<std::string> Split(const std::string& list) {
    std::vector<std::string> out;
    for (usize at = 0; at < list.size();) {
        const usize bar = list.find(" | ", at);
        out.push_back(list.substr(at, bar == std::string::npos ? std::string::npos : bar - at));
        at = bar == std::string::npos ? list.size() : bar + 3;
    }
    return out;
}

/// Two window lists as what opened (`+`) and what closed (`-`).
std::string Opened(const std::string& before, const std::string& after) {
    const std::vector<std::string> was = Split(before);
    const std::vector<std::string> now = Split(after);
    std::string out;
    for (const std::string& name : now)
        if (std::find(was.begin(), was.end(), name) == was.end())
            out += (out.empty() ? "+" : ", +") + name;
    for (const std::string& name : was)
        if (std::find(now.begin(), now.end(), name) == now.end())
            out += (out.empty() ? "-" : ", -") + name;
    return out;
}

std::string CameraOf(ViewerApp& app) {
    const renderer::Camera& camera = ViewCameraForShot(app);
    const Vector3f target = camera.GetTarget();
    const std::optional<i32> preset = app.Playback().ActiveCameraPreset();
    return Fmt("at %.3f %.3f %.3f, %.3f away, yaw %.4f, pitch %.4f, mode %d, preset %d", static_cast<double>(target.x),
               static_cast<double>(target.y), static_cast<double>(target.z), static_cast<double>(camera.GetDistance()),
               static_cast<double>(camera.GetYaw()), static_cast<double>(camera.GetPitch()),
               static_cast<int>(camera.GetMode()), preset ? *preset : -1);
}

/// Each workspace's view rows as the settings file would hold them.
std::string ViewsOf(ViewerApp& app) {
    ini::IniMap file;
    edit::SaveViewport(file, app.Views());
    u64 h = kFnvBasis;
    for (const auto& [key, value] : file.values) {
        h = Fnv(h, key.data(), key.size());
        h = Fnv(h, value.data(), value.size());
    }
    return Hex(h);
}

std::string EntryOf(const edit::EditSession& session, usize index) {
    const edit::JournalEntry* entry = session.Journal().At(index);
    std::string text = !entry                                               ? std::string("?")
                       : std::holds_alternative<edit::SelectionStep>(*entry) ? std::string("selection")
                       : Fmt("edit %zu", std::get<edit::EditStep>(*entry).kind.index());
    if (const std::string& group = session.JournalLabelAt(index); !group.empty())
        text += " (" + group + ")";
    return text;
}

/// One state of the viewer as the map compares it: named fields, each a
/// string. Two snapshots are equal when every field is.
struct Snapshot {
    std::vector<std::pair<std::string, std::string>> fields;

    void Add(const char* name, std::string value) {
        fields.emplace_back(name, std::move(value));
    }
    bool operator==(const Snapshot&) const = default;
    /// `name: before -> after` for each field that differs, or `nothing`.
    std::string Since(const Snapshot& before) const {
        std::string out;
        for (usize i = 0; i < fields.size(); ++i) {
            const std::string* was = i < before.fields.size() && before.fields[i].first == fields[i].first
                                         ? &before.fields[i].second
                                         : nullptr;
            if (was && *was == fields[i].second)
                continue;
            out += (out.empty() ? "" : "; ") + fields[i].first + ": ";
            if (was && fields[i].first == "windows")
                out += Opened(*was, fields[i].second);
            else
                out += (was ? *was : "?") + " -> " + fields[i].second;
        }
        return out.empty() ? "nothing" : out;
    }
    std::string Text() const {
        std::string out;
        for (const auto& [name, value] : fields)
            out += (out.empty() ? "" : "; ") + name + "=" + value;
        return out;
    }
};

/// @p mark is the journal's cursor in the state: what a key added after it
/// is listed by entry.
Snapshot Snap(ViewerApp& app, usize mark) {
    Snapshot s;
    EditService& edit = app.Edit();
    const DocumentState& state = app.Documents().ActiveState();
    s.Add("workspace", state.mode == ViewerMode::Edit ? WorkspaceKey(state.workspace) : "(viewing)");
    if (state.workshop)
        s.Add("workshop tool", Fmt("%d", static_cast<int>(state.workshop->tool)));
    s.Add("status", edit.Status());
    s.Add("windows", OpenWindows());
    s.Add("typing", ImGui::GetIO().WantTextInput ? "yes" : "no");
    s.Add("camera", CameraOf(app));
    s.Add("transport", Fmt("%s, clip %d", app.Playback().IsPaused() ? "paused" : "playing",
                           app.Playback().ActiveSequence()));
    s.Add("views", ViewsOf(app));
    s.Add("geosets", Fmt("%zu hidden, %zu frozen, %zu see-through", state.hiddenGeosets.size(),
                         state.frozenGeosets.size(), state.seeThroughGeosets.size()));
    s.Add("level preview", Fmt("%u", edit.LodPreview()));
    s.Add("repose", Fmt("%s%s", edit.ReposeOpen() ? "open" : "closed", edit.Repose().comparing ? ", comparing" : ""));
    if (state.workshop) {
        const WorkshopState& ws = *state.workshop;
        s.Add("merge", Fmt("tool %d, group '%s'", static_cast<int>(ws.mergeTool), ws.group.c_str()));
        s.Add("soft", Fmt("choosing %d, painting %d, playing %d", ws.soft.choosing, ws.soft.painting, ws.soft.playing));
        s.Add("fracture", Fmt("picking %d, plane tool %d, blast shown %d, playing %d at %.3f", ws.fracture.picking,
                              ws.fracture.planeTool, ws.fracture.blastShown, ws.fracture.playing,
                              static_cast<double>(ws.fracture.playhead)));
    }
    if (const edit::EditSession* session = edit.Session()) {
        std::string journal = Fmt("%zu of %zu", session->JournalCursor(), session->JournalSize());
        for (usize i = mark; i < session->JournalCursor(); ++i)
            journal += (i == mark ? ": " : ", ") + EntryOf(*session, i);
        s.Add("journal", journal);
        s.Add("live", session->HasLive() ? "yes" : "no");
        s.Add("level", Fmt("%d", static_cast<int>(session->Level())));
        const edit::TransformOptions& gizmo = session->Gizmo();
        s.Add("gizmo", Fmt("tool %d, space %d, auto IK %d/%d, mirror drag %d, chain %u, rigging %d",
                           static_cast<int>(gizmo.tool), static_cast<int>(gizmo.space), gizmo.autoIk,
                           gizmo.reposeAutoIk, gizmo.mirrorDrag, gizmo.chainLength, gizmo.rigging));
        const edit::NodeViewOptions& view = session->View();
        s.Add("nodes", Fmt("%zu picked (primary %u), %zu hidden, %zu frozen, isolate %d, depth %d",
                           session->Selection().Count(), session->Selection().Primary(), view.hidden.Count(),
                           view.frozen.Count(), view.isolateFocus, static_cast<int>(view.depth)));
        const auto [elements, inMeshes] = session->ElementPicks().CountAt(session->Level());
        s.Add("elements", Fmt("%zu in %u meshes, %zu meshes picked", elements, inMeshes, session->MeshPicks().Count()));
        const edit::UvViewOptions& uv = session->UvView();
        s.Add("uv", Fmt("level %d, mesh level %d, auto %d, tool %d, %s", static_cast<int>(uv.level), uv.meshLevel,
                        uv.autoLevel, static_cast<int>(uv.tool),
                        session->UvPicks().EmptyAt(uv.level) ? "none picked" : "some picked"));
        const auto& normals = const_cast<edit::EditSession*>(session)->State<edit::NormalsViewOptions>();
        s.Add("normals", Fmt("auto %d, tool %d", normals.autoLevel, static_cast<int>(normals.tool)));
        const edit::SkinToolState& skin = session->SkinTools();
        s.Add("skin", Fmt("tool %d, move %d, picks %d, radius %.3f, strength %.3f, bone %u, %zu vertices",
                          static_cast<int>(skin.tool), skin.move, static_cast<int>(session->SkinView().mode),
                          static_cast<double>(skin.brush.radiusPixels), static_cast<double>(skin.brush.strength),
                          session->PrimaryBone(), session->SkinPicks().VertexCount()));
        const edit::PhysicsViewOptions& physics = session->PhysicsView();
        s.Add("physics",
              Fmt("mode %d, test %s, filter %d, step %d, brush %d, symmetric %d, faces %d, by bone %d, fit %d, "
                  "from bodies %d, %zu picked",
                  static_cast<int>(edit.PhysicsModeNow()), edit.PhysicsPreviewPlaying() ? "playing" : "still",
                  static_cast<int>(physics.filter), physics.clothStep ? static_cast<int>(*physics.clothStep) : -1,
                  static_cast<int>(physics.brush), physics.symmetric, physics.chooseFaces, physics.byBone,
                  physics.fitOnClick, physics.fromBodies, session->PhysicsPicks().items.size()));
        const edit::EffectViewOptions& effects = session->EffectView();
        s.Add("effects", Fmt("tool %u, speed %u", static_cast<unsigned>(effects.tool),
                             static_cast<unsigned>(effects.speed)));
        const edit::PoseTime at = edit.PlayheadTime();
        s.Add("timeline", Fmt("%s, clip %u at %u ms, stepped %d", edit.TimelinePlaying() ? "playing" : "still",
                              at.clip, at.ms, session->Timeline().stepped));
    }
    s.Add("ui", Hex(DrawnUi()));
    return s;
}

/// What a key may change that the journal does not put back, as the state
/// had it.
struct Kept {
    Workspace workspace = Workspace::Preview;
    bool paused = true;
    std::optional<i32> preset;
    renderer::Camera camera;
    edit::ViewportStates views;
    bool reposeOpen = false;
    /// The Workshop's fields the keys write (HandleShortcuts).
    struct Workshop {
        WorkshopState::Tool tool{};
        edit::TransformTool mergeTool{};
        std::string group;
        bool choosing = false;
        bool painting = false;
        bool softPlaying = false;
        bool picking = false;
        u8 planeTool = 0;
        bool blastShown = false;
        bool playing = false;
        f32 playhead = 0.0f;
    };
    std::optional<Workshop> workshop;
    // The session's, when there is one.
    bool session = false;
    bool live = false;
    edit::MeshLevel level{};
    u32 primaryBone = 0;
    edit::PhysicsMode physicsMode{};
    bool physicsTest = false;
    bool timeline = false;
    edit::TransformOptions gizmo;
    edit::NodeViewOptions view;
    edit::UvViewOptions uv;
    edit::NormalsViewOptions normals;
    edit::SkinToolState skinTools;
    edit::SkinViewOptions skinView;
    edit::PhysicsViewOptions physics;
    edit::EffectViewOptions effects;
    edit::TimelineState timelineState;
};

Kept Keep(ViewerApp& app) {
    Kept k;
    EditService& edit = app.Edit();
    const DocumentState& state = app.Documents().ActiveState();
    k.workspace = state.workspace;
    if (const WorkshopState* ws = state.workshop.get()) {
        k.workshop = Kept::Workshop{ws->tool,
                                    ws->mergeTool,
                                    ws->group,
                                    ws->soft.choosing,
                                    ws->soft.painting,
                                    ws->soft.playing,
                                    ws->fracture.picking,
                                    ws->fracture.planeTool,
                                    ws->fracture.blastShown,
                                    ws->fracture.playing,
                                    ws->fracture.playhead};
    }
    k.paused = app.Playback().IsPaused();
    k.preset = app.Playback().ActiveCameraPreset();
    k.camera = ViewCameraForShot(app);
    k.views = app.Views();
    k.reposeOpen = edit.ReposeOpen();
    if (edit::EditSession* session = edit.Session()) {
        k.session = true;
        k.live = session->HasLive();
        k.level = session->Level();
        k.primaryBone = session->PrimaryBone();
        k.physicsMode = edit.PhysicsModeNow();
        k.physicsTest = edit.PhysicsPreviewPlaying();
        k.timeline = edit.TimelinePlaying();
        k.gizmo = session->Gizmo();
        k.view = session->View();
        k.uv = session->UvView();
        k.normals = session->State<edit::NormalsViewOptions>();
        k.skinTools = session->SkinTools();
        k.skinView = session->SkinView();
        k.physics = session->PhysicsView();
        k.effects = session->EffectView();
        k.timelineState = session->Timeline();
    }
    return k;
}

/// The settle of a key: frames until nothing loads and no task runs -- the
/// app's, and Simulate's and the Fracture's recordings, which have workers of
/// their own -- and until the dimming behind a modal has finished fading in
/// or out. That fade follows Dear ImGui's own clock, the wall's, so a frame
/// partway through it is a picture of how fast the machine is.
void SettleKey(ViewerApp& app, const std::function<void()>& place) {
    const auto until = std::chrono::steady_clock::now() + kKeyTimeout;
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    u64 last = ~0ull;
    i32 quiet = 0;
    while (std::chrono::steady_clock::now() < until) {
        place();
        app.Tick(0.0f);
        const u64 activity = app.Service().AssetActivityCounter();
        const bool fading = g.DimBgRatio > 0.0f && g.DimBgRatio < 1.0f;
        const bool working = app.Tasks().Busy() || app.Edit().SimulateRunning() || app.Edit().FractureRecording();
        quiet = (activity == last && !working && !fading) ? quiet + 1 : 0;
        last = activity;
        if (quiet >= kQuietFrames)
            break;
    }
}

/// Everything a key may have changed, put back as @p kept has it, and the
/// journal back at @p mark.
void PutBack(ViewerApp& app, const Kept& kept, usize mark, bool grouped, const std::function<void()>& place) {
    // A field taking the keyboard, and a popup a key opened.
    if (ImGui::GetIO().WantTextInput || ImGui::GetActiveID() != 0)
        ImGui::ClearActiveID();
    if (!ImGui::GetCurrentContext()->OpenPopupStack.empty())
        ImGui::ClosePopupToLevel(0, false);
    EditService& edit = app.Edit();
    if (edit::EditSession* session = edit.Session()) {
        if (grouped && session->GroupOpen())
            session->AbortGroup();
        while (session->JournalCursor() > mark && session->Undo()) {
        }
        while (session->JournalCursor() < mark && session->Redo()) {
        }
        if (session->HasLive() && !kept.live)
            session->CancelLive();
    }
    const DocumentState& state = app.Documents().ActiveState();
    if (state.workspace != kept.workspace)
        edit.SetWorkspace(kept.workspace);
    if (kept.workshop && state.workshop) {
        const Kept::Workshop& was = *kept.workshop;
        WorkshopState& ws = edit.Workshop();
        const bool retool = ws.tool != was.tool;
        ws.mergeTool = was.mergeTool;
        ws.group = was.group;
        ws.soft.choosing = was.choosing;
        ws.soft.painting = was.painting;
        ws.soft.playing = was.softPlaying;
        ws.fracture.picking = was.picking;
        ws.fracture.planeTool = was.planeTool;
        ws.fracture.blastShown = was.blastShown;
        ws.fracture.playing = was.playing;
        ws.fracture.playhead = was.playhead;
        if (retool) {
            ws.tool = was.tool;
            edit.TouchWorkshop();
        }
    }
    if (edit.ReposeOpen() != kept.reposeOpen)
        edit.SetReposeOpen(kept.reposeOpen);
    if (edit::EditSession* session = edit.Session(); session && kept.session) {
        if (session->Level() != kept.level)
            session->SetLevel(kept.level);
        if (session->PrimaryBone() != kept.primaryBone)
            session->SetPrimaryBone(kept.primaryBone);
        if (edit.PhysicsModeNow() != kept.physicsMode)
            edit.SetPhysicsMode(kept.physicsMode);
        if (edit.PhysicsPreviewPlaying() != kept.physicsTest)
            edit.SetPhysicsPreview(kept.physicsTest);
        if (edit.TimelinePlaying() != kept.timeline) {
            if (kept.timeline)
                edit.PlayTimeline();
            else
                edit.StopTimeline();
        }
        session->Gizmo() = kept.gizmo;
        session->View() = kept.view;
        session->UvView() = kept.uv;
        session->State<edit::NormalsViewOptions>() = kept.normals;
        session->SkinTools() = kept.skinTools;
        session->SkinView() = kept.skinView;
        session->PhysicsView() = kept.physics;
        session->EffectView() = kept.effects;
        session->Timeline() = kept.timelineState;
    }
    if (app.Playback().IsPaused() != kept.paused)
        app.Playback().SetPaused(kept.paused);
    if (app.Playback().ActiveCameraPreset() != kept.preset)
        app.Playback().ActivateCameraPreset(kept.preset);
    ViewCameraForShot(app) = kept.camera;
    app.Views() = kept.views;
    SettleKey(app, place);
}

/// One frame with @p press: a key event down for it, so the frame reads as
/// one with a key in it -- which is what journals a selection a key made --
/// and up after.
void Frame(ViewerApp& app, const std::function<void()>& place, ImGuiKey press) {
    ImGuiIO& io = ImGui::GetIO();
    if (press != ImGuiKey_None)
        io.AddKeyEvent(press, true);
    place();
    app.Tick(0.0f);
    if (press != ImGuiKey_None)
        io.AddKeyEvent(press, false);
}

/// The keys that leave the program and are written down unpressed: a native
/// file picker would hold a hidden run for good, and Save writes the model.
constexpr Hotkey kNotPressed[] = {Hotkey::Open, Hotkey::Save, Hotkey::SaveAs};

/// A key that changes a setting has it saved at the frame's end: into a copy
/// beside @p out, never into the file every run starts from. Read from that
/// copy too, so what is read later is what startup read.
void SettingsBeside(const std::filesystem::path& out) {
    std::filesystem::path copy = out;
    copy += ".ini";
    std::error_code ec;
    std::filesystem::remove(copy, ec);
    if (std::filesystem::exists(SettingsIniPath(), ec))
        std::filesystem::copy_file(SettingsIniPath(), copy, ec);
    SetSettingsIniPathOverride(copy);
}

/// The raw keys some code reads for itself, past the hotkey table.
struct RawKey {
    const char* name;
    ImGuiKey key;
};
constexpr RawKey kRawKeys[] = {{"raw Escape", ImGuiKey_Escape}, {"raw Space", ImGuiKey_Space}};

} // namespace

i32 RunKeyMap(ViewerApp& app, const UiShotOptions& options, const std::function<void()>& place) {
    if (!app.Edit().Session()) {
        std::fprintf(stderr, "[keymap] '%s' leaves no edit session\n", options.panel.c_str());
        return 2;
    }
    SettingsBeside(options.keyMap);
    if (!options.keyMapWorkspace.empty()) {
        const std::optional<Workspace> workspace = WorkspaceFromKey(options.keyMapWorkspace);
        if (!workspace) {
            std::fprintf(stderr, "[keymap] no workspace '%s'\n", options.keyMapWorkspace.c_str());
            return 2;
        }
        app.Edit().SetWorkspace(*workspace);
    }
    // A settle of its own, so the state is taken as a key's settle leaves it.
    SettleKey(app, place);
    const usize mark = app.Edit().Session()->JournalCursor();
    const Snapshot state = Snap(app, mark);
    const Kept kept = Keep(app);

    const std::span<const hotkeys::Command> commands = hotkeys::Commands();
    const i32 count = static_cast<i32>(commands.size() + std::size(kRawKeys));
    const std::string header = "# " + options.panel + ": " + state.Text();
    const i32 from = std::clamp(options.keyMapFrom, 0, count);
    if (from > 0) {
        // Picked up again: the state has to be the one the file began in.
        std::ifstream begun(options.keyMap, std::ios::binary);
        std::string first;
        std::getline(begun, first);
        if (!first.empty() && first.back() == '\r')
            first.pop_back();
        if (first != header) {
            std::fprintf(stderr, "[keymap] '%s' did not come back the same:\n  was %s\n  now %s\n",
                         options.panel.c_str(), first.c_str(), header.c_str());
            return 3;
        }
    }
    std::ofstream out(options.keyMap, from > 0 ? std::ios::binary | std::ios::app : std::ios::binary | std::ios::trunc);
    if (!out) {
        std::fprintf(stderr, "[keymap] cannot write %s\n", io::PathToUtf8(options.keyMap).c_str());
        return 3;
    }
    if (from == 0)
        out << header << "\n";

    // A neutral key: down through the frame a command runs in, as the real
    // key would be, and bound to nothing.
    constexpr ImGuiKey kNeutral = ImGuiKey_F24;
    for (i32 i = from; i < count; ++i) {
        const Snapshot before = Snap(app, mark);
        if (before != state) {
            out.flush();
            std::printf("[keymap] resume %d: %s\n", i, before.Since(state).c_str());
            return kResume;
        }
        edit::EditSession* session = app.Edit().Session();
        const bool raw = i >= static_cast<i32>(commands.size());
        const hotkeys::Command* command = raw ? nullptr : &commands[static_cast<usize>(i)];
        // A row's edits are one group, undone and dropped after it, so that
        // no redo is left behind to show on the ribbon -- unless a gesture is
        // open, which a group would apply, or the key is Undo or Redo.
        const bool grouped = session && !session->HasLive() && !session->GroupOpen() && !session->HoldsSelection() &&
                             !(command && (command->id == Hotkey::Undo || command->id == Hotkey::Redo));
        if (grouped)
            session->BeginGroup("key map");
        if (command && std::find(std::begin(kNotPressed), std::end(kNotPressed), command->id) != std::end(kNotPressed)) {
            out << command->name << "\tnot pressed: it leaves the program\n";
        } else if (raw) {
            const RawKey& key = kRawKeys[static_cast<usize>(i) - commands.size()];
            Frame(app, place, key.key);
            SettleKey(app, place);
            out << key.name << "\t" << Snap(app, mark).Since(before) << "\n";
        } else if (command->held) {
            hotkeys::Hold(command->id, true);
            Frame(app, place, ImGuiKey_None);
            out << command->name << " down\t" << Snap(app, mark).Since(before) << "\n";
            const Snapshot down = Snap(app, mark);
            hotkeys::Hold(command->id, false);
            Frame(app, place, ImGuiKey_None);
            SettleKey(app, place);
            out << command->name << " up\t" << Snap(app, mark).Since(down) << "\n";
        } else {
            hotkeys::Trigger(command->id);
            Frame(app, place, kNeutral);
            SettleKey(app, place);
            out << command->name << "\t" << Snap(app, mark).Since(before) << "\n";
        }
        PutBack(app, kept, mark, grouped, place);
    }
    std::printf("[keymap] %s: %d key(s) -> %s\n", options.panel.c_str(), count - from,
                io::PathToUtf8(options.keyMap).c_str());
    return 0;
}

} // namespace whiteout::flakes
