#include "max_plugin_ui.h"

#include "backend_names.h"
#include "imgui_viewcube.h"
#include "number_fields.h"
#include "render_window.h"
#include "renderer/assets/replaceable_texture_manager.h"
#include "renderer/camera.h"
#include "renderer/debug/debug_renderer.h"
#include "renderer/dnc/dnc_service.h"
#include "renderer/model/model_instance.h"
#include "renderer/effects/splat_service.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/shadow/shadow_service.h"
#include "settings_ini.h"
#include "whiteout/flakes/display.h"
#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/sound_emitter.h"
#include "whiteout/flakes/util/path_utf8.h"
#include "whiteout/flakes/util/replaceable_paths.h"

#include <imgui.h>

// Win32 folder-picker dependencies for Settings > IO. NFD isn't built into
// the Max plugin (the standalone uses it, but pulling it in here would add a
// new link dep), so we use IFileDialog directly.
#include <objbase.h>
#include <shobjidl.h>
#pragma comment(lib, "ole32")
#pragma comment(lib, "uuid")

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>

namespace whiteout::flakes {

namespace {

// Persists settings to WhiteoutFlakes.ini after every UI change. The Max
// plugin doesn't track the loop-non-looping policy (Max drives the timeline),
// the Reforged-Graphics toggle, or the UI language — those are viewer-only — so
// it passes neutral defaults; settings_ini's writer just stores what it's given.
void SaveIni(RenderWindow& win) {
    SaveSettingsIni(win.Service(), true, false, "en");
}

// IFileDialog folder picker. Returns an empty string if the user cancels or
// the dialog fails. CoInitializeEx is idempotent (returns S_FALSE / safe to
// pair-skip CoUninitialize) so we don't need to mirror it elsewhere.
std::string PickFolderWin32(HWND parent) {
    std::string result;
    ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileDialog* dlg = nullptr;
    if (FAILED(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&dlg))))
        return result;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    if (SUCCEEDED(dlg->Show(parent))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR wpath = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &wpath)) && wpath) {
                int n = ::WideCharToMultiByte(CP_UTF8, 0, wpath, -1, nullptr, 0, nullptr, nullptr);
                if (n > 1) {
                    result.resize(static_cast<usize>(n - 1));
                    ::WideCharToMultiByte(CP_UTF8, 0, wpath, -1, result.data(), n, nullptr,
                                          nullptr);
                }
                ::CoTaskMemFree(wpath);
            }
            item->Release();
        }
    }
    dlg->Release();
    return result;
}

// Every debug view in menu order, with its PBR and legacy label. Which family
// the model gets is DebugFamilyOf; which views it lists, DebugViewInFamily.
struct DebugViewItem {
    DebugView view;
    const char* pbrLabel;
    const char* legacyLabel;
};
constexpr std::array<DebugViewItem, 23> kDebugViews = {{
    {DebugView::Off, "Off", "Off"},
    {DebugView::Albedo, "Albedo", "Diffuse"},
    {DebugView::Normal, "World Normal", "Normal (with normal map)"},
    {DebugView::VertexNormal, "Vertex Normal", "Vertex Normal"},
    {DebugView::Roughness, "Roughness", "Roughness"},
    {DebugView::Metalness, "Metalness", "Metalness"},
    {DebugView::MaterialAo, "Material AO", "Material AO"},
    {DebugView::Specular, "Specular", "Specular"},
    {DebugView::Gloss, "Gloss", "Gloss"},
    {DebugView::Emissive, "Emissive", "Emissive"},
    {DebugView::TeamMask, "Team Color Mask", "Team Color Mask"},
    {DebugView::VertexColor, "Vertex Color", "Vertex Color"},
    {DebugView::Opacity, "Opacity", "Opacity"},
    {DebugView::TextureMip, "Texture Mip Level", "Texture Mip Level"},
    {DebugView::LightCount, "Light Count", "Light Count"},
    {DebugView::LightingWhite, "Shading Only (white albedo)", "Shading Only (white albedo)"},
    {DebugView::LightingGrey, "Shading Only (grey albedo)", "Shading Only (grey albedo)"},
    {DebugView::SpecularOnly, "Specular Only (black albedo)", "Specular Only (black albedo)"},
    {DebugView::NoOrm, "No ORM", "No ORM"},
    {DebugView::AoOnly, "AO Only", "AO Only"},
    // Geometry, for both families. The menu puts a separator before these.
    {DebugView::Wireframe, "Wireframe", "Wireframe"},
    {DebugView::WireframeVertices, "Unshaded + Wireframe + Vertices",
     "Unshaded + Wireframe + Vertices"},
    {DebugView::WireframeTeamColor, "Team Color + Wireframe", "Team Color + Wireframe"},
}};

constexpr std::array<const char*, 5> kLodLabels = {
    "Auto (screen size)", "Force LOD 0 (base)",   "Force LOD 1",
    "Force LOD 2",        "Force LOD 3 (lowest)",
};

constexpr std::array<const char*, 4> kIblLabels = {"Portrait", "Day/Night", "Dungeon", "Sunset"};
constexpr std::array<const char*, 3> kLightingLabels = {"InGame", "Glue", "Dynamic"};
constexpr std::array<const char*, 4> kShadowLabels = {"Off", "1 cascade", "2 cascades",
                                                      "3 cascades"};

} // namespace

MaxPluginUI::MaxPluginUI(RenderWindow& win) : win_(win) {}

void MaxPluginUI::BuildFrame() {
    BuildMenuBar();
    BuildToolbar();
    BuildViewCubeWidget();
    if (settingsOpen_)
        BuildSettingsWindow();
}

void MaxPluginUI::BuildViewCubeWidget() {
    // Pure host-side ImGui widget — the renderer has no notion of it.
    // See tools/common/imgui_viewcube.h.
    renderer::Camera& camera = win_.Service().Scene().Camera();
    if (tools::DrawViewCube(camera) == tools::ViewCubeClick::Home)
        camera.Reset();
}

void MaxPluginUI::BuildMenuBar() {
    RenderService& svc = win_.Service();
    DisplayFlags df = svc.Settings().GetDisplayFlags();
    bool dfChanged = false;

    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("View")) {
            dfChanged |= ImGui::MenuItem("Grid", nullptr, &df.showGrid);
            dfChanged |= ImGui::MenuItem("Particles", nullptr, &df.showParticles);
            dfChanged |= ImGui::MenuItem("Ribbons", nullptr, &df.showRibbons);
            dfChanged |= ImGui::MenuItem("Event Objects", nullptr, &df.showEvents);

            ImGui::Separator();
            if (ImGui::BeginMenu("Tileset")) {
                const i32 n = static_cast<i32>(io::Tileset::Count);
                const i32 cur = static_cast<i32>(io::GetCurrentTileset());
                for (i32 i = 0; i < n; ++i) {
                    const bool sel = (i == cur);
                    if (ImGui::MenuItem(io::TilesetName(static_cast<io::Tileset>(i)), nullptr,
                                        sel)) {
                        svc.SetTileset(static_cast<io::Tileset>(i));
                        SaveIni(win_);
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Debug")) {
            dfChanged |= ImGui::MenuItem("Collision Markers", nullptr, &df.showCollisions);
            dfChanged |= ImGui::MenuItem("Light Markers", nullptr, &df.showLights);
            ImGui::Separator();

            if (ImGui::BeginMenu("Debug View")) {
                const DebugViewFamily family = svc.DebugFamilyOf(win_.FocusActor());
                ImGui::TextDisabled(family == DebugViewFamily::Pbr ? "PBR materials"
                                                                   : "Legacy materials");
                ImGui::Separator();
                const DebugView cur = svc.Settings().GetDebugView();
                for (const auto& item : kDebugViews) {
                    if (!DebugViewInFamily(item.view, family))
                        continue;
                    if (item.view == DebugView::Wireframe)
                        ImGui::Separator();
                    const char* label =
                        family == DebugViewFamily::Pbr ? item.pbrLabel : item.legacyLabel;
                    if (ImGui::MenuItem(label, nullptr, item.view == cur)) {
                        svc.Settings().SetDebugView(item.view);
                        SaveIni(win_);
                    }
                }
                ImGui::EndMenu();
            }

            if (ImGui::BeginMenu("LOD")) {
                const i32 cur = svc.Settings().LodOverride();
                const i32 curIdx = (cur < 0) ? 0 : (1 + std::clamp(cur, 0, 3));
                for (i32 i = 0; i < static_cast<i32>(kLodLabels.size()); ++i) {
                    if (ImGui::MenuItem(kLodLabels[i], nullptr, i == curIdx)) {
                        svc.Settings().SetLodOverride(i == 0 ? -1 : (i - 1));
                        SaveIni(win_);
                    }
                }
                ImGui::EndMenu();
            }

            ImGui::EndMenu();
        }

        if (ImGui::MenuItem("Settings"))
            settingsOpen_ = true;

        ImGui::EndMainMenuBar();
    }

    if (dfChanged) {
        svc.Settings().SetDisplayFlags(df);
        SaveIni(win_);
    }
}

void MaxPluginUI::BuildToolbar() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 menuH = ImGui::GetFrameHeight();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x, vp->WorkPos.y));
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, menuH + 8.0f));
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    if (!ImGui::Begin("##toolbar", nullptr, wf)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        return;
    }

    RenderService& svc = win_.Service();
    model::Actor* focus = svc.Scene().Actors().Find(win_.FocusActor());

    // ---- Animation sequence (driven by Max's timeline; the dropdown only
    //      picks which range we're previewing) ----
    const auto seqs = win_.SequenceNamesSnapshot();
    if (!seqs.empty()) {
        i32 sel = focus ? focus->animation.ActiveSequenceIndex() : 0;
        sel = std::clamp(sel, 0, (i32)seqs.size() - 1);
        ImGui::SetNextItemWidth(220);
        if (ImGui::BeginCombo("Animation", seqs[sel].c_str())) {
            for (i32 i = 0; i < static_cast<i32>(seqs.size()); ++i) {
                const bool isSel = (i == sel);
                ImGui::PushID(i);
                if (ImGui::Selectable(seqs[i].c_str(), isSel)) {
                    if (focus) {
                        const i32 prev = focus->animation.ActiveSequenceIndex();
                        focus->animation.SetActiveSequenceIndex(i);
                        if (i != prev) {
                            const std::string& name = seqs[i];
                            const bool keep = (name.find("decay") != std::string::npos) ||
                                              (name.find("dissipate") != std::string::npos);
                            if (!keep)
                                svc.Splats().Clear();
                        }
                    }
                }
                ImGui::PopID();
                if (isSel)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
    }

    // ---- Camera preset ----
    const auto presets = win_.CameraPresetsSnapshot();
    if (!presets.empty()) {
        const i32 active = win_.ActiveCameraPresetIdx();
        const char* preview = (active < 0 || active >= (i32)presets.size())
                                  ? "Free Camera"
                                  : presets[active].name.c_str();
        ImGui::SetNextItemWidth(140);
        if (ImGui::BeginCombo("Camera", preview)) {
            if (ImGui::Selectable("Free Camera", active < 0))
                win_.ActivateCameraPreset(-1);
            for (i32 i = 0; i < (i32)presets.size(); ++i) {
                const bool isSel = (i == active);
                if (ImGui::Selectable(presets[i].name.c_str(), isSel))
                    win_.ActivateCameraPreset(i);
                if (isSel)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
    }

    // ---- Team colour ----
    {
        u32 tcRaw = focus ? (focus->teamColor & 0x00FFFFFFu) : 0x000000FFu;
        f32 col[3] = {
            static_cast<f32>(tcRaw & 0xFFu) / 255.0f,
            static_cast<f32>((tcRaw >> 8) & 0xFFu) / 255.0f,
            static_cast<f32>((tcRaw >> 16) & 0xFFu) / 255.0f,
        };
        ImGuiColorEditFlags flags = ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel;
        ImGui::TextUnformatted("Team:");
        ImGui::SameLine();
        if (ui::ColorEdit3("##team", col, flags) && focus) {
            focus->SetTeamColor(static_cast<u8>(col[0] * 255.0f), static_cast<u8>(col[1] * 255.0f),
                                static_cast<u8>(col[2] * 255.0f));
        }
        ImGui::SameLine();
    }

    // ---- Lighting mode ----
    {
        i32 sel = static_cast<i32>(svc.Settings().GetLightingMode());
        ImGui::SetNextItemWidth(120);
        if (ImGui::Combo("Lighting", &sel, kLightingLabels.data(),
                         static_cast<i32>(kLightingLabels.size()))) {
            svc.Settings().SetLightingMode(static_cast<LightingMode>(sel));
            SaveIni(win_);
        }
    }

    ImGui::End();
    ImGui::PopStyleVar(2);
}

void MaxPluginUI::BuildSettingsWindow() {
    RenderService& svc = win_.Service();
    ImGui::SetNextWindowSize(ImVec2(440, 540), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Settings", &settingsOpen_)) {
        ImGui::End();
        return;
    }

    if (!ImGui::BeginTabBar("##SettingsTabs")) {
        ImGui::End();
        return;
    }

    if (ImGui::BeginTabItem("General")) {
        // ---- Background colour ----
        {
            const u32 bg = svc.Settings().BackgroundColorRaw();
            f32 col[3] = {
                static_cast<f32>(bg & 0xFFu) / 255.0f,
                static_cast<f32>((bg >> 8) & 0xFFu) / 255.0f,
                static_cast<f32>((bg >> 16) & 0xFFu) / 255.0f,
            };
            if (ui::ColorEdit3("Background", col)) {
                svc.Settings().SetBackgroundColor(static_cast<u8>(col[0] * 255.0f),
                                                  static_cast<u8>(col[1] * 255.0f),
                                                  static_cast<u8>(col[2] * 255.0f));
                SaveIni(win_);
            }
        }

        // ---- Exposure ----
        {
            f32 exposure = svc.Settings().GetTonemapExposure();
            if (ui::SliderFloat("Exposure", &exposure, 0.0f, 3.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
                svc.Settings().SetTonemapExposure(exposure);
                SaveIni(win_);
            }
            bool tone = svc.Settings().Wc3ToneCurve();
            if (ImGui::Checkbox("Tone mapping (HD)", &tone)) {
                svc.Settings().SetWc3ToneCurve(tone);
                SaveIni(win_);
            }
            bool smooth = svc.Settings().Wc3Antialiasing();
            if (ImGui::Checkbox("Anti-aliasing (HD)", &smooth)) {
                svc.Settings().SetWc3Antialiasing(smooth);
                SaveIni(win_);
            }
            i32 larger = (svc.Settings().Wc3Supersampling() - 100) / 25;
            if (ImGui::Combo("Supersampling (HD)", &larger, "100 %\0" "125 %\0" "150 %\0" "175 %\0" "200 %\0")) {
                svc.Settings().SetWc3Supersampling(100 + 25 * larger);
                SaveIni(win_);
            }
        }

        // ---- Sound volume ----
        {
            f32 vol = svc.Sound().GetVolume();
            if (ui::SliderFloat("SND Volume", &vol, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
                svc.Sound().SetVolume(vol);
                SaveIni(win_);
            }
        }

        ImGui::Separator();

        // ---- Time of day ----
        if (auto* dnc = svc.GetDncService()) {
            const f32 hpd = dnc->GetHoursPerDay();
            f32 tod = dnc->GetTimeOfDay();
            if (ui::SliderFloat("Time of Day", &tod, 0.0f, hpd, "%.2f h", ImGuiSliderFlags_AlwaysClamp)) {
                dnc->SetTimeOfDay(tod);
                SaveIni(win_);
            }
            bool animating = dnc->GetTodScale() > 0.0f;
            if (ImGui::Checkbox("Animate TOD", &animating)) {
                dnc->SetTodScale(animating ? 1.0f : 0.0f);
                SaveIni(win_);
            }
        }

        ImGui::Separator();

        // ---- IBL mode ----
        {
            i32 sel = static_cast<i32>(svc.Settings().GetIblMode());
            if (ImGui::Combo("IBL", &sel, kIblLabels.data(), static_cast<i32>(kIblLabels.size()))) {
                svc.Settings().SetIblMode(static_cast<IblMode>(sel));
                SaveIni(win_);
            }
        }

        // ---- Shadows ----
        {
            i32 sel = 0;
            if (auto* shadow = svc.GetShadowService()) {
                sel = shadow->IsEnabled() ? std::clamp(shadow->Params().cascadeCount, 0, 3) : 0;
            }
            if (ImGui::Combo("Shadows", &sel, kShadowLabels.data(),
                             static_cast<i32>(kShadowLabels.size()))) {
                if (auto* shadow = svc.GetShadowService()) {
                    shadow::ShadowParams p = shadow->Params();
                    p.enabled = (sel > 0);
                    p.cascadeCount = (sel > 0) ? sel : 1;
                    shadow->SetParams(p);
                    SaveIni(win_);
                }
            }
        }

        ImGui::Separator();

        // ---- DNC model path ----
        if (auto* dnc = svc.GetDncService()) {
            char buf[512];
            std::snprintf(buf, sizeof(buf), "%s",
                          dncPathBuf_.empty() ? dnc->UnitMdlPath().c_str() : dncPathBuf_.c_str());
            if (ImGui::InputTextWithHint("DNC Model", "the tileset's", buf, sizeof(buf)))
                dncPathBuf_ = buf;
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                dnc->SetUnitMdl(dncPathBuf_);
                SaveIni(win_);
            }
            ImGui::SameLine();
            if (ImGui::Button("Reset##dnc")) {
                dncPathBuf_.clear();
                dnc->SetUnitMdl(dncPathBuf_);
                SaveIni(win_);
            }
        }

        ImGui::Separator();
        ImGui::TextDisabled("Startup settings (take effect on next launch)");

        // ---- Default backend ----
        {
            const gfx::GfxApi current = svc.Settings().DefaultBackend();
            if (ImGui::BeginCombo("Backend", tools::BackendNameOf(current).label.data())) {
                for (const gfx::GfxApi api : tools::kSettingsBackends) {
                    if (ImGui::Selectable(tools::BackendNameOf(api).label.data(), api == current)) {
                        svc.Settings().SetDefaultBackend(api);
                        SaveIni(win_);
                    }
                }
                ImGui::EndCombo();
            }
        }

        // ---- Preferred device ----
        {
            static std::vector<std::string> devices;
            static std::optional<gfx::GfxApi> listed;
            if (const gfx::GfxApi api = svc.Settings().DefaultBackend(); listed != api) {
                devices = gfx::EnumerateDevices(api);
                listed = api;
            }
            const std::string& cur = svc.Settings().PreferredDevice();
            const char* preview = cur.empty() ? "(Auto - highest VRAM)" : cur.c_str();
            if (ImGui::BeginCombo("Device", preview)) {
                if (ImGui::Selectable("(Auto - highest VRAM)", cur.empty())) {
                    svc.Settings().SetPreferredDevice("");
                    SaveIni(win_);
                }
                for (const auto& n : devices) {
                    const bool isSel = (n == cur);
                    if (ImGui::Selectable(n.c_str(), isSel)) {
                        svc.Settings().SetPreferredDevice(n);
                        SaveIni(win_);
                    }
                    if (isSel)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        }

        // ---- Graphics debug ----
        {
            bool on = svc.Settings().GraphicsDebug();
            if (ImGui::Checkbox("Graphics Debug (validation)", &on)) {
                svc.Settings().SetGraphicsDebug(on);
                SaveIni(win_);
            }
        }

        ImGui::EndTabItem();
    }

    // ---- IO tab ----
    // Mirrors the editor's IO tab. Only diverges in the folder picker
    // (IFileDialog here vs NFD in the standalone) and in that live edits
    // only touch SceneManager's provider — MaxSceneAdapter's local provider
    // is seeded at NdxStart from the same ini keys and picks new state up on
    // the next plugin run.
    if (ImGui::BeginTabItem("IO")) {
        auto& provider = svc.Scene().GetContentProvider();
        if (!ioBufsInitialised_) {
            installPathBuf_ = provider.InstallPath();
            ioBufsInitialised_ = true;
        }

        const std::string& autoDetected = provider.Wc3Path();
        if (autoDetected.empty())
            ImGui::TextDisabled("Warcraft III install not auto-detected.");
        else
            ImGui::TextDisabled("Auto-detected: %s", autoDetected.c_str());
        ImGui::Spacing();

        auto saveIo = [&] {
            IoPathOverrides o;
            o.installPath =
                (installPathBuf_ == provider.Wc3Path()) ? std::string{} : installPathBuf_;
            o.ignoreCasc = provider.IgnoreCasc();
            o.ignoreMpq = provider.IgnoreMpq();
            o.mpqListSet = true;
            o.mpqList = provider.MpqList();
            SaveIoPathOverrides(o);
        };

        // ---- Install path row ----
        {
            char tmp[1024];
            std::snprintf(tmp, sizeof(tmp), "%s", installPathBuf_.c_str());
            ImGui::SetNextItemWidth(-180.0f);
            if (ImGui::InputText("##install", tmp, sizeof(tmp)))
                installPathBuf_ = tmp;
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                provider.SetInstallPath(installPathBuf_);
                saveIo();
            }
            ImGui::SameLine();
            if (ImGui::Button("Browse...##install")) {
                std::string picked = PickFolderWin32(win_.GetRenderHWND());
                if (!picked.empty()) {
                    installPathBuf_ = picked;
                    provider.SetInstallPath(installPathBuf_);
                    saveIo();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Reset##install")) {
                provider.SetInstallPath("");
                installPathBuf_ = provider.InstallPath();
                saveIo();
            }
            ImGui::SameLine();
            ImGui::TextUnformatted("Install Path");
        }

        ImGui::Spacing();
        ImGui::Separator();

        // ---- Ignore flags ----
        {
            bool ignoreCasc = provider.IgnoreCasc();
            if (ImGui::Checkbox("Ignore CASC", &ignoreCasc)) {
                provider.SetIgnoreCasc(ignoreCasc);
                saveIo();
            }
            bool ignoreMpq = provider.IgnoreMpq();
            if (ImGui::Checkbox("Ignore MPQ", &ignoreMpq)) {
                provider.SetIgnoreMpq(ignoreMpq);
                saveIo();
            }
        }

        ImGui::Spacing();
        ImGui::Separator();

        // ---- MPQ load list ----
        ImGui::TextUnformatted("MPQs (load order, first wins)");
        ImGui::BeginDisabled(provider.IgnoreMpq());

        std::vector<std::string> mpqs = provider.MpqList();
        bool mpqsDirty = false;
        i32 swapWith = -1;
        i32 removeAt = -1;
        for (usize i = 0; i < mpqs.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const bool isFirst = (i == 0);
            const bool isLast = (i + 1 == mpqs.size());
            ImGui::BeginDisabled(isFirst);
            if (ImGui::ArrowButton("up", ImGuiDir_Up))
                swapWith = static_cast<i32>(i) - 1;
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(isLast);
            if (ImGui::ArrowButton("down", ImGuiDir_Down))
                swapWith = static_cast<i32>(i);
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("X"))
                removeAt = static_cast<i32>(i);
            ImGui::SameLine();
            ImGui::TextUnformatted(mpqs[i].c_str());
            ImGui::PopID();
        }
        if (swapWith >= 0 && swapWith + 1 < static_cast<i32>(mpqs.size())) {
            std::swap(mpqs[swapWith], mpqs[swapWith + 1]);
            mpqsDirty = true;
        }
        if (removeAt >= 0 && removeAt < static_cast<i32>(mpqs.size())) {
            mpqs.erase(mpqs.begin() + removeAt);
            mpqsDirty = true;
        }

        {
            char tmp[256];
            std::snprintf(tmp, sizeof(tmp), "%s", newMpqEntryBuf_.c_str());
            ImGui::SetNextItemWidth(-140.0f);
            if (ImGui::InputText("##newmpq", tmp, sizeof(tmp)))
                newMpqEntryBuf_ = tmp;
            ImGui::SameLine();
            const bool canAdd = !newMpqEntryBuf_.empty();
            ImGui::BeginDisabled(!canAdd);
            if (ImGui::Button("Add MPQ")) {
                mpqs.push_back(newMpqEntryBuf_);
                newMpqEntryBuf_.clear();
                mpqsDirty = true;
            }
            ImGui::EndDisabled();
        }

        if (ImGui::SmallButton("Reset to defaults")) {
            mpqs = io::FileContentProvider::DefaultMpqList();
            mpqsDirty = true;
        }

        ImGui::EndDisabled();

        if (mpqsDirty) {
            provider.SetMpqList(std::move(mpqs));
            saveIo();
        }

        ImGui::Spacing();
        ImGui::Separator();
        // Asked in this order for a reason: HasCasc() is a *demand* — it opens
        // the storage it reports on — and an open holds the storage lock for
        // seconds, so calling it while one is in flight blocks this thread on
        // exactly the operation the line is describing. StoragesOpening() and
        // StoragesPending() are answered from an atomic and take no lock.
        if (provider.StoragesOpening()) {
            ImGui::TextDisabled("CASC: opening...");
        } else if (provider.StoragesPending()) {
            ImGui::TextDisabled("CASC: not opened yet");
        } else {
            ImGui::TextDisabled("CASC: %s", provider.HasCasc() ? "open" : "not loaded");
            ImGui::TextDisabled("MPQ:  %s open", provider.HasMpq() ? "yes" : "no");
        }

        ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
    ImGui::End();
}

} // namespace whiteout::flakes
