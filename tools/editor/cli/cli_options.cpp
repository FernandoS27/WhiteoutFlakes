#include "cli/cli_options.h"

#include "backend_names.h"
#include "features/d3_visual_slots.h"
#include "io/wem/wem_profiles.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <system_error>
#include <utility>

namespace whiteout::flakes::cli {

namespace {

enum class Group : u8 { Viewer, Content, Conversion, Capture, Gates };

/// A row's values in order: `s` a string or path, `i` an integer, `f` a number.
struct Status {
    std::optional<i32> exitCode;
    std::string message;
    bool error = false;
};

using Values = std::span<const std::string>;
using Apply = Status (*)(CliOptions&, Values, std::vector<std::string>& warnings);

struct Option {
    std::string_view name;
    std::string_view alias;
    std::string_view values; ///< One kind letter per value; its length is the arity.
    Group group;
    std::string_view valueHelp;
    std::string_view help;
    Apply apply;
};

// Values reach the rows already checked against their kind (see Parse), so these
// only convert.
i32 Int(const std::string& v) {
    return std::atoi(v.c_str());
}
f32 Float(const std::string& v) {
    return static_cast<f32>(std::atof(v.c_str()));
}
std::filesystem::path Path(const std::string& v) {
    return io::FsPathFromUtf8(v);
}
/// The symbols `wem::LengthUnitSymbol` spells, as every units flag lists them.
constexpr const char* kUnitChoices = "mm | cm | m | in | ft";

std::optional<wem::AxisPreset> AxisPresetFromName(const std::string& name) {
    if (name == "y-up")
        return wem::AxisPreset::YUp;
    if (name == "z-up")
        return wem::AxisPreset::ZUpMax;
    if (name == "native")
        return wem::AxisPreset::Native;
    return std::nullopt;
}

// The whole string, with one optional sign: `-12` is a value, `12px` is not.
// from_chars reads a minus but not a plus, so the sign is skipped by hand.
bool Parses(std::string_view v, auto parsed) {
    if (!v.empty() && (v.front() == '-' || v.front() == '+'))
        v.remove_prefix(1);
    if (v.empty() || v.front() == '-' || v.front() == '+')
        return false;
    const auto [end, ec] = std::from_chars(v.data(), v.data() + v.size(), parsed);
    return ec == std::errc{} && end == v.data() + v.size();
}
bool IsInt(std::string_view v) {
    return Parses(v, i32{});
}
// Floating-point from_chars needs macOS 26's libc++; strtof also agrees with Float()'s atof.
bool IsFloat(std::string_view v) {
    const std::string s(v);
    if (s.empty() || std::isspace(static_cast<unsigned char>(s.front())))
        return false;
    char* end = nullptr;
    std::strtof(s.c_str(), &end);
    return end == s.c_str() + s.size();
}

Status Fail(i32 code, std::string message) {
    return {code, std::move(message), true};
}

Status Usage(std::string_view flag, std::string_view problem) {
    return Fail(kUsageExitCode, "[viewer] " + std::string(flag) + ": " + std::string(problem) + "\n");
}

Status ParseOwParts(std::string_view flag, std::string_view list, bool shown,
                    std::vector<std::pair<u32, bool>>& out) {
    for (std::string_view rest = list; !rest.empty();) {
        u32 part = 0;
        const char* const last = rest.data() + rest.size();
        const auto [end, error] = std::from_chars(rest.data(), last, part);
        if (error != std::errc{} || (end != last && *end != ','))
            return Usage(flag, "expected <n>[,<n>...], got '" + std::string(list) + "'");
        out.emplace_back(part, shown);
        rest.remove_prefix(std::min<usize>(rest.size(), static_cast<usize>(end - rest.data()) + 1));
    }
    return Status{};
}

#define ROW_FLAG(field) [](CliOptions& o, Values, std::vector<std::string>&) { o.field = true; return Status{}; }
#define ROW_CLEAR(field) [](CliOptions& o, Values, std::vector<std::string>&) { o.field = false; return Status{}; }
#define ROW_STRING(field) [](CliOptions& o, Values v, std::vector<std::string>&) { o.field = v[0]; return Status{}; }
#define ROW_PATH(field) [](CliOptions& o, Values v, std::vector<std::string>&) { o.field = Path(v[0]); return Status{}; }
#define ROW_INT(field) [](CliOptions& o, Values v, std::vector<std::string>&) { o.field = Int(v[0]); return Status{}; }
#define ROW_FLOAT(field) [](CliOptions& o, Values v, std::vector<std::string>&) { o.field = Float(v[0]); return Status{}; }

// clang-format off
constexpr std::array kOptions = {
    // ---- Viewer ----
    Option{"--backend", "-b", "s", Group::Viewer, "<name>", "graphics backend for this run",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (const auto api = tools::BackendFromCliName(v[0])) {
                o.backend = *api;
                return Status{};
            }
            // On Linux, d3d11/d3d12 are not built: say so rather than silently
            // overriding, so the user knows the flag did nothing useful.
            return Fail(1, "Unknown / unsupported backend: " + v[0] +
                               " (valid on this platform: " + tools::BackendCliList() + ")\n");
        }},
    Option{"--wgpu-backend", "", "s", Group::Viewer, "<name>",
        "Dawn's adapter under --backend webgpu (d3d11|d3d12|vulkan|gl|metal)", ROW_STRING(wgpuBackend)},
    Option{"--wem-profile", "", "s", Group::Viewer, "<name>",
        "open a .wem as generic|wc3_classic|wc3_reforged|wc3_definitive|wow|sc2|heroes|diablo3",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.wemProfile = io::WemProfileFromName(v[0]);
            if (o.wemProfile == wem::ProfileId::Count)
                return Fail(1, "Unknown WEM profile: " + v[0] +
                                   " (generic | wc3_classic | wc3_reforged | wc3_definitive | wow | sc2 |"
                                   " heroes | diablo3)\n");
            return Status{};
        }},
    Option{"--import-units", "", "s", Group::Viewer, "<unit>",
        "read an FBX, OBJ or glTF's numbers as mm|cm|m|in|ft instead of what the file says",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.importUnits = wem::LengthUnitFromSymbol(v[0]);
            if (!o.importUnits)
                return Fail(1, "Unknown unit: " + v[0] + " (" + kUnitChoices + ")\n");
            return Status{};
        }},
    Option{"--attach-anim", "", "s", Group::Viewer, "<file.m3a>",
        "merge an animation file into the loaded .m3 (repeatable)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.attachAnims.push_back(Path(v[0]));
            return Status{};
        }},
    Option{"--list-clips", "", "", Group::Viewer, "", "print the model's clips and where each came from, and exit",
        ROW_FLAG(listClips)},
    Option{"--show-collisions", "", "", Group::Viewer, "", "force the collision-shape overlay on",
        ROW_FLAG(showCollisions)},
    Option{"--d4-route", "", "s", Group::Viewer, "a|b",
        "Diablo IV shading: Flakes' shaders (a) or the game's programs on D3D12 (b)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] != "a" && v[0] != "b")
                return Usage("--d4-route", "expected a or b, got '" + v[0] + "'");
            o.d4RouteB = v[0] == "b";
            return Status{};
        }},
    Option{"--ow-route", "", "s", Group::Viewer, "a|b",
        "Overwatch shading: Flakes' shaders (a) or the game's programs on D3D12 (b)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] != "a" && v[0] != "b")
                return Usage("--ow-route", "expected a or b, got '" + v[0] + "'");
            o.owRouteB = v[0] == "b";
            return Status{};
        }},
    Option{"--d4-module", "", "s", Group::Viewer, "on|off",
        "Diablo IV's exact shaders under Flakes shading; off draws route A alone, for an A/B run",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] != "on" && v[0] != "off")
                return Usage("--d4-module", "expected on or off, got '" + v[0] + "'");
            o.d4Module = v[0] == "on";
            return Status{};
        }},
    Option{"--ui-shot", "", "s", Group::Viewer, "<out.png>",
        "render the UI to a PNG in a hidden window and exit", ROW_PATH(uiShot.out)},
    Option{"--ui-shot-panel", "", "s", Group::Viewer, "<panel>",
        "what --ui-shot opens first (see harness/ui_shot.h)", ROW_STRING(uiShot.panel)},
    Option{"--ui-shot-pointer", "", "ff", Group::Viewer, "<x> <y>",
        "--ui-shot: stand the pointer here, so a hover is in the picture",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.uiShot.pointer = UiShotPointer{Float(v[0]), Float(v[1])};
            return Status{};
        }},
    Option{"--ui-shot-drag", "", "ffff", Group::Viewer, "<x0> <y0> <x1> <y1>",
        "--ui-shot: hold a left drag from one point to the other in the picture",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.uiShot.drag = UiShotDrag{{Float(v[0]), Float(v[1])}, {Float(v[2]), Float(v[3])}};
            return Status{};
        }},
    Option{"--ui-shot-drop", "", "", Group::Viewer, "",
        "--ui-shot: release the drag at its end (both ends alike: a click)", ROW_FLAG(uiShot.drop)},
    Option{"--ui-shot-key", "", "s", Group::Viewer, "<key>",
        "--ui-shot: press one key first (i, shift+e, 4, escape)", ROW_STRING(uiShot.key)},
    Option{"--ui-shot-hold", "", "s", Group::Viewer, "<mods>",
        "--ui-shot: hold these through the drag (shift, ctrl, alt, shift+ctrl)", ROW_STRING(uiShot.hold)},
    Option{"--ui-shot-lang", "", "s", Group::Viewer, "<code>",
        "--ui-shot: the UI language for this shot (de, fr, ja...), whatever the settings say",
        ROW_STRING(uiShot.language)},
    Option{"--languages-dir", "", "s", Group::Viewer, "<folder>",
        "read the language packs from this folder for this run (<settings folder>/languages)",
        ROW_PATH(languagesDir)},
    Option{"--ui-shot-theme", "", "s", Group::Viewer, "<key>",
        "--ui-shot: the colour theme for this shot (aurora, traditional, columbine, blossom, lotus, fire, daybreak, "
        "canyon, coral)",
        ROW_STRING(uiShot.theme)},
    Option{"--ui-shot-interface", "", "s", Group::Viewer, "<key>",
        "--ui-shot: the interface for this shot, whatever the settings say (midnight, carbon, light)",
        ROW_STRING(uiShot.interfaceTheme)},
    Option{"--ui-shot-hand", "", "s", Group::Viewer, "<right|left>",
        "--ui-shot: which hand holds the mouse (right)", ROW_STRING(uiShot.hand)},
    Option{"--ui-shot-button", "", "s", Group::Viewer, "<left|right>",
        "--ui-shot: the drag is this button's, sent through the window as a mouse's press is",
        ROW_STRING(uiShot.button)},
    Option{"--ui-shot-width", "", "i", Group::Viewer, "<px>", "--ui-shot: the window's width (1280)",
        ROW_INT(uiShot.width)},
    Option{"--ui-shot-height", "", "i", Group::Viewer, "<px>", "--ui-shot: the window's height (800)",
        ROW_INT(uiShot.height)},
    Option{"--ui-shot-scale", "", "f", Group::Viewer, "<factor>",
        "--ui-shot: the display scale, whatever the monitor's (1)", ROW_FLOAT(uiShot.scale)},
    Option{"--ui-shot-scene", "", "", Group::Viewer, "",
        "--ui-shot: draw the model under a panel that is not an edit- one", ROW_FLAG(uiShot.scene)},
    Option{"--ui-shot-rects", "", "s", Group::Viewer, "<out.json>",
        "--ui-shot: write where each window of the frame was drawn", ROW_PATH(uiShot.rects)},
    Option{"--ui-shot-steps", "", "s", Group::Viewer, "<file>",
        "--ui-shot: walk these steps first, one a line (see harness/ui_shot.h)", ROW_PATH(uiShot.steps)},
    Option{"--ui-shot-list", "", "", Group::Viewer, "",
        "print every shot --ui-shot-panel takes, a JSON object a line, and exit", ROW_FLAG(uiShot.list)},
    Option{"--bench", "", "s", Group::Viewer, "<clip>",
        "time a clip's frames in a hidden window and exit", ROW_STRING(bench.clip)},
    Option{"--bench-frames", "", "i", Group::Viewer, "<n>", "frames --bench times (600)",
        ROW_INT(bench.frames)},
    Option{"--bench-storage", "", "s", Group::Viewer, "<archive path>",
        "--bench: open this as the Storage Explorer does, instead of a model path", ROW_STRING(bench.storagePath)},
    Option{"--bench-explorer", "", "", Group::Viewer, "",
        "--bench: open the Storage Explorer and load its thumbnails first", ROW_FLAG(bench.explorerFirst)},
    Option{"--material-preview-check", "", "", Group::Viewer, "",
        "render every material through the Materials preview in a hidden window, check it, and exit",
        ROW_FLAG(materialPreviewCheck)},
    Option{"--effect-stage-check", "", "", Group::Viewer, "",
        "run the Effects workspace's engine and stage checks in a hidden window, and exit",
        ROW_FLAG(effectStageCheck)},
    Option{"--effect-stage-case", "", "s", Group::Viewer, "<text>",
        "--effect-stage-check: only the cases whose name holds this", ROW_STRING(effectStageCase)},
    Option{"--key-map", "", "s", Group::Viewer, "<out.txt>",
        "write what every hotkey does from the --ui-shot-panel state, and exit", ROW_PATH(uiShot.keyMap)},
    Option{"--key-map-from", "", "i", Group::Viewer, "<n>", "--key-map: resume at this key", ROW_INT(uiShot.keyMapFrom)},
    Option{"--key-map-workspace", "", "s", Group::Viewer, "<key>",
        "--key-map: enter this workspace first (nodes, mesh, preview...)", ROW_STRING(uiShot.keyMapWorkspace)},
    Option{"--workspace-tour", "", "s", Group::Viewer, "<out.txt>",
        "write what each workspace switch tells the model from the --ui-shot-panel state, and exit",
        ROW_PATH(uiShot.tour)},
    Option{"--settings-round-trip", "", "s", Group::Viewer, "<out.ini>",
        "read the settings file and write it again here, and exit", ROW_PATH(settingsRoundTrip)},
    Option{"--apply-update", "", "i", Group::Viewer, "<pid>",
        "the viewer's own: install the update this exe was staged with once process <pid> exits",
        ROW_INT(applyUpdate)},
    Option{"--relaunch", "", "", Group::Viewer, "", "--apply-update: start the viewer again after",
        ROW_FLAG(relaunch)},
    Option{"--mcp-http", "", "", Group::Viewer, "",
        "serve AI agents over MCP on 127.0.0.1 for this run (Preferences sets the port)", ROW_FLAG(mcpHttp)},
    Option{"--mcp-port", "", "i", Group::Viewer, "<n>", "--mcp-http's port; 0 takes any free one (13390)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const i32 port = Int(v[0]);
            if (port < 0 || port > 65535)
                return Usage("--mcp-port", "expected 0 to 65535, got '" + v[0] + "'");
            o.mcpPort = port;
            return Status{};
        }},
    Option{"--mcp-stdio", "", "", Group::Viewer, "",
        "run hidden as an MCP server on stdin/stdout until the client closes them", ROW_FLAG(mcpStdio)},
    Option{"--mcp-test-no-token", "", "", Group::Gates, "",
        "--mcp-stdio --mcp-http: accept HTTP calls with no token (the conformance suite)",
        ROW_FLAG(mcpTestNoToken)},
    Option{"--mcp-test-iconify", "", "", Group::Gates, "",
        "--mcp-stdio: minimise the window first (calls must still run and render)", ROW_FLAG(mcpTestIconify)},
    Option{"--mcp-root", "", "s", Group::Viewer, "<dir>",
        "a folder MCP saves may write into besides the document's own (repeatable)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.mcpRoots.push_back(Path(v[0]));
            return Status{};
        }},
    Option{"--help", "-h", "", Group::Viewer, "", "print this help and exit",
        [](CliOptions&, Values, std::vector<std::string>&) { return Status{0, HelpText(), false}; }},

    // ---- Content ----
    Option{"--listfile", "", "s", Group::Content, "<file.csv>",
        "World of Warcraft `id;path` listfile for this run", ROW_STRING(listfilePath)},
    Option{"--ow-listfile", "", "s", Group::Content, "<file.csv>",
        "Overwatch `id;path` listfile for this run", ROW_STRING(owListfilePath)},
    Option{"--tact-keys", "", "s", Group::Content, "<file.txt>",
        "TACT key list for headless runs", ROW_STRING(tactKeyPath)},
    Option{"--content-root", "", "s", Group::Content, "<dir>",
        "loose asset tree searched before the archives", ROW_STRING(contentRoot)},

    // ---- Conversion ----
    Option{"--export-wem", "", "s", Group::Conversion, "<out.wem>", "write the model as WEM and exit",
        ROW_PATH(convert.wemPath)},
    Option{"--optimize", "", "", Group::Conversion, "",
        "optimize the conversion to WEM: merge meshes, drop inert nodes, merge materials",
        ROW_FLAG(optimize)},
    Option{"--export-mdx", "", "s", Group::Conversion, "<out.mdx>",
        "write it as Warcraft III and exit", ROW_PATH(convert.mdxPath)},
    Option{"--export-mdx-profile", "", "s", Group::Conversion, "<name>",
        "wc3_reforged (default) | wc3_classic | wc3_definitive",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.convert.mdx.profile = io::WemProfileFromName(v[0]);
            if (!wem::IsWc3(o.convert.mdx.profile))
                return Fail(1, "Unknown Warcraft III profile: " + v[0] +
                                   " (wc3_classic | wc3_reforged | wc3_definitive)\n");
            return Status{};
        }},
    Option{"--export-mdx-no-textures", "", "", Group::Conversion, "",
        "do not write the textures beside it", ROW_CLEAR(convert.mdx.textures)},
    Option{"--export-mdx-texture-prefix", "", "s", Group::Conversion, "<folder>",
        "put this folder in front of every custom texture path, e.g. war3mapImported\\",
        ROW_STRING(convert.mdx.texturePrefix)},
    Option{"--export-texture-size", "", "i", Group::Conversion, "<pixels>",
        "MDX and M3: the longest side of a map made from a metallic-roughness model's (Diablo IV, Overwatch, "
        "glTF): 2048 (default)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const i32 size = Int(v[0]);
            if (size < 16 || size > 8192)
                return Fail(1, "A texture size is 16 to 8192: " + std::string(v[0]) + "\n");
            o.convert.mdx.maxTextureSize = o.convert.m3.maxTextureSize = static_cast<u32>(size);
            return Status{};
        }},
    Option{"--export-all-clips", "", "", Group::Conversion, "",
        "MDX and M3: every clip of a Diablo IV model, not its movement keys (AnimKey_*) alone",
        ROW_FLAG(convert.allClips)},
    Option{"--export-mdx-effect-cards", "", "s", Group::Conversion, "<mode>",
        "WoW effect cards and multi-texture particles no layer or PRE2 can draw: flipbook "
        "(default) | smooth (smaller, its frames fade into one another) | still | off",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] == "flipbook")
                o.convert.mdx.effectCards = EffectCardBake::Flipbook;
            else if (v[0] == "smooth")
                o.convert.mdx.effectCards = EffectCardBake::Smooth;
            else if (v[0] == "still")
                o.convert.mdx.effectCards = EffectCardBake::Still;
            else if (v[0] == "off")
                o.convert.mdx.effectCards = EffectCardBake::Off;
            else
                return Fail(1, "Unknown effect-card mode: " + v[0] + " (flipbook | still | off)\n");
            return Status{};
        }},
    Option{"--export-mdx-flipbook-fps", "", "s", Group::Conversion, "<rate>",
        "baked flipbooks' frame rate: low (6) | medium (12, default) | high (24)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] == "low")
                o.convert.mdx.flipbookRate = FlipbookRate::Low;
            else if (v[0] == "medium")
                o.convert.mdx.flipbookRate = FlipbookRate::Medium;
            else if (v[0] == "high")
                o.convert.mdx.flipbookRate = FlipbookRate::High;
            else
                return Fail(1, "Unknown flipbook rate: " + v[0] + " (low | medium | high)\n");
            return Status{};
        }},
    Option{"--export-mdx-bake-quality", "", "s", Group::Conversion, "<quality>",
        "baked effect cards' resolution: high (default) | low (half each side, bicubic)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] == "high")
                o.convert.mdx.bakeQuality = BakeQuality::High;
            else if (v[0] == "low")
                o.convert.mdx.bakeQuality = BakeQuality::Low;
            else
                return Fail(1, "Unknown bake quality: " + v[0] + " (high | low)\n");
            return Status{};
        }},
    Option{"--export-mdx-particles", "", "s", Group::Conversion, "<kind>",
        "WoW particle emitters, Diablo III effects and StarCraft II particle systems in a Reforged "
        "export: pre2 (default; no D3 effect or SC2 particle system is written) | popcorn (PopcornFX)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] == "pre2")
                o.convert.mdx.particles = MdxParticles::Pre2;
            else if (v[0] == "popcorn")
                o.convert.mdx.particles = MdxParticles::PopcornFx;
            else
                return Fail(1, "Unknown particle kind: " + v[0] + " (pre2 | popcorn)\n");
            return Status{};
        }},
    Option{"--export-mdx-keep-fx-sources", "", "", Group::Conversion, "",
        "keep the PopcornFX effect sources beside the export", ROW_FLAG(convert.mdx.keepEffectSources)},
    Option{"--export-mdx-fx-files", "", "s", Group::Conversion, "<each|one>",
        "write each PopcornFX effect as a file of its own (default), or a model's effects in one",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] != "each" && v[0] != "one")
                return Fail(1, "Unknown effect files: " + v[0] + " (each | one)\n");
            o.convert.mdx.oneEffectFile = v[0] == "one";
            return Status{};
        }},
    Option{"--export-mdx-skin-profile", "", "i", Group::Conversion, "<n>",
        "the World of Warcraft skin profile written (0); Warcraft III draws every geoset it is given",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const i32 profile = Int(v[0]);
            if (profile < 0)
                return Fail(1, "A skin profile is 0 or more: " + std::string(v[0]) + "\n");
            o.convert.mdx.skinProfile = static_cast<u32>(profile);
            return Status{};
        }},
    Option{"--export-mdx-lods", "", "s", Group::Conversion, "<on|off>",
        "generate levels of detail 1-3 (the model's own setting otherwise)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] != "on" && v[0] != "off")
                return Fail(1, "--export-mdx-lods takes on or off: " + std::string(v[0]) + "\n");
            o.convert.mdx.generateLods = v[0] == "on";
            return Status{};
        }},
    Option{"--export-m3", "", "s", Group::Conversion, "<out.m3>",
        "write it as StarCraft II and exit", ROW_PATH(convert.m3Path)},
    Option{"--export-m3-profile", "", "s", Group::Conversion, "<name>", "sc2 (default) | heroes",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.convert.m3.profile = io::WemProfileFromName(v[0]);
            if (o.convert.m3.profile != wem::ProfileId::Sc2 &&
                o.convert.m3.profile != wem::ProfileId::Heroes)
                return Fail(1, "Unknown StarCraft II profile: " + v[0] + " (sc2 | heroes)\n");
            return Status{};
        }},
    Option{"--export-m3-no-textures", "", "", Group::Conversion, "",
        "do not write the textures beside it", ROW_CLEAR(convert.m3.textures)},
    Option{"--export-m3-no-reflections", "", "", Group::Conversion, "",
        "Diablo IV and Overwatch: write no reflection cube of the game's", ROW_CLEAR(convert.m3.reflections)},
    Option{"--export-m3-exact-passes", "", "", Group::Conversion, "",
        "Warcraft III: a draw per pass the fold would otherwise approximate",
        ROW_FLAG(convert.m3.exactPasses)},
    Option{"--export-m3-sharpen-key", "", "", Group::Conversion, "",
        "Warcraft III: bake keyed alpha binary", ROW_FLAG(convert.m3.sharpenTeamKey)},
    Option{"--export-m3-war3-mod-textures", "", "", Group::Conversion, "",
        "Warcraft III: name War3 (Mod)'s copy of a texture where it ships the same picture",
        ROW_FLAG(convert.m3.war3ModTextures)},
    Option{"--export-m3-no-effects", "", "", Group::Conversion, "",
        "Warcraft III: write no PAR_ / RIB_", ROW_CLEAR(convert.m3.effects)},
    Option{"--export-m3-corn-effects", "", "", Group::Conversion, "",
        "Warcraft III: convert the PopcornFX effects to PAR_ (otherwise dropped)",
        ROW_FLAG(convert.m3.convertCornEffects)},
    Option{"--export-m3-child-models", "", "s", Group::Conversion, "<kind>",
        "Warcraft III: the models its attachment points carry (a building's birth and death): "
        "particles (default; written beside it, drawn by model particles) | inline (copied into "
        "it) | separate (written beside it, not drawn) | off (nor its spawned models)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] == "particles")
                o.convert.m3.childModels = ChildModels::Particles;
            else if (v[0] == "inline")
                o.convert.m3.childModels = ChildModels::Inline;
            else if (v[0] == "separate")
                o.convert.m3.childModels = ChildModels::Separate;
            else if (v[0] == "off")
                o.convert.m3.childModels = ChildModels::Off;
            else
                return Fail(1, "Unknown child model kind: " + v[0] + " (particles | inline | separate | off)\n");
            return Status{};
        }},
    Option{"--export-m3-event-objects", "", "s", Group::Conversion, "<kind>",
        "Warcraft III: its spawn (SPN) models written in where they fire, and its ground splats "
        "(SPL, FPT, UBR) as: particles (default; a flat particle) | projectors (a PROJ on the "
        "ground) | off (all left as named events)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] == "particles")
                o.convert.m3.eventObjects = EventObjects::Particles;
            else if (v[0] == "projectors")
                o.convert.m3.eventObjects = EventObjects::Projectors;
            else if (v[0] == "off")
                o.convert.m3.eventObjects = EventObjects::Off;
            else
                return Fail(1, "Unknown event object kind: " + v[0] + " (particles | projectors | off)\n");
            return Status{};
        }},
    Option{"--export-m3-no-child-models", "", "", Group::Conversion, "",
        "Warcraft III: write no attached or spawned models (--export-m3-child-models off)",
        [](CliOptions& o, Values, std::vector<std::string>&) {
            o.convert.m3.childModels = ChildModels::Off;
            return Status{};
        }},
    Option{"--export-m3-no-standard-refs", "", "", Group::Conversion, "",
        "Warcraft III: add no Ref_Origin / Ref_Overhead / Ref_Center / Ref_Target / Vol_Target",
        ROW_CLEAR(convert.m3.standardRefs)},
    Option{"--export-gltf", "", "s", Group::Conversion, "<out.glb>",
        "write it as glTF 2.0 and exit (.gltf writes JSON + .bin + images)", ROW_PATH(convert.gltfPath)},
    Option{"--export-gltf-no-textures", "", "", Group::Conversion, "",
        "leave the texture URIs unresolved", ROW_CLEAR(convert.gltf.textures)},
    Option{"--export-obj", "", "s", Group::Conversion, "<out.obj>",
        "write it as Wavefront OBJ + MTL and exit (textures beside it as PNG)",
        ROW_PATH(convert.objPath)},
    Option{"--export-obj-axes", "", "s", Group::Conversion, "<name>",
        "y-up (default) | z-up (3ds Max) | native",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const std::optional<wem::AxisPreset> axes = AxisPresetFromName(v[0]);
            if (!axes)
                return Fail(1, "Unknown axes: " + v[0] + " (y-up | z-up | native)\n");
            o.convert.obj.axes = *axes;
            return Status{};
        }},
    Option{"--export-obj-units", "", "s", Group::Conversion, "<unit>",
        "the unit the numbers are written in: m (default) | mm | cm | in | ft",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const std::optional<wem::LengthUnit> units = wem::LengthUnitFromSymbol(v[0]);
            if (!units)
                return Fail(1, "Unknown unit: " + v[0] + " (" + kUnitChoices + ")\n");
            o.convert.obj.units = *units;
            return Status{};
        }},
    Option{"--export-obj-pose", "", "s", Group::Conversion, "<clip>@<seconds>",
        "bake the geometry at a clip time; without it the bind pose, or a dressed World of Warcraft character as it opened",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const std::size_t at = v[0].rfind('@');
            if (at == std::string::npos || at == 0)
                return Fail(1, "Expected <clip>@<seconds>, got " + v[0] + "\n");
            o.convert.obj.pose = ExportPose{v[0].substr(0, at), Float(v[0].substr(at + 1))};
            return Status{};
        }},
    Option{"--export-obj-triangulate", "", "", Group::Conversion, "",
        "cut polygons into the triangles the model draws", ROW_FLAG(convert.obj.triangulate)},
    Option{"--export-obj-no-pbr", "", "", Group::Conversion, "",
        "write no Pr / Pm PBR extension statements", ROW_CLEAR(convert.obj.pbrExtension)},
    Option{"--export-obj-no-textures", "", "", Group::Conversion, "",
        "write the material references only", ROW_CLEAR(convert.obj.textures)},
    Option{"--export-3mf", "", "s", Group::Conversion, "<out.3mf>",
        "write it posed as one closed solid for a 3D printer, in millimetres, and exit (--print-* rows)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.convert.printPath = Path(v[0]);
            o.convert.print.files.threeMf = true;
            o.convert.print.files.stl = false;
            return Status{};
        }},
    Option{"--export-stl", "", "s", Group::Conversion, "<out.stl>",
        "the same as binary STL, in millimetres, and exit",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.convert.printPath = Path(v[0]);
            o.convert.print.files.threeMf = false;
            o.convert.print.files.stl = true;
            return Status{};
        }},
    Option{"--print-for", "", "s", Group::Conversion, "<any|filament|resin|powder|colour>",
        "who the print is for: sets the minimum wall (any 1.0 mm, filament 1.2, resin 0.6, powder 1.0, colour 2.0)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            for (u8 i = 0; i < static_cast<u8>(PrintFor::Count); ++i) {
                if (v[0] == ToString(static_cast<PrintFor>(i))) {
                    const PrintFiles files = o.convert.print.files;
                    ApplyPrintPreset(o.convert.print, static_cast<PrintFor>(i));
                    o.convert.print.files = files; // the command line names its own files
                    return Status{};
                }
            }
            return Fail(1, "Unknown printer: " + v[0] + " (any | filament | resin | powder | colour)\n");
        }},
    Option{"--print-pose", "", "s", Group::Conversion, "<clip>@<seconds>",
        "the pose to print, at a clip time (global loops at the same time); without it the bind pose, or a dressed "
        "World of Warcraft character as it opened",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const std::size_t at = v[0].rfind('@');
            if (at == std::string::npos || at == 0)
                return Fail(1, "Expected <clip>@<seconds>, got " + v[0] + "\n");
            const f32 seconds = Float(v[0].substr(at + 1));
            o.convert.print.pose = ExportPose{v[0].substr(0, at), seconds, seconds};
            return Status{};
        }},
    Option{"--print-height", "", "s", Group::Conversion, "<mm>", "the printed height (100)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (!IsFloat(v[0]) || Float(v[0]) <= 0.0f)
                return Fail(1, "Expected a height in millimetres, got " + v[0] + "\n");
            o.convert.print.heightMm = Float(v[0]);
            return Status{};
        }},
    Option{"--print-wall", "", "s", Group::Conversion, "<mm>", "the minimum wall a sheet is thickened to (1.0)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (!IsFloat(v[0]) || Float(v[0]) <= 0.0f)
                return Fail(1, "Expected a wall in millimetres, got " + v[0] + "\n");
            o.convert.print.wallMm = Float(v[0]);
            return Status{};
        }},
    Option{"--print-solid", "", "s", Group::Conversion, "<shells|remesh>",
        "keep the modelled surface (default) or rebuild it as one skin",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            for (u8 i = 0; i < static_cast<u8>(PrintSolid::Count); ++i) {
                if (v[0] == ToString(static_cast<PrintSolid>(i))) {
                    o.convert.print.solid = static_cast<PrintSolid>(i);
                    return Status{};
                }
            }
            return Fail(1, "Unknown solid: " + v[0] + " (shells | remesh)\n");
        }},
    Option{"--print-no-unite", "", "", Group::Conversion, "", "leave the shells overlapping as modelled",
        ROW_CLEAR(convert.print.unite)},
    Option{"--print-exact-outline", "", "", Group::Conversion, "",
        "cut keyed and blended parts along their picture exactly, not smoothed to the wall",
        ROW_FLAG(convert.print.exactOutline)},
    Option{"--print-colour", "", "s", Group::Conversion, "<texture|vertex|filaments|bodies|none>",
        "how colour reaches the 3MF (texture)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            for (u8 i = 0; i < static_cast<u8>(PrintDelivery::Count); ++i) {
                if (v[0] == ToString(static_cast<PrintDelivery>(i))) {
                    o.convert.print.colour = static_cast<PrintDelivery>(i);
                    return Status{};
                }
            }
            return Fail(1, "Unknown colour delivery: " + v[0] + " (texture | vertex | filaments | bodies | none)\n");
        }},
    Option{"--print-filaments", "", "s", Group::Conversion, "<n>", "filaments delivery: how many colours (4, up to 16)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const i32 n = std::atoi(v[0].c_str());
            if (n < 1 || n > 16)
                return Fail(1, "Expected 1 to 16 filaments, got " + v[0] + "\n");
            o.convert.print.filaments = static_cast<u32>(n);
            return Status{};
        }},
    Option{"--print-filament-colours", "", "s", Group::Conversion, "<#RRGGBB,...>",
        "filaments delivery: your filaments' colours; each face takes the nearest",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.convert.print.filamentColours.clear();
            std::size_t from = 0;
            while (from <= v[0].size()) {
                const std::size_t comma = std::min(v[0].find(',', from), v[0].size());
                if (comma > from)
                    o.convert.print.filamentColours.push_back(v[0].substr(from, comma - from));
                from = comma + 1;
            }
            return Status{};
        }},
    Option{"--print-team-filament", "", "", Group::Conversion, "",
        "filaments delivery: the team colour's faces take a filament of their own",
        ROW_FLAG(convert.print.teamFilament)},
    Option{"--print-slicer-paint", "", "", Group::Conversion, "",
        "filaments delivery: also write PrusaSlicer's and Bambu Studio's face paint",
        ROW_FLAG(convert.print.slicerPaint)},
    Option{"--print-colour-detail", "", "s", Group::Conversion, "<mm>",
        "vertex colours delivery: no edge longer than this where the colour varies (0.4)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (!IsFloat(v[0]) || Float(v[0]) <= 0.0f)
                return Fail(1, "Expected a length in millimetres, got " + v[0] + "\n");
            o.convert.print.colourDetailMm = Float(v[0]);
            return Status{};
        }},
    Option{"--print-base", "", "s", Group::Conversion, "<none|round|square>", "a base under the feet (none)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            for (u8 i = 0; i < static_cast<u8>(PrintBase::Count); ++i) {
                if (v[0] == ToString(static_cast<PrintBase>(i))) {
                    o.convert.print.base = static_cast<PrintBase>(i);
                    return Status{};
                }
            }
            return Fail(1, "Unknown base: " + v[0] + " (none | round | square)\n");
        }},
    Option{"--print-also", "", "s", Group::Conversion, "<3mf,stl,glb,obj,ply>",
        "the files written beside the one named, sharing its name",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            std::size_t from = 0;
            while (from <= v[0].size()) {
                const std::size_t comma = std::min(v[0].find(',', from), v[0].size());
                const std::string name = v[0].substr(from, comma - from);
                PrintFiles& files = o.convert.print.files;
                if (name == "3mf")
                    files.threeMf = true;
                else if (name == "stl")
                    files.stl = true;
                else if (name == "glb")
                    files.glb = true;
                else if (name == "obj")
                    files.obj = true;
                else if (name == "ply")
                    files.ply = true;
                else if (!name.empty())
                    return Fail(1, "Unknown file: " + name + " (3mf, stl, glb, obj, ply)\n");
                from = comma + 1;
            }
            return Status{};
        }},
    Option{"--export-fbx", "", "s", Group::Conversion, "<out.fbx>",
        "write it as Autodesk FBX, skeleton, skin and every clip a take, and exit "
        "(textures beside it as PNG)",
        ROW_PATH(convert.fbxPath)},
    Option{"--export-fbx-axes", "", "s", Group::Conversion, "<name>",
        "y-up (default) | z-up (3ds Max) | native",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const std::optional<wem::AxisPreset> axes = AxisPresetFromName(v[0]);
            if (!axes)
                return Fail(1, "Unknown axes: " + v[0] + " (y-up | z-up | native)\n");
            o.convert.fbx.axes = *axes;
            return Status{};
        }},
    Option{"--export-fbx-units", "", "s", Group::Conversion, "<unit>",
        "the unit the file declares and its numbers are in: cm (default) | mm | m | in | ft",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const std::optional<wem::LengthUnit> units = wem::LengthUnitFromSymbol(v[0]);
            if (!units)
                return Fail(1, "Unknown unit: " + v[0] + " (" + kUnitChoices + ")\n");
            o.convert.fbx.units = *units;
            return Status{};
        }},
    Option{"--export-fbx-split-clips", "", "", Group::Conversion, "",
        "one <stem>_<clip>.fbx per clip instead of one file of takes", ROW_FLAG(convert.fbx.splitClips)},
    Option{"--export-fbx-frame-rate", "", "f", Group::Conversion, "<fps>",
        "the animation bake's samples per second (default 30)", ROW_FLOAT(convert.fbx.frameRate)},
    Option{"--export-fbx-embed-media", "", "", Group::Conversion, "",
        "put the PNG textures inside the file", ROW_FLAG(convert.fbx.embedMedia)},
    Option{"--export-fbx-version", "", "s", Group::Conversion, "<7400|7500>",
        "the FBX version written (7500 has 64-bit offsets)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] != "7400" && v[0] != "7500")
                return Fail(1, "Unsupported FBX version: " + v[0] + " (7400 | 7500)\n");
            o.convert.fbx.version = static_cast<u32>(Int(v[0]));
            return Status{};
        }},
    Option{"--export-fbx-triangulate", "", "", Group::Conversion, "",
        "cut polygons into the triangles the model draws", ROW_FLAG(convert.fbx.triangulate)},
    Option{"--export-fbx-no-textures", "", "", Group::Conversion, "",
        "write the material references only", ROW_CLEAR(convert.fbx.textures)},
    Option{"--export-reduce-keys", "", "f", Group::Conversion, "<percent>",
        "MDX and M3: reduce the written keys within this share of the model's height, as the dialog's Reduce keys",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.convert.mdx.reduceKeysPercent = o.convert.m3.reduceKeysPercent = Float(v[0]);
            return Status{};
        }},
    Option{"--export-bake-physics", "", "", Group::Conversion, "",
        "MDX, glTF, OBJ and FBX: bake the physics into every clip it moves in, as the Physics workspace does; M3: "
        "the soft bodies' clips",
        [](CliOptions& o, Values, std::vector<std::string>&) {
            o.convert.mdx.bakePhysics = o.convert.gltf.bakePhysics = o.convert.obj.bakePhysics =
                o.convert.fbx.bakePhysics = o.convert.m3.bakePhysics = o.convert.print.bakePhysics = true;
            return Status{};
        }},
    Option{"--export-cloth-detail", "", "s", Group::Conversion, "<low|medium|high|ultra|full>",
        "MDX, glTF and FBX: the bones a baked cloth goes out as (medium; full is one per particle)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            static constexpr const char* kTiers[] = {"low", "medium", "high", "ultra", "full"};
            for (std::size_t i = 0; i < std::size(kTiers); ++i) {
                if (v[0] == kTiers[i]) {
                    o.convert.mdx.clothDetail = o.convert.gltf.clothDetail = o.convert.fbx.clothDetail =
                        static_cast<wem::ClothDetail>(i);
                    return Status{};
                }
            }
            return Fail(1, "Unknown cloth detail: " + v[0] + " (low, medium, high, ultra or full)\n");
        }},
    Option{"--commit-mdx", "", "s", Group::Conversion, "<map.w3x|.w3m|.w3n|.mpq>",
        "write it as Warcraft III into an existing map (the file, or the folder it was saved as), campaign or MPQ, "
        "list it in war3map.imp, and exit",
        ROW_PATH(convert.commitMdxArchive)},
    Option{"--commit-m3", "", "s", Group::Conversion, "<map.SC2Map|.SC2Mod|.mpq>",
        "write it as StarCraft II into an existing map, mod or MPQ and exit", ROW_PATH(convert.commitM3Archive)},
    Option{"--commit-path", "", "s", Group::Conversion, "<path>",
        "the model's path inside the archive (default war3mapImported\\<name>.mdx, Assets\\Models\\<name>.m3)",
        ROW_STRING(convert.commitPath)},
    Option{"--save-m3", "", "s", Group::Conversion, "<out.m3>", "re-save an open .m3 and exit",
        ROW_PATH(convert.saveM3Path)},
    Option{"--save-m3-merge-anims", "", "", Group::Conversion, "", "fold the attached .m3a files in",
        ROW_FLAG(convert.saveM3.mergeAnimations)},
    Option{"--save-m3-sc2", "", "", Group::Conversion, "", "retarget a Heroes model for StarCraft II",
        ROW_FLAG(convert.saveM3.convertToSc2)},
    Option{"--save-m3-textures", "", "", Group::Conversion, "",
        "copy the referenced textures beside it", ROW_FLAG(convert.saveM3.textures)},
    Option{"--save-mdx", "", "s", Group::Conversion, "<out.mdx|out.mdl>",
        "re-save an open Warcraft III model (or a .wem/.gltf opened as one) and exit",
        ROW_PATH(convert.saveMdxPath)},
    Option{"--save-mdx-hive", "", "", Group::Conversion, "",
        "MDL only: the Hiveworkshop dialect", ROW_FLAG(convert.saveMdxHive)},
    Option{"--save-mdx-textures", "", "", Group::Conversion, "",
        "write the custom textures it names beside it", ROW_FLAG(convert.saveMdxTextures)},
    Option{"--save-mdx-skin-profile", "", "i", Group::Conversion, "<n>",
        "a held World of Warcraft document: the skin profile written (0)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const i32 profile = Int(v[0]);
            if (profile < 0)
                return Fail(1, "A skin profile is 0 or more: " + std::string(v[0]) + "\n");
            o.convert.saveMdxSkinProfile = static_cast<u32>(profile);
            return Status{};
        }},
    Option{"--save-mdx-lods", "", "s", Group::Conversion, "<on|off>",
        "a held document: generate levels of detail 1-3 (its own setting otherwise)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] != "on" && v[0] != "off")
                return Fail(1, "--save-mdx-lods takes on or off: " + std::string(v[0]) + "\n");
            o.convert.saveMdxLods = v[0] == "on";
            return Status{};
        }},

    // ---- Animation capture ----
    Option{"--export-anim", "", "iis", Group::Capture, "<seq> <fps> <folder>",
        "capture an animation headlessly and exit",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.capture.enabled = true;
            o.capture.sequence = Int(v[0]);
            o.capture.fps = Int(v[1]);
            o.capture.folder = Path(v[2]);
            return Status{};
        }},
    Option{"--export-recipe", "", "s", Group::Capture, "<recipe.ini>",
        "capture from a saved recipe; flags override it",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.capture.recipeFile = Path(v[0]);
            o.capture.enabled = true;
            return Status{};
        }},
    Option{"--export-clip", "", "s", Group::Capture, "<name|#index[:repeats][@speed]>",
        "queue a clip (repeatable); replaces the positional sequence",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.capture.clips.push_back(v[0]);
            return Status{};
        }},
    Option{"--export-duration", "", "i", Group::Capture, "<ms>", "fixed length; 0 is the queue's own",
        ROW_INT(capture.durationMs)},
    Option{"--export-fill", "", "s", Group::Capture, "<mode>",
        "loop-last (default) | loop-queue | hold-last",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.capture.fill = v[0] == "loop-queue"  ? ExportFill::LoopQueue
                             : v[0] == "hold-last" ? ExportFill::HoldLast
                                                   : ExportFill::LoopLast;
            return Status{};
        }},
    Option{"--export-preroll", "", "i", Group::Capture, "<ms>", "simulate before frame 0",
        ROW_INT(capture.preRollMs)},
    Option{"--export-blend", "", "i", Group::Capture, "<ms>", "cross-fade into every clip",
        ROW_INT(capture.blendMs)},
    Option{"--export-step", "", "i", Group::Capture, "<n>", "capture every Nth frame",
        ROW_INT(capture.frameStep)},
    Option{"--export-orbit", "", "f", Group::Capture, "<deg/s>", "orbit at this velocity",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.capture.orbit = true;
            o.capture.orbitDegPerSec = Float(v[0]);
            return Status{};
        }},
    Option{"--export-orbit-revs", "", "f", Group::Capture, "<n>", "orbit this many times over the capture",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.capture.orbit = true;
            o.capture.orbitRevolutions = Float(v[0]);
            return Status{};
        }},
    Option{"--export-orbit-pitch", "", "f", Group::Capture, "<deg>", "orbit pitch",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.capture.orbitPitch = Float(v[0]);
            return Status{};
        }},
    Option{"--export-orbit-dist", "", "f", Group::Capture, "<units>", "orbit distance",
        ROW_FLOAT(capture.orbitDistance)},
    Option{"--export-orbit-start", "", "f", Group::Capture, "<deg>", "orbit start yaw",
        ROW_FLOAT(capture.orbitStart)},
    Option{"--export-fit", "", "", Group::Capture, "", "fit the orbit to the model's bounds",
        ROW_FLAG(capture.orbitFit)},
    Option{"--export-subject", "", "s", Group::Capture, "<what>", "camera (default) | model",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.capture.subject = v[0] == "model" ? OrbitSubject::Model : OrbitSubject::Camera;
            return Status{};
        }},
    Option{"--export-angles", "", "i", Group::Capture, "<n>", "render N orbit angles",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.capture.orbit = true;
            o.capture.angles = Int(v[0]);
            return Status{};
        }},
    Option{"--export-sheet", "", "s", Group::Capture, "<cols|auto>", "write a sprite sheet",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            if (v[0] != "auto" && !IsInt(v[0]))
                return Usage("--export-sheet", "expected a column count or auto, got '" + v[0] + "'");
            o.capture.sheetColumns = v[0] == "auto" ? 0 : Int(v[0]);
            return Status{};
        }},
    Option{"--export-crop", "", "", Group::Capture, "", "crop every frame to the model",
        ROW_FLAG(capture.crop)},
    Option{"--export-name", "", "s", Group::Capture, "<template>", "output name template",
        ROW_STRING(capture.nameTemplate)},
    Option{"--gif", "", "", Group::Capture, "", "animated GIF",
        [](CliOptions& o, Values, std::vector<std::string>&) { o.capture.format = ExportFormat::Gif; return Status{}; }},
    Option{"--apng", "", "", Group::Capture, "", "animated PNG",
        [](CliOptions& o, Values, std::vector<std::string>&) { o.capture.format = ExportFormat::Apng; return Status{}; }},
    Option{"--webp", "", "", Group::Capture, "", "animated WebP",
        [](CliOptions& o, Values, std::vector<std::string>&) { o.capture.format = ExportFormat::Webp; return Status{}; }},
    Option{"--mp4", "", "", Group::Capture, "", "H.264 through ffmpeg",
        [](CliOptions& o, Values, std::vector<std::string>&) { o.capture.format = ExportFormat::Mp4; return Status{}; }},
    Option{"--webm", "", "", Group::Capture, "", "VP9 through ffmpeg",
        [](CliOptions& o, Values, std::vector<std::string>&) { o.capture.format = ExportFormat::WebmVp9; return Status{}; }},
    Option{"--transparent", "", "", Group::Capture, "", "key the background out",
        [](CliOptions& o, Values, std::vector<std::string>&) { o.capture.transparent = true; return Status{}; }},
    Option{"--ui", "", "", Group::Capture, "", "composite the viewer UI into each frame",
        [](CliOptions& o, Values, std::vector<std::string>&) { o.capture.captureUi = true; return Status{}; }},
    Option{"--res", "", "ii", Group::Capture, "<w> <h>", "output resolution",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.capture.resolution = std::pair{Int(v[0]), Int(v[1])};
            return Status{};
        }},
    Option{"--camera", "", "i", Group::Capture, "<index>", "capture through a model camera preset",
        ROW_INT(capture.camera)},

    // ---- Gates ----
    Option{"--headless-test", "", "", Group::Gates, "", "offscreen render smoke test", ROW_FLAG(headlessTest)},
    Option{"--multiscene-test", "", "", Group::Gates, "", "two scenes, no cross-bleed", ROW_FLAG(multiSceneTest)},
    Option{"--childmodel-check", "", "", Group::Gates, "", "PE1 Birth/Death balance", ROW_FLAG(childModelCheck)},
    Option{"--live-skin-check", "", "", Group::Gates, "", "the live skin equals a rebuild",
        ROW_FLAG(liveSkinCheck)},
    Option{"--live-geometry-check", "", "", Group::Gates, "", "a live geometry write moves one geoset",
        ROW_FLAG(liveGeometryCheck)},
    Option{"--particle-diff", "", "", Group::Gates, "", "particle trace record/check", ROW_FLAG(particleDiff)},
    Option{"--trace-record", "", "s", Group::Gates, "<file>", "--particle-diff: write a baseline",
        ROW_STRING(particleDiffOptions.recordPath)},
    Option{"--trace-check", "", "s", Group::Gates, "<file>", "--particle-diff: compare to a baseline",
        ROW_STRING(particleDiffOptions.checkPath)},
    Option{"--trace-frames", "", "i", Group::Gates, "<n>", "frames the gate harnesses capture",
        ROW_INT(traceFrames)},
    Option{"--trace-curve-tol", "", "", Group::Gates, "", "--particle-diff: curve tolerance",
        ROW_FLAG(particleDiffOptions.curveTolerance)},
    Option{"--trace-dump", "", "", Group::Gates, "", "--particle-diff: print the last frame",
        ROW_FLAG(particleDiffOptions.dump)},
    Option{"--trace-no-device", "", "", Group::Gates, "", "--particle-diff: tick with no device",
        ROW_CLEAR(particleDiffOptions.useDevice)},
    Option{"--draw-trace", "", "", Group::Gates, "", "draw trace record/check (G1/G2)", ROW_FLAG(drawTrace)},
    Option{"--draw-trace-record", "", "s", Group::Gates, "<file>", "write a trace baseline",
        ROW_STRING(drawTraceOptions.recordPath)},
    Option{"--draw-trace-check", "", "s", Group::Gates, "<file>", "compare to a trace baseline",
        ROW_STRING(drawTraceOptions.checkPath)},
    Option{"--draw-trace-golden", "", "s", Group::Gates, "<file.raw>", "record / compare the readback",
        ROW_STRING(drawTraceOptions.goldenPath)},
    Option{"--draw-trace-golden-mean", "", "i", Group::Gates, "<frames>",
        "the golden is the mean of the last N frames (a particle cloud's picture)",
        ROW_INT(drawTraceOptions.goldenMeanFrames)},
    Option{"--draw-trace-no-particles", "", "", Group::Gates, "", "draw no particles or ribbons",
        ROW_FLAG(drawTraceOptions.noParticles)},
    Option{"--draw-trace-hd", "", "", Group::Gates, "", "render HD", ROW_FLAG(drawTraceOptions.hd)},
    Option{"--draw-trace-sd-hdr", "", "", Group::Gates, "", "SD through the HDR target + tonemap",
        ROW_FLAG(drawTraceOptions.sdHdr)},
    Option{"--draw-trace-debug-view", "", "i", Group::Gates, "<view>", "a DebugView value",
        ROW_INT(drawTraceOptions.debugView)},
    Option{"--draw-trace-edges", "", "", Group::Gates, "", "every geoset's edges over the view",
        ROW_FLAG(drawTraceOptions.edges)},
    Option{"--draw-trace-select", "", "i", Group::Gates, "<stride>", "select every Nth vertex/face",
        ROW_INT(drawTraceOptions.selectStride)},
    Option{"--draw-trace-mark", "", "s", Group::Gates, "<id[,id]>", "mark those geosets selected",
        ROW_STRING(drawTraceOptions.markGeosets)},
    Option{"--draw-trace-display", "", "s", Group::Gates, "<cage+dots+diagonals+xray>",
        "a modelling element display on every geoset", ROW_STRING(drawTraceOptions.elementDisplay)},
    Option{"--draw-trace-face-pairs", "", "", Group::Gates, "", "join triangle pairs into faces",
        ROW_FLAG(drawTraceOptions.facePairs)},
    Option{"--draw-trace-lod", "", "i", Group::Gates, "<level>", "the viewport LOD override (0)",
        ROW_INT(drawTraceOptions.lodOverride)},
    Option{"--draw-trace-edge-select", "", "i", Group::Gates, "<stride>", "select every Nth edge",
        ROW_INT(drawTraceOptions.edgeSelectStride)},
    Option{"--draw-trace-edge-mark", "", "i", Group::Gates, "<stride>",
        "mark every Nth edge as a UV mark, the next as a UV cut",
        ROW_INT(drawTraceOptions.edgeMarkStride)},
    Option{"--draw-trace-hover", "", "s", Group::Gates, "<vertex|edge|face>",
        "hover 16 elements of the first geoset", ROW_STRING(drawTraceOptions.hoverKind)},
    Option{"--draw-trace-only", "", "s", Group::Gates, "<id[,id]>", "hide every other geoset",
        ROW_STRING(drawTraceOptions.onlyGeosets)},
    Option{"--draw-trace-weights", "", "s", Group::Gates, "<view[:node]>", "a weight view",
        ROW_STRING(drawTraceOptions.weightView)},
    Option{"--draw-trace-ghosts", "", "", Group::Gates, "", "draw source-hidden geosets as ghosts",
        ROW_FLAG(drawTraceOptions.ghosts)},
    Option{"--draw-trace-unlit", "", "", Group::Gates, "", "draw odd geosets unlit",
        ROW_FLAG(drawTraceOptions.unlitOddGeosets)},
    Option{"--no-cloth-deform", "", "", Group::Gates, "", "leave cloth geosets on their skinning",
        ROW_FLAG(drawTraceOptions.noClothDeform)},
    Option{"--draw-trace-no-refraction", "", "", Group::Gates, "", "WoW refraction pass off",
        ROW_FLAG(drawTraceOptions.noRefraction)},
    Option{"--draw-trace-refraction-mask", "", "", Group::Gates, "", "show the refraction mask",
        ROW_FLAG(drawTraceOptions.refractionMask)},
    Option{"--draw-trace-no-distortion", "", "", Group::Gates, "", "Diablo III distortion off",
        ROW_FLAG(drawTraceOptions.noDistortion)},
    Option{"--draw-trace-distortion-buffer", "", "", Group::Gates, "", "show the distortion buffer",
        ROW_FLAG(drawTraceOptions.distortionBuffer)},
    Option{"--draw-trace-no-multitex", "", "", Group::Gates, "", "WoW particles on the plain program, not 12.1's",
        ROW_FLAG(drawTraceOptions.noMultiTex)},
    Option{"--draw-trace-no-depth-effects", "", "", Group::Gates, "", "WoW depth copy and soft edges off",
        ROW_FLAG(drawTraceOptions.noDepthEffects)},
    Option{"--draw-trace-debug-light", "", "", Group::Gates, "", "one scripted point light",
        ROW_FLAG(drawTraceOptions.debugLight)},
    Option{"--draw-trace-shadows", "", "", Group::Gates, "", "cascade shadows on",
        ROW_FLAG(drawTraceOptions.shadows)},
    Option{"--draw-trace-fog", "", "i", Group::Gates, "<mode>", "one fixed world fog per shader mode",
        ROW_INT(drawTraceOptions.fogMode)},
    Option{"--draw-trace-tileset", "", "s", Group::Gates, "<letter>", "Warcraft III's tileset by its letter",
        ROW_STRING(drawTraceOptions.tileset)},
    Option{"--draw-trace-wc3-ao", "", "i", Group::Gates, "<method>",
        "Warcraft III HD's occlusion: 0 GTAO, 1 ASSAO, 2 ASSAO at full strength up close, 3 none",
        ROW_INT(drawTraceOptions.wc3Ao)},
    Option{"--draw-trace-wc3-aa", "", "", Group::Gates, "", "Warcraft III HD's anti-aliasing on",
        ROW_FLAG(drawTraceOptions.wc3Aa)},
    Option{"--draw-trace-wc3-ss", "", "i", Group::Gates, "<percent>", "Warcraft III HD's supersampling, 100 to 200",
        ROW_INT(drawTraceOptions.wc3Ss)},
    Option{"--draw-trace-allow-late-assets", "", "", Group::Gates, "", "do not abort on mid-capture assets",
        ROW_FLAG(drawTraceOptions.allowLateAssets)},
    Option{"--draw-trace-lazy-anim", "", "", Group::Gates, "", "stream `.anim` files",
        ROW_FLAG(drawTraceOptions.lazyAnim)},
    Option{"--draw-trace-wow-wind", "", "i", Group::Gates, "<row>", "WindSettings row for bone wind (0 = still)",
        ROW_INT(drawTraceOptions.wowWindRow)},
    Option{"--draw-trace-no-d3-retail", "", "", Group::Gates, "", "draw Diablo III passes through the viewer's own shader",
        ROW_CLEAR(drawTraceOptions.d3Retail)},
    Option{"--draw-trace-wow-light", "", "i", Group::Gates, "<row>", "Light row .m2s are lit by",
        ROW_INT(drawTraceOptions.wowLight)},
    Option{"--draw-trace-wow-time", "", "i", Group::Gates, "<minutes>", "the zone light's time of day",
        ROW_INT(drawTraceOptions.wowTime)},
    Option{"--draw-trace-wow-shadows", "", "i", Group::Gates, "<quality>", "WoW Shadow Quality, 0 (Low) to 5 (Ultra High)",
        ROW_INT(drawTraceOptions.wowShadows)},
    Option{"--draw-trace-wow-ssao", "", "i", Group::Gates, "<level>", "WoW SSAO, 0 (Off) to 4 (Ultra)",
        ROW_INT(drawTraceOptions.wowSsao)},
    Option{"--draw-trace-wow-ground-clutter", "", "i", Group::Gates, "<level>",
        "WoW ground clutter preset, 1 to 10 (detail doodads' distance and density)",
        ROW_INT(drawTraceOptions.wowGroundClutter)},
    Option{"--draw-trace-wow-water-detail", "", "i", Group::Gates, "<level>",
        "WoW waterDetail, 0 to 3 (liquids draw 0 and 1 so far)",
        ROW_INT(drawTraceOptions.wowWaterDetail)},
    Option{"--draw-trace-wow-area", "", "i", Group::Gates, "<row>", "AreaTable row: the units' ambient multiplier",
        ROW_INT(drawTraceOptions.wowArea)},
    Option{"--draw-trace-game", "", "s", Group::Gates, "<game>", "wc3 | wow | sc2 | heroes | d3 | d2r | d4 | ow: resolve SNO/ids through that install",
        ROW_STRING(drawTraceOptions.game)},
    Option{"--draw-trace-distance-tol", "", "f", Group::Gates, "<units>", "compare distances with a tolerance",
        ROW_FLOAT(drawTraceOptions.distanceTol)},
    Option{"--draw-trace-camera-distance", "", "i", Group::Gates, "<units>", "camera distance (350)",
        ROW_INT(drawTraceOptions.cameraDistance)},
    Option{"--draw-trace-camera-yaw", "", "f", Group::Gates, "<rad>", "camera yaw (0.7)",
        ROW_FLOAT(drawTraceOptions.cameraYaw)},
    Option{"--draw-trace-camera-pitch", "", "f", Group::Gates, "<rad>", "camera pitch (0.35)",
        ROW_FLOAT(drawTraceOptions.cameraPitch)},
    Option{"--draw-trace-camera-target-x", "", "f", Group::Gates, "<units>", "camera target x (0)",
        ROW_FLOAT(drawTraceOptions.cameraTargetX)},
    Option{"--draw-trace-camera-target-y", "", "f", Group::Gates, "<units>", "camera target y (0)",
        ROW_FLOAT(drawTraceOptions.cameraTargetY)},
    Option{"--draw-trace-camera-target-z", "", "f", Group::Gates, "<units>", "camera target height (50)",
        ROW_FLOAT(drawTraceOptions.cameraTargetZ)},
    Option{"--draw-trace-camera-far", "", "f", Group::Gates, "<units>", "far clip (the camera's default)",
        ROW_FLOAT(drawTraceOptions.cameraFar)},
    Option{"--draw-trace-fly", "", "f", Group::Gates, "<units/s>",
        "every instance flies along x, the camera following (0)", ROW_FLOAT(drawTraceOptions.fly)},
    Option{"--draw-trace-perturb", "", "i", Group::Gates, "<seed>", "reseed actor ids",
        ROW_INT(drawTraceOptions.perturbSeed)},
    Option{"--draw-trace-no-grid", "", "", Group::Gates, "", "draw no grid or axes",
        ROW_FLAG(drawTraceOptions.noGrid)},
    Option{"--draw-trace-seed", "", "i", Group::Gates, "<seed>", "seed every particle and PopcornFX emitter",
        ROW_INT(drawTraceOptions.particleSeed)},
    Option{"--draw-trace-background", "", "s", Group::Gates, "<r,g,b>", "the background (black)",
        ROW_STRING(drawTraceOptions.background)},
    Option{"--draw-trace-team", "", "s", Group::Gates, "<r,g,b>", "every instance's team colour (red)",
        ROW_STRING(drawTraceOptions.team)},
    Option{"--draw-trace-frames-out", "", "s", Group::Gates, "<file>",
        "every frame at 1/8 size, sRGB, 64x64 RGBA8 each", ROW_STRING(drawTraceOptions.framesOut)},
    Option{"--draw-trace-instances", "", "i", Group::Gates, "<n>", "actors spawned (3)",
        ROW_INT(drawTraceOptions.instances)},
    Option{"--draw-trace-anim", "", "s", Group::Gates, "<seq>", "start sequence (index or name)",
        ROW_STRING(drawTraceOptions.anim.sequence)},
    Option{"--draw-trace-anim-switch", "", "is", Group::Gates, "<frame> <seq>", "switch sequence at a frame",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.drawTraceOptions.anim.switchFrame = Int(v[0]);
            o.drawTraceOptions.anim.switchSequence = v[1];
            return Status{};
        }},
    Option{"--draw-trace-anim-layer", "", "is", Group::Gates, "<frame> <seq>", "layer a sequence at a frame",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.drawTraceOptions.anim.layerFrame = Int(v[0]);
            o.drawTraceOptions.anim.layerSequence = v[1];
            return Status{};
        }},
    Option{"--draw-trace-anim-blend", "", "i", Group::Gates, "<ms>", "layer blend-in",
        ROW_INT(drawTraceOptions.anim.layerBlendInMs)},
    Option{"--draw-trace-anim-weight", "", "f", Group::Gates, "<w>", "layer weight",
        ROW_FLOAT(drawTraceOptions.anim.layerWeight)},
    Option{"--draw-trace-anim-subtrack", "", "i", Group::Gates, "<index>", "layer one sub-track",
        ROW_INT(drawTraceOptions.anim.layerSubtrack)},
    Option{"--draw-trace-anim-no-globals", "", "", Group::Gates, "", "silence global loops",
        ROW_FLAG(drawTraceOptions.anim.noGlobals)},
    Option{"--draw-trace-anim-list", "", "", Group::Gates, "", "print the sequence table and stop",
        ROW_FLAG(drawTraceOptions.anim.list)},
    Option{"--draw-trace-particle-list", "", "", Group::Gates, "", "print every PAR_ and stop",
        ROW_FLAG(drawTraceOptions.anim.particleList)},
    Option{"--draw-trace-attach-list", "", "", Group::Gates, "", "print every ATT_ after frame 0",
        ROW_FLAG(drawTraceOptions.anim.attachList)},
    Option{"--draw-trace-ribbon-list", "", "", Group::Gates, "", "print every RIB_ and stop",
        ROW_FLAG(drawTraceOptions.anim.ribbonList)},
    Option{"--draw-trace-anim-probe", "", "", Group::Gates, "", "print skinning plumbing and pose hashes",
        ROW_FLAG(drawTraceOptions.anim.probe)},
    Option{"--draw-trace-solvers", "", "", Group::Gates, "", "pose solvers on, with a ground plane",
        ROW_FLAG(drawTraceOptions.anim.solvers)},
    Option{"--draw-trace-ragdoll", "", "", Group::Gates, "", "collapse a Diablo III or IV rig after the settle",
        ROW_FLAG(drawTraceOptions.anim.ragdoll)},
    Option{"--draw-trace-ground", "", "f", Group::Gates, "<z>", "solver ground height",
        ROW_FLOAT(drawTraceOptions.anim.groundZ)},
    Option{"--draw-trace-aim", "", "fff", Group::Gates, "<x> <y> <z>", "solver aim target, model space",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            auto& anim = o.drawTraceOptions.anim;
            anim.hasAim = true;
            anim.aim.x = Float(v[0]);
            anim.aim.y = Float(v[1]);
            anim.aim.z = Float(v[2]);
            return Status{};
        }},
    Option{"--d3-equip", "", "s", Group::Gates, "<slot>=<item>", "dress a Diablo III character (repeatable)",
        [](CliOptions& o, Values v, std::vector<std::string>& warnings) {
            const auto eq = v[0].find('=');
            if (eq == std::string::npos)
                return Status{};
            const std::string slotName = v[0].substr(0, eq);
            if (const auto slot = D3VisualSlotFromCliName(slotName))
                o.drawTraceOptions.anim.d3Equip.emplace_back(*slot, v[0].substr(eq + 1));
            else
                warnings.push_back("[dtrace] --d3-equip: bad slot '" + slotName + "'\n");
            return Status{};
        }},
    Option{"--wmo-doodad-sets", "", "s", Group::Gates, "<i,j,...>",
        "turn a .wmo's doodad sets on besides set 0",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const std::string& list = v[0];
            for (usize start = 0; start <= list.size();) {
                const usize comma = list.find(',', start);
                const usize end = comma == std::string::npos ? list.size() : comma;
                const std::string item = list.substr(start, end - start);
                if (!IsInt(item))
                    return Usage("--wmo-doodad-sets", "expected set numbers, got '" + list + "'");
                o.drawTraceOptions.anim.wmoDoodadSets.push_back(
                    static_cast<u16>(std::atoi(item.c_str())));
                start = end + 1;
            }
            return Status{};
        }},
    Option{"--d3-dye", "", "s", Group::Gates, "<slot>=<row>", "dye an equipped slot (repeatable)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const auto eq = v[0].find('=');
            if (eq == std::string::npos)
                return Status{};
            const std::string row = v[0].substr(eq + 1);
            if (!IsInt(row))
                return Usage("--d3-dye", "expected <slot>=<row> with a numeric row, got '" + v[0] + "'");
            if (const auto slot = D3VisualSlotFromCliName(v[0].substr(0, eq)))
                o.drawTraceOptions.anim.d3Dyes.emplace_back(*slot, Int(row));
            return Status{};
        }},
    Option{"--d3-sheathed", "", "", Group::Gates, "", "sheathe the equipped weapons",
        ROW_FLAG(drawTraceOptions.anim.d3Sheathed)},
    Option{"--d4-dye", "", "s", Group::Gates, "<name>", "dye a Diablo IV actor with the install's Dye of that name",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.drawTraceOptions.anim.d4Dye = v[0];
            return Status{};
        }},
    Option{"--outfit", "--d4-outfit", "s", Group::Gates, "<words>",
        "dress a Diablo or World of Warcraft player, or a Diablo IV mount or NPC: <slot>:<item>, <slot>_dye:<dye>, dye:<dye>, sheathed or item "
        "names, comma-separated; Diablo IV: tier:<n>, look:<n>, hair:, skin:<n> and the rest of the body, "
        "form:<human|werebear|werewolf>, hide_helm; Diablo III: set:<name>, stance:<name>, hair:<mesh>; Diablo II Resurrected: set:<name>, "
        "stance:<weapon class>, travel; World of Warcraft: race:<name>, body:<1|2>, class:<name>, form:<word>, "
        "<option of the body>:<choice>, <hand>_enchant:<name>, set:<name>, sheathe:<back|side|hidden>, or the game's own "
        "/customset text",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            o.drawTraceOptions.anim.outfit = v[0];
            return Status{};
        }},
    Option{"--ow-hide", "", "s", Group::Gates, "<n>[,<n>...]",
        "hide parts of an Overwatch model, by their place in its list: the body and its parts, then what it carries",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            return ParseOwParts("--ow-hide", v[0], false, o.drawTraceOptions.anim.owParts);
        }},
    Option{"--ow-show", "", "s", Group::Gates, "<n>[,<n>...]", "show parts of an Overwatch model, as --ow-hide hides them",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            return ParseOwParts("--ow-show", v[0], true, o.drawTraceOptions.anim.owParts);
        }},
    Option{"--ow-look", "", "s", Group::Gates, "<guid>", "open an Overwatch model with this look, 16 hex digits",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const std::string_view text = v[0];
            u64& look = o.drawTraceOptions.anim.owLook;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), look, 16);
            return error == std::errc{} && end == text.data() + text.size()
                       ? Status{}
                       : Usage("--ow-look", "expected 16 hex digits, got '" + std::string(text) + "'");
        }},
    Option{"--d2r-part", "", "s", Group::Gates, "<slot>=<variant>",
        "dress a Diablo II Resurrected unit: `*` is every slot, `none` empties an attachment slot (repeatable)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const auto eq = v[0].find('=');
            if (eq == std::string::npos || eq == 0 || eq + 1 == v[0].size())
                return Usage("--d2r-part", "expected <slot>=<variant>, got '" + v[0] + "'");
            o.drawTraceOptions.anim.d2rParts.emplace_back(v[0].substr(0, eq), v[0].substr(eq + 1));
            return Status{};
        }},
    Option{"--d2r-item", "", "s", Group::Gates, "<place>=<item>",
        "give a Diablo II Resurrected player an item unit file: head, rhand, lhand or shield (repeatable)",
        [](CliOptions& o, Values v, std::vector<std::string>&) {
            const auto eq = v[0].find('=');
            const std::string place = eq == std::string::npos ? v[0] : v[0].substr(0, eq);
            const i32 location = place == "head"    ? 0
                                 : place == "rhand"  ? 5
                                 : place == "lhand"  ? 6
                                 : place == "shield" ? 7
                                                     : -1;
            if (eq == std::string::npos || location < 0 || eq + 1 == v[0].size())
                return Usage("--d2r-item", "expected head|rhand|lhand|shield=<item>, got '" + v[0] + "'");
            o.drawTraceOptions.anim.d2rItems.emplace_back(location, v[0].substr(eq + 1));
            return Status{};
        }},
    Option{"--d2r-weapon-class", "", "s", Group::Gates, "<class>",
        "play a Diablo II Resurrected unit's states for a weapon class: hth, 1hs, bow, ...",
        ROW_STRING(drawTraceOptions.anim.d2rWeaponClass)},
};
// clang-format on

#undef ROW_FLAG
#undef ROW_CLEAR
#undef ROW_STRING
#undef ROW_PATH
#undef ROW_INT
#undef ROW_FLOAT

const Option* FindOption(std::string_view arg) {
    for (const Option& o : kOptions)
        if (arg == o.name || (!o.alias.empty() && arg == o.alias))
            return &o;
    return nullptr;
}

/// How many letters turn @p a into @p b: put in, taken out or changed.
usize Distance(std::string_view a, std::string_view b) {
    std::vector<usize> row(b.size() + 1);
    for (usize j = 0; j <= b.size(); ++j)
        row[j] = j;
    for (usize i = 1; i <= a.size(); ++i) {
        usize corner = std::exchange(row[0], i);
        for (usize j = 1; j <= b.size(); ++j) {
            const usize changed = corner + (a[i - 1] != b[j - 1] ? 1 : 0);
            corner = row[j];
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, changed});
        }
    }
    return row[b.size()];
}

/// The options spelled nearest @p arg, at most three of them.
std::string Closest(std::string_view arg) {
    std::vector<std::pair<usize, std::string_view>> near;
    for (const Option& o : kOptions)
        near.emplace_back(Distance(arg, o.name), o.name);
    std::stable_sort(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::string names;
    for (usize i = 0; i < std::min<usize>(near.size(), 3) && near[i].first == near[0].first; ++i)
        names += (i > 0 ? ", " : "") + std::string(near[i].second);
    return names;
}

constexpr std::string_view GroupTitle(Group g) {
    switch (g) {
    case Group::Viewer:
        return "Viewer";
    case Group::Content:
        return "Content (headless runs)";
    case Group::Conversion:
        return "Conversion";
    case Group::Capture:
        return "Animation capture";
    case Group::Gates:
        return "Gates";
    }
    return {};
}

} // namespace

ParseResult Parse(std::span<const std::string> args) {
    ParseResult result;
    CliOptions& o = result.options;
    std::vector<std::string> warnings;
    const auto flushWarnings = [&] {
        for (const std::string& w : warnings)
            result.warnings += w;
        warnings.clear();
    };

    const auto stop = [&](const Status& status) {
        flushWarnings();
        result.exitCode = status.exitCode;
        result.message = status.message;
        result.messageIsError = status.error;
        return result;
    };

    for (usize i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (const Option* option = FindOption(arg)) {
            const usize arity = option->values.size();
            if (i + arity >= args.size())
                return stop(Usage(arg, "expected " + std::string(option->valueHelp)));
            const Values values = args.subspan(i + 1, arity);
            for (usize k = 0; k < arity; ++k) {
                const std::string& value = values[k];
                // Negative numbers stay values; a double dash is the next flag,
                // which a short argument list would otherwise swallow.
                if (value.rfind("--", 0) == 0)
                    return stop(Usage(arg, "expected " + std::string(option->valueHelp) +
                                                        ", got the flag '" + value + "'"));
                const char kind = option->values[k];
                if ((kind == 'i' && !IsInt(value)) || (kind == 'f' && !IsFloat(value)))
                    return stop(Usage(arg, "'" + value + "' is not a number"));
            }
            const Status status = option->apply(o, values, warnings);
            i += arity;
            if (status.exitCode)
                return stop(status);
            continue;
        }
        // A mistyped option would open a window for a model of that name.
        if (arg.rfind("--", 0) == 0)
            return stop(Usage(arg, "no such option, the closest is " + Closest(arg) + "; --help lists them all"));
        // Anything that is not an option is a model path.
        if (o.model.empty())
            o.model = io::FsPathFromUtf8(arg);
        else
            o.extraModels.push_back(io::FsPathFromUtf8(arg));
    }
    flushWarnings();
    return result;
}

// Every option starts with a dash, and the shell passes absolute paths.
bool OnlyDocuments(std::span<const std::string> args) {
    return !args.empty() &&
           std::none_of(args.begin(), args.end(), [](const std::string& arg) { return arg.empty() || arg[0] == '-'; });
}

std::string HelpText() {
    std::string out = "Usage: WhiteoutFlakes [options] [<model-path>...]\n";
    out += "Model paths alone, while this exe's viewer is open on Windows, open as tabs of it.\n";
    for (const Group group :
         {Group::Viewer, Group::Content, Group::Conversion, Group::Capture, Group::Gates}) {
        out += "\n";
        out += GroupTitle(group);
        out += ":\n";
        for (const Option& o : kOptions) {
            if (o.group != group)
                continue;
            std::string left = "  ";
            left += o.name;
            if (!o.alias.empty()) {
                left += ", ";
                left += o.alias;
            }
            if (!o.valueHelp.empty()) {
                left += ' ';
                left += o.valueHelp;
            }
            constexpr usize kHelpColumn = 36;
            out += left;
            out += left.size() < kHelpColumn ? std::string(kHelpColumn - left.size(), ' ') : "  ";
            out += o.help;
            out += '\n';
        }
    }
    return out;
}

std::optional<ProductId> TraceGameFromName(std::string_view name) {
    if (name == "wc3")
        return ProductId::Wc3;
    if (name == "wow")
        return ProductId::Wow;
    // Heroes shares StarCraft II's product; the trace opens its install alone.
    if (name == "sc2" || name == "heroes")
        return ProductId::Sc2;
    if (name == "d3")
        return ProductId::D3;
    if (name == "d2r")
        return ProductId::D2r;
    if (name == "d4")
        return ProductId::D4;
    if (name == "ow")
        return ProductId::Overwatch;
    return std::nullopt;
}

RunMode SelectRunMode(const CliOptions& o) {
    // Whatever its pid: the staged exe must never start a viewer of its own.
    if (o.applyUpdate)
        return RunMode::ApplyUpdate;
    if (o.headlessTest)
        return RunMode::HeadlessTest;
    if (o.multiSceneTest)
        return RunMode::MultiSceneTest;
    if (o.childModelCheck)
        return RunMode::ChildModelCheck;
    if (o.liveSkinCheck)
        return RunMode::LiveSkinCheck;
    if (o.liveGeometryCheck)
        return RunMode::LiveGeometryCheck;
    if (o.particleDiff)
        return RunMode::ParticleDiff;
    if (o.drawTrace)
        return RunMode::DrawTrace;
    if (o.listClips)
        return RunMode::ListClips;
    if (o.uiShot.list)
        return RunMode::ListShots;
    if (!o.uiShot.out.empty() || !o.uiShot.keyMap.empty() || !o.uiShot.tour.empty())
        return RunMode::UiShot;
    if (!o.bench.clip.empty())
        return RunMode::FrameBench;
    if (o.materialPreviewCheck)
        return RunMode::MaterialPreviewCheck;
    if (o.effectStageCheck)
        return RunMode::EffectStageCheck;
    if (!o.settingsRoundTrip.empty())
        return RunMode::SettingsRoundTrip;
    if (!o.convert.wemPath.empty())
        return RunMode::ExportWem;
    if (!o.convert.mdxPath.empty())
        return RunMode::ExportMdx;
    if (!o.convert.m3Path.empty())
        return RunMode::ExportM3;
    if (!o.convert.gltfPath.empty())
        return RunMode::ExportGltf;
    if (!o.convert.objPath.empty())
        return RunMode::ExportObj;
    if (!o.convert.fbxPath.empty())
        return RunMode::ExportFbx;
    if (!o.convert.printPath.empty())
        return RunMode::ExportPrint;
    if (!o.convert.saveM3Path.empty())
        return RunMode::SaveM3;
    if (!o.convert.saveMdxPath.empty())
        return RunMode::SaveMdx;
    if (!o.convert.commitMdxArchive.empty())
        return RunMode::CommitMdx;
    if (!o.convert.commitM3Archive.empty())
        return RunMode::CommitM3;
    if (o.capture.enabled)
        return RunMode::CaptureAnimation;
    if (o.mcpStdio)
        return RunMode::McpStdio;
    return RunMode::Interactive;
}

} // namespace whiteout::flakes::cli
