#include "harness/ui_shot.h"

#include "io/load_task.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "app/platform_window.h"
#include "app/viewer_app.h"
#include "imgui_theme.h"
#include "ui/viewer_ui.h"
#include "whiteout/flakes/util/path_utf8.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/color_theme.h"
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
#include <cstring>
#include <fstream>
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

} // namespace

i32 RunUiShot(ViewerApp& app, const UiShotOptions& options) {
    // A saved layout in the working directory would move every window.
    ImGui::GetIO().IniFilename = nullptr;
    // A hover is shot as it settles, not partway through its fade.
    ui::SetMotion(false);
    // In the default theme, or the one asked for: never the settings'.
    ui::SetColorTheme(ui::ColorThemeFromKey(options.theme).value_or(ui::ColorTheme::Aurora));
    app.Window().SetInterfaceTheme(options.interfaceTheme == "light" ? InterfaceTheme::Light : InterfaceTheme::Dark);
    mouse::SetHand(options.hand == "left" ? mouse::Hand::Left : mouse::Hand::Right);
    // Before the panel opens, so the first frame is already in its words.
    if (!options.language.empty())
        i18n::Localizer::instance().setLanguage(i18n::languageFromCode(options.language));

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

    auto& service = app.Service();
    auto& pipeline = service.Pipeline();
    const auto deadline = std::chrono::steady_clock::now() + kSettleTimeout;
    u64 lastActivity = ~0ull;
    i32 quiet = 0;
    i32 frames = 0;
    while (quiet < kQuietFrames && std::chrono::steady_clock::now() < deadline) {
        placePointer();
        app.Tick(0.0f);
        const u64 activity = service.AssetActivityCounter();
        quiet = (activity == lastActivity && !app.Tasks().Busy()) ? quiet + 1 : 0;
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
            quiet = (activity == lastActivity && !app.Tasks().Busy()) ? quiet + 1 : 0;
            lastActivity = activity;
        }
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
                quiet = (activity == lastActivity && !app.Tasks().Busy()) ? quiet + 1 : 0;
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
            quiet = (activity == lastActivity && !app.Tasks().Busy()) ? quiet + 1 : 0;
            lastActivity = activity;
        }
    }

    pipeline.EnableFrameCapture(true);
    placePointer();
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
    if (!captured || w <= 0 || h <= 0 ||
        rgba.size() < static_cast<usize>(w) * static_cast<usize>(h) * 4u) {
        std::fprintf(stderr, "[uishot] frame capture failed\n");
        return 3;
    }

    namespace tx = whiteout::textures;
    auto image =
        tx::Texture::create2D(tx::PixelFormat::RGBA8, static_cast<u32>(w), static_cast<u32>(h), 1);
    auto pixels = image.mipData(0);
    std::memcpy(pixels.data(), rgba.data(), pixels.size());
    // The capture's alpha is the scene target's, not coverage.
    for (usize a = 3; a < pixels.size(); a += 4)
        pixels[a] = 0xFF;
    tx::png::Writer writer;
    const std::vector<u8> png = writer.write(image);
    std::error_code ec;
    if (!options.out.parent_path().empty())
        std::filesystem::create_directories(options.out.parent_path(), ec);
    std::ofstream file(options.out, std::ios::binary);
    if (png.empty() || !file ||
        !file.write(reinterpret_cast<const char*>(png.data()),
                    static_cast<std::streamsize>(png.size()))) {
        std::fprintf(stderr, "[uishot] cannot write %s\n", io::PathToUtf8(options.out).c_str());
        return 3;
    }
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
        const auto [right, width] = app.Ui().PoseStripFitForShot();
        std::printf("[uishot] strip: last control right = %.0f of %.0f\n", static_cast<double>(right),
                    static_cast<double>(width));
    }
    // Where the selection stands, so a drag is read back by position rather
    // than by a look (EDIT_MODE_SC2_PROFILE_PLAN.md G-S3b).
    if (options.panel.rfind("edit-anim", 0) == 0 || options.panel.rfind("edit-nodes", 0) == 0)
        if (const auto at = app.Ui().SelectionScreenForShot())
            std::printf("[uishot] selection: %s at %.1f %.1f\n", at->first.c_str(), static_cast<double>(at->second.x),
                        static_cast<double>(at->second.y));
    std::printf("[uishot] %s: %dx%d after %d frame(s) -> %s\n", options.panel.c_str(), w, h,
                frames, io::PathToUtf8(options.out).c_str());
    return 0;
}

} // namespace whiteout::flakes
