// ============================================================================
// Where settings live, and the half of them that configure content storage.
//
// Split out of settings_ini.cpp so that reading the IO section does not link
// the renderer: the display settings talk to RenderService, which pulls in the
// gfx backends (and, on a WebGPU build, its runtime DLL). Nothing here needs
// more than a FileContentProvider, which is what lets the unit test exercise
// the per-game ini round-trip in a device-free build.
// ============================================================================

#include "settings_ini.h"

#include "app/orbit_camera_input.h"
#include "app/viewer_tuning.h"
#include "ini_file.h"
#include "io/file_content_provider.h"
#include "session/game_profiles.h"
#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes {

using ini::IniMap;
using ini::ParseBool;

namespace {

namespace fs = std::filesystem;

// Set by SetSettingsIniPathOverride; empty means "use the per-OS location".
fs::path g_iniPathOverride;
// Set by SetLanguagesDirOverride (`--languages-dir`).
fs::path g_languagesDirOverride;

// Per-OS config location:
//   • Windows: alongside the exe (preserves prior behaviour).
//   • Linux:   $XDG_CONFIG_HOME/WhiteoutFlakes/ (or ~/.config/...).
//   • macOS:   ~/Library/Application Support/WhiteoutFlakes/ (Apple convention,
//              and the .app bundle is read-only anyway).
fs::path DefaultSettingsIniPath() {
#ifdef _WIN32
    return io::ExecutableDirectory() / "WhiteoutFlakes.ini";
#elif defined(__APPLE__)
    fs::path base;
    if (const char* home = std::getenv("HOME"); home && *home)
        base = fs::path(home) / "Library" / "Application Support";
    else
        base = ".";
    fs::path dir = base / "WhiteoutFlakes";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir / "settings.ini";
#else
    fs::path base;
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        base = xdg;
    } else if (const char* home = std::getenv("HOME"); home && *home) {
        base = fs::path(home) / ".config";
    } else {
        base = ".";
    }
    fs::path dir = base / "WhiteoutFlakes";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir / "settings.ini";
#endif
}

constexpr const char* kIoSection = "IO";

// Warcraft III keeps the bare `[IO]` section it has always written, so an ini
// from before the settings grew a per-game profile still applies. The other
// products suffix it.
std::string IoSectionOf(ProductId game) {
    switch (game) {
    case ProductId::Wow:
        return std::string(kIoSection) + ".Wow";
    case ProductId::Sc2:
        return std::string(kIoSection) + ".Sc2";
    case ProductId::D3:
        return std::string(kIoSection) + ".D3";
    case ProductId::D2r:
        return std::string(kIoSection) + ".D2r";
    case ProductId::D4:
        return std::string(kIoSection) + ".D4";
    case ProductId::Overwatch:
        return std::string(kIoSection) + ".Overwatch";
    default:
        return kIoSection;
    }
}

std::string IoKeyOf(ProductId game, const char* k) {
    return IoSectionOf(game) + "." + k;
}

std::string IoKeyOf(const char* k) {
    return IoKeyOf(ProductId::Wc3, k);
}

// The MPQ list serialises as pipe-separated filenames inside one ini value;
// '|' is illegal in NTFS filenames and ASCII-printable so it never collides
// with a real entry and stays human-readable in the .ini.
std::string JoinMpqList(const std::vector<std::string>& list) {
    std::string out;
    for (usize i = 0; i < list.size(); ++i) {
        if (i)
            out += '|';
        out += list[i];
    }
    return out;
}

std::vector<std::string> SplitMpqList(const std::string& s) {
    std::vector<std::string> out;
    if (s.empty())
        return out;
    usize start = 0;
    while (start <= s.size()) {
        const usize bar = s.find('|', start);
        const usize end = (bar == std::string::npos) ? s.size() : bar;
        if (end > start)
            out.emplace_back(s.substr(start, end - start));
        if (bar == std::string::npos)
            break;
        start = bar + 1;
    }
    return out;
}

} // namespace

fs::path SettingsIniPath() {
    return g_iniPathOverride.empty() ? DefaultSettingsIniPath() : g_iniPathOverride;
}

void SetSettingsIniPathOverride(const fs::path& file) {
    g_iniPathOverride = file;
}

fs::path LanguagesDir() {
    return g_languagesDirOverride.empty() ? SettingsIniPath().parent_path() / "languages" : g_languagesDirOverride;
}

void SetLanguagesDirOverride(const fs::path& dir) {
    g_languagesDirOverride = dir;
}

fs::path AssetDir() {
    // io::ExecutableDirectory already answers Contents/Resources inside a macOS
    // bundle, which is where the bundled read-only data ships.
    fs::path dir = io::ExecutableDirectory();
    return dir.empty() ? fs::current_path() : dir;
}

bool ResetChoicesOnce() {
    // Raised by a release that wants everyone back on its defaults. A file
    // that is new gets the mark as well, so the next launch leaves it alone.
    constexpr i32 kRound = 1;
    constexpr const char* kKey = "Viewer.ResetRound";
    constexpr std::string_view kKept[] = {"Display.Language", "Display.SoundVolume", "Display.LoopNonLooping",
                                          "Display.DefaultBackend", "Display.PreferredDevice"};
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    i32 round = 0;
    if (const std::string* s = ini.Get(kKey))
        ini::ParseInt(*s, round);
    if (round >= kRound)
        return false;
    std::vector<std::pair<std::string, std::string>> kept;
    for (const std::string_view key : kKept)
        if (const std::string* s = ini.Get(std::string(key)))
            kept.emplace_back(key, *s);
    ini.RemovePrefix("Display.");
    ini.RemovePrefix("Export.");
    for (auto& [key, value] : kept)
        ini.Set(key, std::move(value));
    ini.Set(kKey, ini::ToString(kRound));
    return ini.Save(file);
}

IoPathOverrides LoadIoPathOverrides() {
    return LoadIoPathOverrides(ProductId::Wc3);
}

IoPathOverrides LoadIoPathOverrides(ProductId game) {
    IniMap ini;
    ini.Load(SettingsIniPath());
    IoPathOverrides o;
    if (auto* s = ini.Get(IoKeyOf(game, "InstallPath")))
        o.installPath = *s;
    if (auto* s = ini.Get(IoKeyOf(game, "IgnoreCasc"))) {
        bool v = false;
        if (ParseBool(*s, v))
            o.ignoreCasc = v;
    }
    if (auto* s = ini.Get(IoKeyOf(game, "PtrBuild"))) {
        bool v = false;
        if (ParseBool(*s, v))
            o.ptrBuild = v;
    }
    if (auto* s = ini.Get(IoKeyOf(game, "IgnoreMpq"))) {
        bool v = false;
        if (ParseBool(*s, v))
            o.ignoreMpq = v;
    }
    if (auto* s = ini.Get(IoKeyOf(game, "MpqList"))) {
        o.mpqListSet = true;
        o.mpqList = SplitMpqList(*s);
    }
    if (auto* s = ini.Get(IoKeyOf(game, "Listfile")))
        o.listfilePath = *s;
    if (auto* s = ini.Get(IoKeyOf(game, "TactKeys")))
        o.tactKeyPath = *s;
    if (auto* s = ini.Get(IoKeyOf(game, "HotsInstallPath")))
        o.hotsInstallPath = *s;
    return o;
}

namespace {
SessionIoPaths g_sessionPaths;
} // namespace

void SetSessionIoPaths(SessionIoPaths paths) {
    g_sessionPaths = std::move(paths);
}

const SessionIoPaths& GetSessionIoPaths() {
    return g_sessionPaths;
}

IoPathOverrides IoPathsInEffect(ProductId game) {
    IoPathOverrides o = LoadIoPathOverrides(game);
    if (game == ProductId::Wow) {
        if (!g_sessionPaths.listfilePath.empty())
            o.listfilePath = g_sessionPaths.listfilePath;
        if (!g_sessionPaths.tactKeyPath.empty())
            o.tactKeyPath = g_sessionPaths.tactKeyPath;
    }
    if (game == ProductId::Overwatch && !g_sessionPaths.owListfilePath.empty())
        o.listfilePath = g_sessionPaths.owListfilePath;
    return o;
}

void SaveIoPathOverrides(const IoPathOverrides& overrides) {
    SaveIoPathOverrides(ProductId::Wc3, overrides);
}

void SaveIoPathOverrides(ProductId game, const IoPathOverrides& overrides) {
    const fs::path path = SettingsIniPath();
    // Round-trip existing keys so writing one game's IO section doesn't drop
    // Display, or the other games'.
    IniMap ini;
    ini.Load(path);
    ini.Set(IoKeyOf(game, "InstallPath"), overrides.installPath);
    ini.Set(IoKeyOf(game, "IgnoreCasc"), overrides.ignoreCasc ? "1" : "0");
    ini.Set(IoKeyOf(game, "IgnoreMpq"), overrides.ignoreMpq ? "1" : "0");
    // Only persist MpqList when the user has explicitly customised it —
    // omitting the key on first save means future provider versions that
    // change DefaultMpqList() are picked up automatically for these users.
    if (overrides.mpqListSet)
        ini.Set(IoKeyOf(game, "MpqList"), JoinMpqList(overrides.mpqList));
    // Single-product settings; writing them for the others would put a key in
    // a section that never reads it.
    if (GameProfileOf(game).ptrProductCode)
        ini.Set(IoKeyOf(game, "PtrBuild"), overrides.ptrBuild ? "1" : "0");
    // The page saves what it shows, which may be this run's.
    const auto save = [&](const char* key, const std::string& path, const std::string& session) {
        if (session.empty() || path != session)
            ini.Set(IoKeyOf(game, key), path);
    };
    if (game == ProductId::Wow) {
        save("Listfile", overrides.listfilePath, g_sessionPaths.listfilePath);
        save("TactKeys", overrides.tactKeyPath, g_sessionPaths.tactKeyPath);
    }
    if (game == ProductId::Overwatch)
        save("Listfile", overrides.listfilePath, g_sessionPaths.owListfilePath);
    if (game == ProductId::Sc2)
        ini.Set(IoKeyOf(game, "HotsInstallPath"), overrides.hotsInstallPath);
    ini.Save(path);
}

// Stable strings rather than the enum value: ProductId is an ABI enum whose
// numbering is not a promise the ini should depend on.
ProductId LoadIoProduct() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    if (auto* s = ini.Get(IoKeyOf("Product"))) {
        if (*s == "wow")
            return ProductId::Wow;
        if (*s == "sc2")
            return ProductId::Sc2;
        if (*s == "d3")
            return ProductId::D3;
        if (*s == "d2r")
            return ProductId::D2r;
        if (*s == "d4")
            return ProductId::D4;
        if (*s == "ow")
            return ProductId::Overwatch;
    }
    return ProductId::Wc3;
}

void SaveIoProduct(ProductId game) {
    const fs::path path = SettingsIniPath();
    IniMap ini;
    ini.Load(path);
    const char* name = "wc3";
    if (game == ProductId::Wow)
        name = "wow";
    else if (game == ProductId::Sc2)
        name = "sc2";
    else if (game == ProductId::D3)
        name = "d3";
    else if (game == ProductId::D2r)
        name = "d2r";
    else if (game == ProductId::D4)
        name = "d4";
    else if (game == ProductId::Overwatch)
        name = "ow";
    ini.Set(IoKeyOf("Product"), name);
    ini.Save(path);
}

std::string LoadMdxTexturePrefix() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    const std::string* s = ini.Get("Export.MdxTexturePrefix");
    return s ? *s : std::string{};
}

void SaveMdxTexturePrefix(const std::string& prefix) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Export.MdxTexturePrefix", prefix);
    ini.Save(file);
}

ExportPhysicsDefaults LoadExportPhysics() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    ExportPhysicsDefaults out;
    const std::string* bake = ini.Get("Export.BakePhysics");
    const std::string* keys = ini.Get("Export.M3BakedKeys");
    out.bakePhysics = bake != nullptr && *bake == "1";
    out.m3BakedKeys = keys != nullptr && *keys == "1";
    return out;
}

void SaveExportPhysics(const ExportPhysicsDefaults& defaults) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Export.BakePhysics", defaults.bakePhysics ? "1" : "0");
    ini.Set("Export.M3BakedKeys", defaults.m3BakedKeys ? "1" : "0");
    ini.Save(file);
}

void LoadExportRows(std::span<ExportRow> rows) {
    IniMap ini;
    ini.Load(SettingsIniPath());
    for (ExportRow& row : rows) {
        const std::string* s = ini.Get(std::string("Export.") + row.key);
        if (s == nullptr)
            continue;
        // strtod, not from_chars: floating-point from_chars needs macOS 26's libc++.
        char* end = nullptr;
        const f64 value = std::strtod(s->c_str(), &end);
        if (end != s->c_str() && *end == '\0' && std::isfinite(value))
            row.value = value;
    }
}

void SaveExportRows(std::span<const ExportRow> rows) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    for (const ExportRow& row : rows) {
        char text[32];
        std::snprintf(text, sizeof(text), "%.9g", row.value);
        ini.Set(std::string("Export.") + row.key, text);
    }
    ini.Save(file);
}

i32 LoadExportClothDetail() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    const std::string* detail = ini.Get("Export.ClothDetail");
    if (detail == nullptr || detail->size() != 1 || (*detail)[0] < '0' || (*detail)[0] > '4')
        return 1;
    return (*detail)[0] - '0';
}

void SaveExportClothDetail(i32 detail) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Export.ClothDetail", std::to_string(detail));
    ini.Save(file);
}

i32 LoadExportReduceBones() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    const std::string* tier = ini.Get("Export.ReduceBones");
    if (tier == nullptr || tier->size() != 1 || (*tier)[0] < '0' || (*tier)[0] > '4')
        return 0;
    return (*tier)[0] - '0';
}

void SaveExportReduceBones(i32 tier) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Export.ReduceBones", std::to_string(tier));
    ini.Save(file);
}

bool LoadTrackpadNavigation() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    const std::string* on = ini.Get("Input.TrackpadNavigation");
    return on == nullptr || *on != "0";
}

void SaveTrackpadNavigation(bool on) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Input.TrackpadNavigation", on ? "1" : "0");
    ini.Save(file);
}

namespace {
struct CameraSpeedKey {
    const char* key;
    f32 CameraSpeeds::*speed;
};
constexpr CameraSpeedKey kCameraSpeedKeys[] = {
    {"Input.CameraOrbit", &CameraSpeeds::orbit},
    {"Input.CameraPan", &CameraSpeeds::pan},
    {"Input.CameraZoom", &CameraSpeeds::zoom},
    {"Input.CameraFly", &CameraSpeeds::fly},
};
} // namespace

CameraSpeeds LoadCameraSpeeds() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    CameraSpeeds speeds;
    for (const CameraSpeedKey& entry : kCameraSpeedKeys) {
        f32 value = 1.0f;
        if (const std::string* s = ini.Get(entry.key); s && ini::ParseFloat(*s, value))
            speeds.*entry.speed = std::clamp(value, tuning::kCameraSpeedMin, tuning::kCameraSpeedMax);
    }
    return speeds;
}

void SaveCameraSpeeds(const CameraSpeeds& speeds) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    for (const CameraSpeedKey& entry : kCameraSpeedKeys)
        ini.Set(entry.key, ini::FloatToString(speeds.*entry.speed));
    ini.Save(file);
}

bool LoadOrbitSelection() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    const std::string* on = ini.Get("Input.OrbitSelection");
    return on == nullptr || *on != "0";
}

void SaveOrbitSelection(bool on) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Input.OrbitSelection", on ? "1" : "0");
    ini.Save(file);
}

std::string LoadFrameRateKey() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    const std::string* s = ini.Get("Viewer.FrameRate");
    return s ? *s : std::string();
}

void SaveFrameRateKey(const std::string& key) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Viewer.FrameRate", key);
    ini.Save(file);
}

Vector3f LoadNoMaterialColor() {
    Vector3f color{0.62f, 0.64f, 0.68f};
    IniMap ini;
    ini.Load(SettingsIniPath());
    const std::string* s = ini.Get("Edit.NoMaterialColor");
    if (!s)
        return color;
    f32 rgb[3];
    usize at = 0;
    for (i32 i = 0; i < 3; ++i) {
        const usize comma = i < 2 ? s->find(',', at) : s->size();
        if (comma == std::string::npos || !ini::ParseFloat(s->substr(at, comma - at), rgb[i]))
            return color;
        at = comma + 1;
    }
    return {std::clamp(rgb[0], 0.0f, 1.0f), std::clamp(rgb[1], 0.0f, 1.0f),
            std::clamp(rgb[2], 0.0f, 1.0f)};
}

void SaveNoMaterialColor(const Vector3f& color) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Edit.NoMaterialColor", ini::FloatToString(color.x) + "," + ini::FloatToString(color.y) +
                                        "," + ini::FloatToString(color.z));
    ini.Save(file);
}

ConversionOptimize LoadConversionOptimize() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    ConversionOptimize optimize;
    const auto read = [&](const char* key, bool& value) {
        if (const std::string* s = ini.Get(key))
            ini::ParseBool(*s, value);
    };
    read("Edit.OptimizeMeshes", optimize.meshes);
    read("Edit.OptimizeBlended", optimize.blended);
    read("Edit.OptimizeNodes", optimize.nodes);
    read("Edit.OptimizeKeepTPose", optimize.keepTPose);
    read("Edit.OptimizeMaterials", optimize.materials);
    read("Edit.OptimizeKeys", optimize.keys);
    read("Edit.OptimizeAsk", optimize.ask);
    return optimize;
}

void SaveConversionOptimize(const ConversionOptimize& optimize) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Edit.OptimizeMeshes", optimize.meshes ? "1" : "0");
    ini.Set("Edit.OptimizeBlended", optimize.blended ? "1" : "0");
    ini.Set("Edit.OptimizeNodes", optimize.nodes ? "1" : "0");
    ini.Set("Edit.OptimizeKeepTPose", optimize.keepTPose ? "1" : "0");
    ini.Set("Edit.OptimizeMaterials", optimize.materials ? "1" : "0");
    ini.Set("Edit.OptimizeKeys", optimize.keys ? "1" : "0");
    ini.Set("Edit.OptimizeAsk", optimize.ask ? "1" : "0");
    ini.Save(file);
}

Sc2EntryChoices LoadSc2EntryChoices() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    Sc2EntryChoices choices;
    const auto read = [&](const char* key, bool& value) {
        if (const std::string* s = ini.Get(key))
            ini::ParseBool(*s, value);
    };
    read("Edit.Sc2DropHelpers", choices.dropHelpers);
    read("Edit.Sc2ExactKeys", choices.exactKeys);
    read("Edit.Sc2ReduceKeys", choices.reduceKeys);
    read("Edit.Sc2RebuildLimbs", choices.rebuildLimbs);
    read("Edit.Sc2FitCurves", choices.fitCurves);
    read("Edit.Sc2Ask", choices.ask);
    return choices;
}

void SaveSc2EntryChoices(const Sc2EntryChoices& choices) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Edit.Sc2DropHelpers", choices.dropHelpers ? "1" : "0");
    ini.Set("Edit.Sc2ExactKeys", choices.exactKeys ? "1" : "0");
    ini.Set("Edit.Sc2ReduceKeys", choices.reduceKeys ? "1" : "0");
    ini.Set("Edit.Sc2RebuildLimbs", choices.rebuildLimbs ? "1" : "0");
    ini.Set("Edit.Sc2FitCurves", choices.fitCurves ? "1" : "0");
    // The entry's goals were taken out; their row goes with them.
    ini.Remove("Edit.Sc2FitGoals");
    ini.Set("Edit.Sc2Ask", choices.ask ? "1" : "0");
    ini.Save(file);
}

bool LoadShowViewCube() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    bool show = true;
    if (const std::string* s = ini.Get("Viewer.ShowViewCube"))
        ini::ParseBool(*s, show);
    return show;
}

void SaveShowViewCube(bool show) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Viewer.ShowViewCube", show ? "1" : "0");
    ini.Save(file);
}

bool LoadWelcomed() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    bool welcomed = false;
    if (const std::string* s = ini.Get("Viewer.Welcomed"))
        ini::ParseBool(*s, welcomed);
    return welcomed;
}

void SaveWelcomed() {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Viewer.Welcomed", "1");
    ini.Save(file);
}

std::string LoadLastVersion() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    const std::string* s = ini.Get("Viewer.LastVersion");
    return s ? *s : std::string();
}

void SaveLastVersion(const std::string& version) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Viewer.LastVersion", version);
    ini.Save(file);
}

std::string LoadColorThemeKey() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    const std::string* s = ini.Get("Viewer.ColorTheme");
    return s ? *s : std::string();
}

void SaveColorThemeKey(const std::string& key) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Viewer.ColorTheme", key);
    ini.Save(file);
}

std::string LoadInterfaceThemeKey() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    const std::string* s = ini.Get("Viewer.InterfaceTheme");
    return s ? *s : std::string();
}

void SaveInterfaceThemeKey(const std::string& key) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Viewer.InterfaceTheme", key);
    ini.Save(file);
}

bool LoadColouredIcons() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    const std::string* s = ini.Get("Viewer.ColouredIcons");
    return s == nullptr || *s != "0";
}

void SaveColouredIcons(bool on) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Viewer.ColouredIcons", on ? "1" : "0");
    ini.Save(file);
}

namespace {

std::vector<std::string> SplitBars(const std::string& text) {
    std::vector<std::string> out;
    usize start = 0;
    while (start <= text.size()) {
        usize bar = text.find('|', start);
        if (bar == std::string::npos)
            bar = text.size();
        if (bar > start)
            out.push_back(text.substr(start, bar - start));
        start = bar + 1;
    }
    return out;
}

std::string JoinBars(const std::vector<std::string>& items) {
    std::string out;
    for (const std::string& item : items)
        out += (out.empty() ? "" : "|") + item;
    return out;
}

} // namespace

McpSettings LoadMcpSettings() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    McpSettings settings;
    if (const std::string* s = ini.Get("Mcp.Enabled"))
        ParseBool(*s, settings.enabled);
    if (const std::string* s = ini.Get("Mcp.Port")) {
        const long port = std::strtol(s->c_str(), nullptr, 10);
        if (port > 0 && port < 65536)
            settings.port = static_cast<u16>(port);
    }
    if (const std::string* s = ini.Get("Mcp.Allowed"))
        settings.allowed = SplitBars(*s);
    if (const std::string* s = ini.Get("Mcp.Roots"))
        settings.roots = SplitBars(*s);
    return settings;
}

void SaveMcpSettings(const McpSettings& settings) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Mcp.Enabled", settings.enabled ? "1" : "0");
    ini.Set("Mcp.Port", std::to_string(settings.port));
    ini.Set("Mcp.Allowed", JoinBars(settings.allowed));
    ini.Set("Mcp.Roots", JoinBars(settings.roots));
    ini.Save(file);
}

std::string LoadBackendNotice() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    const std::string* s = ini.Get("Viewer.BackendNotice");
    return s ? *s : std::string();
}

void SaveBackendNotice(const std::string& pair) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Viewer.BackendNotice", pair);
    ini.Save(file);
}

UpdateSettings LoadUpdateSettings() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    UpdateSettings settings;
    if (const std::string* s = ini.Get("Update.CheckAtStartup"))
        ParseBool(*s, settings.checkAtStartup);
    if (const std::string* s = ini.Get("Update.Nightly"))
        ParseBool(*s, settings.nightly);
    return settings;
}

void SaveUpdateSettings(const UpdateSettings& settings) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Update.CheckAtStartup", settings.checkAtStartup ? "1" : "0");
    ini.Set("Update.Nightly", settings.nightly ? "1" : "0");
    ini.Save(file);
}

namespace {

constexpr std::string_view kPanelPrefix = "Layout.Panel.";

} // namespace

UiLayoutSettings LoadUiLayout() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    UiLayoutSettings layout;
    if (const std::string* s = ini.Get("Layout.Rail"))
        layout.rail = SplitBars(*s);
    if (const std::string* s = ini.Get("Layout.Scale"))
        ini::ParseFloat(*s, layout.scale);
    if (!(layout.scale >= 0.25f && layout.scale <= 8.0f))
        layout.scale = 0.0f;
    for (const auto& [key, value] : ini.values) {
        if (key.size() <= kPanelPrefix.size() || std::string_view(key).substr(0, kPanelPrefix.size()) != kPanelPrefix)
            continue;
        // width,floating,x,y,w,h
        std::vector<std::string> fields;
        usize start = 0;
        while (start <= value.size()) {
            usize comma = value.find(',', start);
            if (comma == std::string::npos)
                comma = value.size();
            fields.push_back(value.substr(start, comma - start));
            start = comma + 1;
        }
        if (fields.size() != 6)
            continue;
        UiLayoutSettings::Panel panel;
        panel.workspace = key.substr(kPanelPrefix.size());
        ini::ParseFloat(fields[0], panel.width);
        ParseBool(fields[1], panel.floating);
        ini::ParseFloat(fields[2], panel.x);
        ini::ParseFloat(fields[3], panel.y);
        ini::ParseFloat(fields[4], panel.w);
        ini::ParseFloat(fields[5], panel.h);
        layout.panels.push_back(std::move(panel));
    }
    return layout;
}

void SaveUiLayout(const UiLayoutSettings& layout) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    ini.Set("Layout.Rail", JoinBars(layout.rail));
    if (layout.scale > 0.0f)
        ini.Set("Layout.Scale", ini::FloatToString(layout.scale, 2));
    ini.RemovePrefix(kPanelPrefix);
    for (const UiLayoutSettings::Panel& panel : layout.panels) {
        const auto f = [](f32 v) { return ini::FloatToString(v, 0); };
        ini.Set(std::string(kPanelPrefix) + panel.workspace, f(panel.width) + "," + (panel.floating ? "1" : "0") +
                                                                "," + f(panel.x) + "," + f(panel.y) + "," + f(panel.w) +
                                                                "," + f(panel.h));
    }
    ini.Save(file);
}

std::string LoadImGuiLayout() {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    if (!ini.imgui.empty())
        return ini.imgui;
    // Where an older build kept it: taken in once, and the old file removed
    // only when the settings file holds it.
    const fs::path legacy = file.parent_path() / "imgui.ini";
    std::ifstream in(legacy, std::ios::binary);
    if (!in)
        return {};
    ini.imgui = IniMap::NormalizeBlock(std::string(std::istreambuf_iterator<char>(in), {}));
    in.close();
    if (!ini.imgui.empty() && ini.Save(file)) {
        std::error_code ec;
        fs::remove(legacy, ec);
    }
    return ini.imgui;
}

void SaveImGuiLayout(std::string_view text) {
    const fs::path file = SettingsIniPath();
    IniMap ini;
    ini.Load(file);
    std::string block = IniMap::NormalizeBlock(text);
    // ImGui asks after a window merely moved and came back.
    if (block == ini.imgui)
        return;
    ini.imgui = std::move(block);
    ini.Save(file);
}

void ApplyIoPathOverrides(io::FileContentProvider& provider, ProductId game) {
    const IoPathOverrides o = IoPathsInEffect(game);
    // Game first: every setting below belongs to one product's slot, so
    // applying any of them before the switch would write them into whichever
    // game the provider happened to be on. Nothing here reopens anything by
    // itself — a setter that changes nothing is a no-op, and one that does
    // only marks its own game's storages for the next read to rebuild.
    provider.SetGame(game);
    provider.SetListfilePath(io::FsPathFromUtf8(o.listfilePath));
    provider.SetTactKeyPath(io::FsPathFromUtf8(o.tactKeyPath));
    provider.SetCascProductCode(CascProductCodeOf(game, o.ptrBuild));
    if (!o.installPath.empty())
        provider.SetInstallPath(o.installPath);
    if (!o.hotsInstallPath.empty())
        provider.SetHotsInstallPath(o.hotsInstallPath);
    provider.SetIgnoreCasc(o.ignoreCasc);
    provider.SetIgnoreMpq(o.ignoreMpq);
    if (o.mpqListSet)
        provider.SetMpqList(o.mpqList);
}

} // namespace whiteout::flakes
