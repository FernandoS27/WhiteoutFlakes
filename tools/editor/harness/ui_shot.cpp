#include "harness/ui_shot.h"

#include "edit/edit_document.h"
#include "edit/work_time.h"
#include "harness/key_map_check.h"
#include "harness/shots/shot_host.h"
#include "harness/shots/shot_table.h"
#include "harness/shots/shots_nodes.h"
#include "harness/shots/shots_physics.h"
#include "harness/shots/shots_skin.h"
#include "harness/workspace_tour_check.h"
#include "io/load_task.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "app/platform_window.h"
#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "imgui_theme.h"
#include "ui/viewer_ui.h"
#include "whiteout/flakes/util/path_utf8.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/color_theme.h"
#include "ui/hotkeys.h"
#include "ui/language_packs.h"
#include "ui/mouse_setup.h"
#include "ui/ui_layout.h"

#include "gfx/gfx.h"

#include <whiteout/textures/png/writer.h>
#include <whiteout/textures/texture.h>

#include <imgui.h>
#include <imgui_internal.h> // the context's window list

#include <cfloat>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

// Consecutive frames with no asset activity and no running task before the
// capture. ImGui's auto-resizing popups need a few frames of their own too.
constexpr i32 kQuietFrames = 30;
constexpr auto kSettleTimeout = std::chrono::seconds(180);

} // namespace

namespace {

/// `shift+e`, `i`, `4`, `escape` -> one ImGui key and its modifiers. Returns
/// false for a spelling this harness does not know, which is an operator error
/// worth failing on rather than shooting the unchanged panel.
bool ParseShotKey(std::string_view spec, ImGuiKey* key, ImGuiKey* mods, usize* modCount) {
    *modCount = 0;
    for (;;) {
        const usize plus = spec.find('+');
        if (plus == std::string_view::npos)
            break;
        const std::string_view name = spec.substr(0, plus);
        if (name == "shift")
            mods[(*modCount)++] = ImGuiMod_Shift;
        else if (name == "ctrl")
            mods[(*modCount)++] = ImGuiMod_Ctrl;
        else if (name == "alt")
            mods[(*modCount)++] = ImGuiMod_Alt;
        else if (name == "super") // the Mac's Command key: Dear ImGui swaps it with Ctrl there
            mods[(*modCount)++] = ImGuiMod_Super;
        else
            return false;
        spec = spec.substr(plus + 1);
    }
    if (spec.size() == 1 && spec[0] >= 'a' && spec[0] <= 'z') {
        *key = static_cast<ImGuiKey>(ImGuiKey_A + (spec[0] - 'a'));
        return true;
    }
    if (spec.size() == 1 && spec[0] >= '0' && spec[0] <= '9') {
        *key = static_cast<ImGuiKey>(ImGuiKey_0 + (spec[0] - '0'));
        return true;
    }
    // A bare modifier, or several: what `--ui-shot-hold` spells.
    if (spec.empty()) {
        *key = ImGuiKey_None;
        return *modCount != 0;
    }
    static const std::pair<std::string_view, ImGuiKey> kNamed[] = {
        {"escape", ImGuiKey_Escape}, {"enter", ImGuiKey_Enter},
        {"backspace", ImGuiKey_Backspace}, {"delete", ImGuiKey_Delete},
        {"tab", ImGuiKey_Tab}, {"space", ImGuiKey_Space},
        {"f1", ImGuiKey_F1}, {"f2", ImGuiKey_F2},
        {"slash", ImGuiKey_Slash}, {"home", ImGuiKey_Home},
        {"end", ImGuiKey_End}, {"insert", ImGuiKey_Insert},
        {"pageup", ImGuiKey_PageUp}, {"pagedown", ImGuiKey_PageDown},
        {"up", ImGuiKey_UpArrow}, {"down", ImGuiKey_DownArrow},
        {"left", ImGuiKey_LeftArrow}, {"right", ImGuiKey_RightArrow},
        {"[", ImGuiKey_LeftBracket}, {"]", ImGuiKey_RightBracket},
        {"=", ImGuiKey_Equal}, {"-", ImGuiKey_Minus},
    };
    for (const auto& [name, named] : kNamed)
        if (spec == name) {
            *key = named;
            return true;
        }
    return false;
}

/// @p text inside a JSON string: a window's name is whatever its caller typed.
std::string JsonText(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == '"' || c == '\\')
            out += '\\';
        if (static_cast<unsigned char>(c) >= 0x20)
            out += c;
    }
    return out;
}

/// `--ui-shot-rects`: the 3D view and every window of the frame just drawn, in
/// the order they are painted, so the last one that holds a point is the one
/// seen there. A window keeps its ImGui name: the part after `###` is its id
/// in every language.
bool WriteWindowRects(const ViewerApp& app, const std::filesystem::path& out, i32 width, i32 height) {
    const ui::Rect view = ui::ViewportRect(app);
    char line[256];
    std::snprintf(line, sizeof(line), "{\"size\":[%d,%d],\"view\":[%.0f,%.0f,%.0f,%.0f],\"windows\":[", width, height,
                  static_cast<double>(view.min.x), static_cast<double>(view.min.y),
                  static_cast<double>(view.max.x - view.min.x), static_cast<double>(view.max.y - view.min.y));
    std::string json = line;
    bool first = true;
    for (const ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
        if (!window->Active || window->Hidden)
            continue;
        const auto has = [window](ImGuiWindowFlags flag) { return (window->Flags & flag) != 0 ? "true" : "false"; };
        std::snprintf(line, sizeof(line),
                      "\",\"rect\":[%.0f,%.0f,%.0f,%.0f],\"popup\":%s,\"menu\":%s,\"tooltip\":%s,\"child\":%s}",
                      static_cast<double>(window->Pos.x), static_cast<double>(window->Pos.y),
                      static_cast<double>(window->Size.x), static_cast<double>(window->Size.y),
                      has(ImGuiWindowFlags_Popup), has(ImGuiWindowFlags_ChildMenu), has(ImGuiWindowFlags_Tooltip),
                      has(ImGuiWindowFlags_ChildWindow));
        json += first ? "\n{\"name\":\"" : ",\n{\"name\":\"";
        json += JsonText(window->Name);
        json += line;
        first = false;
    }
    json += "\n]}\n";
    std::error_code ec;
    if (!out.parent_path().empty())
        std::filesystem::create_directories(out.parent_path(), ec);
    std::ofstream file(out, std::ios::binary);
    return file && file.write(json.data(), static_cast<std::streamsize>(json.size()));
}

/// The frame the next tick builds, captured and written to @p out as a PNG.
/// @p place posts the pointer first, as every tick of the harness does. 0, or
/// 3 when the capture or the write fails.
i32 CaptureTo(ViewerApp& app, const std::function<void()>& place, const std::filesystem::path& out, i32* width,
              i32* height) {
    auto& pipeline = app.Service().Pipeline();
    pipeline.EnableFrameCapture(true);
    place();
    app.Tick(0.0f);
    if (auto* dev = pipeline.Gfx())
        dev->WaitIdle();
    std::vector<u8> rgba;
    i32 w = 0;
    i32 h = 0;
    // Download before disabling: turning capture off frees the ring.
    const i32 slot = pipeline.LastCapturedSlot();
    const bool captured = slot >= 0 && pipeline.DownloadCaptureSlot(slot, rgba, w, h);
    pipeline.EnableFrameCapture(false);
    if (!captured || w <= 0 || h <= 0 || rgba.size() < static_cast<usize>(w) * static_cast<usize>(h) * 4u) {
        std::fprintf(stderr, "[uishot] frame capture failed\n");
        return 3;
    }

    namespace tx = whiteout::textures;
    auto image = tx::Texture::create2D(tx::PixelFormat::RGBA8, static_cast<u32>(w), static_cast<u32>(h), 1);
    auto pixels = image.mipData(0);
    std::memcpy(pixels.data(), rgba.data(), pixels.size());
    // The capture's alpha is the scene target's, not coverage.
    for (usize a = 3; a < pixels.size(); a += 4)
        pixels[a] = 0xFF;
    tx::png::Writer writer;
    const std::vector<u8> png = writer.write(image);
    std::error_code ec;
    if (!out.parent_path().empty())
        std::filesystem::create_directories(out.parent_path(), ec);
    std::ofstream file(out, std::ios::binary);
    if (png.empty() || !file ||
        !file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()))) {
        std::fprintf(stderr, "[uishot] cannot write %s\n", io::PathToUtf8(out).c_str());
        return 3;
    }
    *width = w;
    *height = h;
    return 0;
}

/// One line of `--ui-shot-steps`: its cost in the use case's count, if any,
/// its verb and the words after it.
struct ShotStep {
    char cost = 0;
    bool now = false; // The next one does not wait for what this one set going.
    std::string verb;
    std::vector<std::string> args;
    std::string line;
};

bool ReadShotSteps(const std::filesystem::path& path, std::vector<ShotStep>& out) {
    std::ifstream file(path);
    if (!file)
        return false;
    for (std::string line; std::getline(file, line);) {
        if (const usize hash = line.find('#'); hash != std::string::npos)
            line.resize(hash);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
            line.pop_back();
        std::istringstream words(line);
        std::string word;
        if (!(words >> word))
            continue;
        ShotStep step;
        step.line = line.substr(line.find_first_not_of(" \t"));
        if (word == "K" || word == "C" || word == "T") {
            step.cost = word[0];
            if (!(words >> word))
                return false;
        }
        if (word == "now") {
            step.now = true;
            if (!(words >> word))
                return false;
        }
        step.verb = word;
        while (words >> word)
            step.args.push_back(word);
        out.push_back(std::move(step));
    }
    return true;
}

} // namespace

i32 RunUiShot(ViewerApp& app, const UiShotOptions& options) {
    // A name no scenario lists is no shot: one mistyped under a workspace's
    // prefix would otherwise take that workspace as it opens.
    if (!shots::IsListedShot(options.panel)) {
        std::fprintf(stderr, "[uishot] no such shot: %s\n", options.panel.c_str());
        return 2;
    }
    // A hover is shot as it settles, not partway through its fade; a text
    // field's caret steady, not on whichever half of its blink the clock says.
    ui::SetMotion(false);
    ImGui::GetIO().ConfigInputTextCursorBlink = false;
    // In the default theme, or the one asked for: never the settings'.
    ui::SetColorTheme(ui::ColorThemeFromKey(options.theme).value_or(ui::ColorTheme::Aurora));
    ui::SetColouredIcons(true);
    app.Window().SetInterfaceTheme(options.interfaceTheme == "light" ? InterfaceTheme::Light : InterfaceTheme::Dark);
    mouse::SetHand(options.hand == "left" ? mouse::Hand::Left : mouse::Hand::Right);
    // What the work took is the machine's, not the picture's.
    edit::PinWorkTimesForShot();
    // Before the panel opens, so the first frame is already in its words.
    if (!options.language.empty())
        i18n::Localizer::instance().setLanguage(options.language);

    if (!app.Ui().OpenPanelForShot(options.panel)) {
        std::fprintf(stderr, "[uishot] panel '%s' is unknown or not available for this model\n",
                     options.panel.c_str());
        return 2;
    }
    // The UI is what is being captured. The document still drives every panel;
    // only its pixels are left out — a cloth solver keeps stepping while paused,
    // and those pixels are not what the shot is for.
    //
    // The Nodes workspace is the exception, and deliberately: its whole claim is
    // that the markers land ON the model, and it pins the actor at its rest pose
    // with the cloth solver off (EDIT_MODE_DESIGN.md §5), so the scene under it
    // is as deterministic as the chrome over it.
    const bool editWorkspace = options.panel.rfind("edit-", 0) == 0;
    app.Playback().SetPaused(true);
    app.SetSceneHiddenForCapture(!editWorkspace && !options.scene);

    // The pointer, posted as an ImGui event before every frame that is about
    // to be built. Every frame rather than once: the backend owns `MousePos`
    // at `NewFrame` and adds nothing of its own only because the window is
    // never focused, which is a fact about the harness and not a promise.
    //
    // It has to be in place well before the capture, because a hover takes two
    // frames to appear: one picks what is under the pointer, the next draws
    // the ring and the plate for it.
    //
    // No pointer asked for is posted TOO, off the edge of the world. The
    // window still sits under wherever the operator's mouse happens to be, and
    // ImGui takes that as a real position — so a shot that said nothing about
    // the pointer was hovering whatever the last human hand left it over. That
    // is a capture that cannot be compared with itself.
    ImVec2 pointer(-FLT_MAX, -FLT_MAX);
    if (options.drag)
        pointer = ImVec2(options.drag->from.x, options.drag->from.y);
    else if (options.pointer)
        pointer = ImVec2(options.pointer->x, options.pointer->y);
    const auto placePointer = [&] { ImGui::GetIO().AddMousePosEvent(pointer.x, pointer.y); };
    // A dialog's worker (the print's Check tab) is no load, but its answer is
    // what the shot is for.
    const auto busy = [&] { return app.Tasks().Busy() || app.Ui().DialogWorking() || app.Explorer().Loading(); };

    auto& service = app.Service();
    const auto deadline = std::chrono::steady_clock::now() + kSettleTimeout;
    u64 lastActivity = ~0ull;
    i32 quiet = 0;
    i32 frames = 0;
    while (quiet < kQuietFrames && std::chrono::steady_clock::now() < deadline) {
        placePointer();
        app.Tick(0.0f);
        const u64 activity = service.AssetActivityCounter();
        quiet = (activity == lastActivity && !busy()) ? quiet + 1 : 0;
        lastActivity = activity;
        ++frames;
    }
    if (quiet < kQuietFrames) {
        std::fprintf(stderr, "[uishot] never settled after %d frame(s)\n", frames);
        return 3;
    }

    // Whatever this panel has to do to a model that is already on the GPU
    // (ViewerUI::EditAfterSettleForShot), and then a second settle for it to
    // take: a live-skin write is quiet at once, but an Apply rebuilds the
    // actor, and its upload takes as long as the first one did.
    if (app.Ui().EditAfterSettleForShot(options.panel)) {
        const auto again = std::chrono::steady_clock::now() + kSettleTimeout;
        lastActivity = ~0ull;
        quiet = 0;
        while (quiet < kQuietFrames && std::chrono::steady_clock::now() < again) {
            placePointer();
            app.Tick(0.0f);
            const u64 activity = service.AssetActivityCounter();
            quiet = (activity == lastActivity && !busy()) ? quiet + 1 : 0;
            lastActivity = activity;
        }
    }

    // A use case walked a step at a time, each settled before the next.
    if (!options.steps.empty()) {
        std::vector<ShotStep> steps;
        if (!ReadShotSteps(options.steps, steps)) {
            std::fprintf(stderr, "[uishot] cannot read steps %s\n", io::PathToUtf8(options.steps).c_str());
            return 2;
        }
        const auto settle = [&] {
            const auto until = std::chrono::steady_clock::now() + kSettleTimeout;
            u64 last = ~0ull;
            i32 still = 0;
            while (still < kQuietFrames && std::chrono::steady_clock::now() < until) {
                placePointer();
                app.Tick(0.0f);
                const u64 activity = service.AssetActivityCounter();
                still = (activity == last && !busy()) ? still + 1 : 0;
                last = activity;
            }
        };
        const auto tick = [&](i32 frames) {
            for (i32 i = 0; i < frames; ++i) {
                placePointer();
                app.Tick(0.0f);
            }
        };
        // The only frames of a walk that take time: what waits a moment after an
        // edit, the model drawn again above all, comes due, and what is held
        // repeats.
        const auto run = [&](f32 seconds) {
            auto last = std::chrono::steady_clock::now();
            const auto until = last + std::chrono::milliseconds(static_cast<i64>(seconds * 1000.0f));
            while (last < until) {
                placePointer();
                const auto now = std::chrono::steady_clock::now();
                app.Tick(std::chrono::duration<f32>(now - last).count());
                last = now;
            }
        };
        // `x,y`, `@bone` (its skin) or `^bone` (its dot): where it stands now.
        const auto at = [&](const std::string& spec, ImVec2* out) {
            if (!spec.empty() && (spec[0] == '@' || spec[0] == '^')) {
                const std::optional<ImVec2> found =
                    shots::PhysicsShots::BoneScreen(app.Ui().Shots(), spec.substr(1), spec[0] == '^');
                if (found)
                    *out = *found;
                return found.has_value();
            }
            f32 x = 0.0f, y = 0.0f;
            if (std::sscanf(spec.c_str(), "%f,%f", &x, &y) != 2)
                return false;
            *out = ImVec2(x, y);
            return true;
        };
        const auto hold = [&](const std::vector<std::string>& args, usize from, bool down) {
            if (args.size() <= from)
                return true;
            ImGuiKey none = ImGuiKey_None, mods[4] = {};
            usize count = 0;
            if (!ParseShotKey(args[from] + "+", &none, mods, &count))
                return false;
            for (usize i = 0; i < count; ++i)
                ImGui::GetIO().AddKeyEvent(mods[i], down);
            return true;
        };
        const auto button = [&](bool down, ImGuiMouseButton which = ImGuiMouseButton_Left) {
            ImGui::GetIO().AddMouseButtonEvent(which, down);
            tick(1);
        };
        u32 counts[3] = {};
        const bool physics = options.panel.rfind("edit-physics", 0) == 0;
        for (usize s = 0; s < steps.size(); ++s) {
            const ShotStep& step = steps[s];
            const auto refuse = [&](const char* why) {
                std::fprintf(stderr, "[uishot] step %zu '%s': %s\n", s + 1, step.line.c_str(), why);
                return 2;
            };
            ImVec2 from(-1.0f, -1.0f), to;
            if (step.verb == "key" && step.args.size() == 1) {
                ImGuiKey key = ImGuiKey_None, mods[4] = {};
                usize count = 0;
                if (!ParseShotKey(step.args[0], &key, mods, &count))
                    return refuse("a key this harness does not spell");
                ImGuiIO& io = ImGui::GetIO();
                for (usize i = 0; i < count; ++i)
                    io.AddKeyEvent(mods[i], true);
                io.AddKeyEvent(key, true);
                // Play is bound to the character, as typed on any layout.
                if (key == ImGuiKey_Slash)
                    io.AddInputCharacter('/');
                tick(1);
                io.AddKeyEvent(key, false);
                for (usize i = 0; i < count; ++i)
                    io.AddKeyEvent(mods[i], false);
            } else if ((step.verb == "click" || step.verb == "dclick") && !step.args.empty()) {
                if (!at(step.args[0], &from))
                    return refuse("no such point");
                if (!hold(step.args, 1, true))
                    return refuse("a modifier this harness does not spell");
                pointer = from;
                tick(2);
                for (int n = 0; n < (step.verb == "dclick" ? 2 : 1); ++n) {
                    button(true);
                    button(false);
                }
                hold(step.args, 1, false);
            } else if ((step.verb == "drag" || step.verb == "mdrag") && step.args.size() >= 2) {
                const ImGuiMouseButton which =
                    step.verb == "mdrag" ? ImGuiMouseButton_Middle : ImGuiMouseButton_Left;
                if (!at(step.args[0], &from) || !at(step.args[1], &to))
                    return refuse("no such point");
                if (!hold(step.args, 2, true))
                    return refuse("a modifier this harness does not spell");
                pointer = from;
                tick(2);
                button(true, which);
                tick(1);
                pointer = to;
                tick(3);
                button(false, which);
                hold(step.args, 2, false);
            } else if (step.verb == "hover" && !step.args.empty()) {
                if (!at(step.args[0], &from))
                    return refuse("no such point");
                if (!hold(step.args, 1, true))
                    return refuse("a modifier this harness does not spell");
                pointer = from;
                tick(2);
                // The walk's last one is still held in its picture.
                if (s + 1 < steps.size())
                    hold(step.args, 1, false);
            } else if (step.verb == "wheel" && step.args.size() >= 2) {
                if (!at(step.args[0], &from))
                    return refuse("no such point");
                if (!hold(step.args, 2, true))
                    return refuse("a modifier this harness does not spell");
                pointer = from;
                tick(2);
                ImGui::GetIO().AddMouseWheelEvent(0.0f, static_cast<f32>(std::atof(step.args[1].c_str())));
                tick(2);
                hold(step.args, 2, false);
            } else if (step.verb == "type" && !step.args.empty()) {
                ImGui::GetIO().AddInputCharactersUTF8(step.line.c_str() + step.line.find(step.args[0]));
                tick(2);
            } else if (step.verb == "run" && step.args.size() == 1) {
                // The Physics Test on by that many seconds, as the clock would run it.
                app.Edit().AdvancePhysicsPreview(static_cast<f32>(std::atof(step.args[0].c_str())));
            } else if (step.verb == "wait" && step.args.size() == 1) {
                run(static_cast<f32>(std::atof(step.args[0].c_str())));
            } else if (step.verb == "press" && step.args.size() >= 2) {
                if (!at(step.args[0], &from))
                    return refuse("no such point");
                if (!hold(step.args, 2, true))
                    return refuse("a modifier this harness does not spell");
                pointer = from;
                tick(2);
                button(true);
                run(static_cast<f32>(std::atof(step.args[1].c_str())));
                button(false);
                hold(step.args, 2, false);
            } else if (step.verb == "hold" && step.args.size() == 2) {
                if (!at(step.args[0], &from) || !at(step.args[1], &to))
                    return refuse("no such point");
                pointer = from;
                tick(2);
                button(true);
                pointer = to;
                tick(3);
            } else if (step.verb == "release" && step.args.empty()) {
                button(false);
                tick(2);
            } else if (step.verb == "command" && step.args.size() == 1) {
                const std::optional<hotkeys::Hotkey> command = hotkeys::Find(step.args[0]);
                if (!command)
                    return refuse("no such command");
                hotkeys::Trigger(*command);
                tick(1);
            } else if (step.verb == "copy" && step.args.size() == 2) {
                std::error_code ec;
                std::filesystem::copy_file(io::FsPathFromUtf8(step.args[0]), io::FsPathFromUtf8(step.args[1]),
                                           std::filesystem::copy_options::overwrite_existing, ec);
                if (ec)
                    return refuse("the copy failed");
            } else if (step.verb == "pack-file" && step.args.size() == 1) {
                SetLanguagePackFileForShot(io::FsPathFromUtf8(step.args[0]));
            } else if (step.verb == "shot" && step.args.size() == 1) {
                i32 w = 0, h = 0;
                if (const i32 failed = CaptureTo(app, placePointer, io::FsPathFromUtf8(step.args[0]), &w, &h))
                    return failed;
            } else {
                return refuse("not a step this harness takes");
            }
            if (step.now)
                tick(3);
            else
                settle();
            if (step.cost != 0)
                ++counts[step.cost == 'K' ? 0 : step.cost == 'C' ? 1 : 2];
            const std::string state = physics ? shots::PhysicsShots::State(app.Ui().Shots()) : std::string();
            char where[48] = "";
            if (from.x >= 0.0f)
                std::snprintf(where, sizeof where, " (at %.0f,%.0f)", static_cast<double>(from.x),
                              static_cast<double>(from.y));
            std::printf("[uishot] step %zu: %s%s%s%s\n", s + 1, step.line.c_str(), where, physics ? " -> " : "",
                        state.c_str());
        }
        std::printf("[uishot] walk: %u K, %u C, %u T\n", counts[0], counts[1], counts[2]);
    }

    // The modifiers held through the drag: down before its press, since a
    // gesture reads them as it begins and never again, and up once the drag
    // has done whatever it does.
    ImGuiKey held[4] = {};
    usize heldCount = 0;
    if (!options.hold.empty()) {
        ImGuiKey none = ImGuiKey_None;
        if (!ParseShotKey(options.hold + "+", &none, held, &heldCount)) {
            std::fprintf(stderr, "[uishot] hold '%s' is not a modifier this harness spells\n",
                         options.hold.c_str());
            return 2;
        }
        for (usize i = 0; i < heldCount; ++i)
            ImGui::GetIO().AddKeyEvent(held[i], true);
        placePointer();
        app.Tick(0.0f);
    }

    // The drag, once everything it could land on is in place: down where the
    // pointer settled — which is what made the handle under it hot — then
    // to the end with the button held. A few frames each, because the grab is
    // decided on the press's frame and the solve runs on the ones after.
    // The press, as Dear ImGui takes one, or as the window takes a mouse's.
    const auto press = [&](bool down) {
        if (options.button.empty())
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        else
            app.Window().PostMouseButton(options.button == "right", down);
    };
    if (options.drag) {
        press(true);
        for (i32 i = 0; i < 2; ++i) {
            placePointer();
            app.Tick(0.0f);
        }
        pointer = ImVec2(options.drag->to.x, options.drag->to.y);
        for (i32 i = 0; i < 3; ++i) {
            placePointer();
            app.Tick(0.0f);
        }
        // And the release, when the shot is of what the gesture left rather
        // than of the gesture: a click selects on the button coming up, and a
        // gizmo drag journals there, and either can rebuild the actor -- so
        // settle again rather than counting frames.
        if (options.drop) {
            press(false);
            const auto dropped = std::chrono::steady_clock::now() + kSettleTimeout;
            lastActivity = ~0ull;
            quiet = 0;
            while (quiet < kQuietFrames && std::chrono::steady_clock::now() < dropped) {
                placePointer();
                app.Tick(0.0f);
                const u64 activity = service.AssetActivityCounter();
                quiet = (activity == lastActivity && !busy()) ? quiet + 1 : 0;
                lastActivity = activity;
            }
        }
    }
    // Up after the drop, not before it: a held drag's picture is still taken
    // with them down, as the hand would have them.
    if (options.drop || !options.drag)
        for (usize i = 0; i < heldCount; ++i)
            ImGui::GetIO().AddKeyEvent(held[i], false);

    // One key, after everything the pointer did: a tool key acts on the
    // selection a click or a marquee just made.
    if (!options.key.empty()) {
        ImGuiKey key = ImGuiKey_None;
        ImGuiKey mods[4] = {};
        usize modCount = 0;
        if (!ParseShotKey(options.key, &key, mods, &modCount)) {
            std::fprintf(stderr, "[uishot] key '%s' is not one this harness spells\n",
                         options.key.c_str());
            return 2;
        }
        ImGuiIO& io = ImGui::GetIO();
        for (usize i = 0; i < modCount; ++i)
            io.AddKeyEvent(mods[i], true);
        io.AddKeyEvent(key, true);
        // ONE frame down: the shot ticks at dt 0, so a key held for two reads
        // as pressed on both and fires its tool twice.
        placePointer();
        app.Tick(0.0f);
        io.AddKeyEvent(key, false);
        for (usize i = 0; i < modCount; ++i)
            io.AddKeyEvent(mods[i], false);
        const auto typed = std::chrono::steady_clock::now() + kSettleTimeout;
        lastActivity = ~0ull;
        quiet = 0;
        while (quiet < kQuietFrames && std::chrono::steady_clock::now() < typed) {
            placePointer();
            app.Tick(0.0f);
            const u64 activity = service.AssetActivityCounter();
            quiet = (activity == lastActivity && !busy()) ? quiet + 1 : 0;
            lastActivity = activity;
        }
    }

    // The gates that start from this state in place of a picture of it.
    if (!options.keyMap.empty())
        return RunKeyMap(app, options, placePointer);
    if (!options.tour.empty())
        return RunWorkspaceTour(app, options, placePointer);

    i32 w = 0;
    i32 h = 0;
    if (const i32 failed = CaptureTo(app, placePointer, options.out, &w, &h))
        return failed;
    // Of the captured frame: nothing has been built since.
    if (!options.rects.empty() && !WriteWindowRects(app, options.rects, w, h)) {
        std::fprintf(stderr, "[uishot] cannot write %s\n", io::PathToUtf8(options.rects).c_str());
        return 3;
    }
    // Which ribbon groups fit, as a line a script can assert on rather than a
    // look at the picture (EDIT_MODE_SKIN_UX_PLAN.md G-U6).
    const char* collapsed = ui::RibbonCollapsedFrom();
    std::printf("[uishot] ribbon: first collapsed = %s\n", collapsed[0] != '\0' ? collapsed : "(none)");
    // And whether the Skin workspace's pose strip fits: its last control's
    // right edge against the strip's width.
    if (options.panel.rfind("edit-skin", 0) == 0) {
        const auto [right, width] = shots::SkinShots::PoseStripFit(app.Ui().Shots());
        std::printf("[uishot] strip: last control right = %.0f of %.0f\n", static_cast<double>(right),
                    static_cast<double>(width));
    }
    // Where the selection stands, so a drag is read back by position rather
    // than by a look (EDIT_MODE_SC2_PROFILE_PLAN.md G-S3b).
    if (options.panel.rfind("edit-anim", 0) == 0 || options.panel.rfind("edit-nodes", 0) == 0)
        if (const auto at = shots::NodesShots::SelectionScreen(app.Ui().Shots()))
            std::printf("[uishot] selection: %s at %.1f %.1f\n", at->first.c_str(), static_cast<double>(at->second.x),
                        static_cast<double>(at->second.y));
    std::printf("[uishot] %s: %dx%d after %d frame(s) -> %s\n", options.panel.c_str(), w, h,
                frames, io::PathToUtf8(options.out).c_str());
    return 0;
}

renderer::Camera& ViewCameraForShot(ViewerApp& app) {
    if (renderer::Camera* steered = app.Ui().SteeredCamera())
        return *steered;
    return app.Service().Scene().Camera();
}

void MarkSettingsDirtyForShot(ViewerApp& app) {
    app.Ui().MarkSettingsDirty();
}

} // namespace whiteout::flakes
