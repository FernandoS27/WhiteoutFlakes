// M5's tools (MCP_SERVER_PLAN.md M5.3, M5.4): texture_import brings a picture
// in as the container the profile reads, and asset_find searches the names in
// the open game storages.

#include "mcp/tools.h"

#include "app/viewer_app.h"
#include "edit/commands/command_registry.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "export/texture_import.h"
#include "export/texture_io.h"
#include "io/file_content_provider.h"
#include "io/load_task.h"
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_names.h"
#include "io/ow/ow_paths.h"
#endif
#include "io/storage_browser.h"
#include "mcp/command_batch.h"
#include "session/storage_session.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>

namespace whiteout::flakes::mcp {

namespace commands = ::whiteout::flakes::edit::commands;
namespace wem = ::whiteout::models::wem;
namespace fs = std::filesystem;
namespace tx = ::whiteout::textures;

namespace {

json::Value Str(std::string_view s) {
    return json::Value::string(std::string(s));
}

ToolOutcome Done(ToolResult result) {
    ToolOutcome outcome;
    outcome.result = std::move(result);
    return outcome;
}

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return s;
}

/// [r, g, b] or [r, g, b, a], 0 to 1; any part over 1 reads the list as 0 to 255.
std::optional<Vector4f> ColourOf(const json::Value* list) {
    if (!list || !list->isArray() || list->size() < 3 || list->size() > 4)
        return std::nullopt;
    f32 part[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    bool bytes = false;
    for (usize i = 0; i < list->size(); ++i) {
        part[i] = list->at(i).asF32();
        bytes = bytes || part[i] > 1.0f;
    }
    if (bytes)
        for (usize i = 0; i < list->size(); ++i)
            part[i] /= 255.0f;
    return Vector4f{part[0], part[1], part[2], part[3]};
}

std::string Hex(const Vector4f& c) {
    char text[8];
    std::snprintf(text, sizeof(text), "%02X%02X%02X", static_cast<u32>(std::clamp(c.x, 0.0f, 1.0f) * 255.0f + 0.5f),
                  static_cast<u32>(std::clamp(c.y, 0.0f, 1.0f) * 255.0f + 0.5f),
                  static_cast<u32>(std::clamp(c.z, 0.0f, 1.0f) * 255.0f + 0.5f));
    return text;
}

/// The picture `texture_import` was given: a file read and decoded, or one made
/// here. Its stem names the texture when the call does not.
struct Picture {
    std::optional<tx::Texture> texture;
    std::string stem;
    std::string error;
};

Picture PictureOf(const json::Value& args) {
    Picture out;
    const std::string& path = args.stringOf("path");
    std::string source = args.stringOf("source");
    if (source.empty())
        source = path.empty() ? "colour" : "file";
    if (source == "file") {
        if (path.empty()) {
            out.error = "source file needs path: a picture on disk (.png, .tga, .jpg, .bmp, .dds, .blp).";
            return out;
        }
        const fs::path file = io::FsPathFromUtf8(path);
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            out.error = "Could not read '" + path + "'.";
            return out;
        }
        const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        TextureDecode decoded = DecodeTexture(bytes, io::PathToUtf8(file.extension()));
        if (!decoded.texture) {
            out.error = "'" + path + "' did not decode: " + decoded.problem + ".";
            return out;
        }
        out.texture = std::move(decoded.texture);
        out.stem = io::PathToUtf8(file.stem());
        return out;
    }
    if (source != "colour" && source != "gradient") {
        out.error = "source '" + source + "' is not one of: file, colour, gradient.";
        return out;
    }
    const std::optional<Vector4f> from = ColourOf(args.find("colour"));
    if (!from) {
        out.error = "source " + source + " needs colour: [r, g, b] or [r, g, b, a], each 0 to 1.";
        return out;
    }
    const bool gradient = source == "gradient";
    const std::optional<Vector4f> to = gradient ? ColourOf(args.find("colour_to")) : from;
    if (!to) {
        out.error = "source gradient needs colour_to: [r, g, b] or [r, g, b, a], each 0 to 1.";
        return out;
    }
    u32 size[2] = {64, 64};
    if (const json::Value* given = args.find("size"); given && given->isArray() && given->size() == 2) {
        size[0] = given->at(0).asU32(64);
        size[1] = given->at(1).asU32(64);
    }
    if (const std::string problem = TextureSizeProblem(size[0], size[1]); !problem.empty()) {
        out.error = "size " + problem;
        return out;
    }
    const bool vertical = args.stringOf("direction") != "horizontal";
    out.texture = MakeFlatTexture(size[0], size[1], *from, *to, gradient, vertical);
    out.stem = gradient ? "gradient_" + Hex(*from) + "_" + Hex(*to) : "colour_" + Hex(*from);
    return out;
}

} // namespace

ToolOutcome RunTextureImport(ToolContext& context) {
    ViewerApp& app = context.app;
    const json::Value& args = context.args;
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return Done(ErrorResult("No document is in Edit Mode. doc_new makes one; doc_open opens a file."));
    Picture picture = PictureOf(args);
    if (!picture.texture)
        return Done(ErrorResult(picture.error));

    // The container the profile reads, unless the name says which.
    const std::string fallback = session->DrawnProfile() == wem::ProfileId::Wc3Classic ? ".blp" : ".dds";
    std::string name = args.stringOf("name");
    if (name.empty())
        name = "Textures/" + picture.stem + fallback;
    std::replace(name.begin(), name.end(), '\\', '/');
    std::string ext = Lower(io::PathToUtf8(io::FsPathFromUtf8(name).extension()));
    if (ext != ".blp" && ext != ".dds") {
        name = io::PathToUtf8(io::FsPathFromUtf8(name).replace_extension(fallback));
        ext = fallback;
    }
    if (io::FsPathFromUtf8(name).is_absolute() || name.find("..") != std::string::npos)
        return Done(ErrorResult("name '" + name + "' must be a path inside the model's folder, such as "
                                "Textures/Crate.blp: it is what the model stores."));

    // Where it is written: under the document's folder, or for a new document
    // the folder the call names.
    const fs::path own = DocumentFolder(app, *session);
    std::error_code ec;
    fs::path folder = own;
    if (const std::string& given = args.stringOf("folder"); !given.empty()) {
        const fs::path asked = fs::weakly_canonical(fs::absolute(io::FsPathFromUtf8(given), ec), ec);
        if (!own.empty() && asked != fs::weakly_canonical(own, ec))
            return Done(ErrorResult("This document lives in " + io::PathToUtf8(own) +
                                    "; its textures go under that folder. Leave folder out."));
        folder = asked;
    }
    if (folder.empty())
        return Done(ErrorResult("This document has no folder yet, and a model stores a texture's path relative to "
                                "its own. Pass folder (one the agent may write into), and doc_save the model there."));
    const fs::path full = fs::weakly_canonical(folder / io::FsPathFromUtf8(name), ec);
    std::string error;
    if (!InsideAllowedFolders(context, session, full, error))
        return Done(ErrorResult(error));

    const EncodedTexture encoded = EncodeImportedTexture(*picture.texture, ext);
    if (!encoded)
        return Done(ErrorResult("The texture was not written: " + encoded.problem +
                                " Resize the picture, or make a flat one with source colour."));
    if (!WriteFileCreatingDirs(full, encoded.bytes))
        return Done(ErrorResult("Could not write '" + io::PathToUtf8(full) + "'."));
    // A new document has no folder for the viewer to find loose files in until
    // it is saved; the one it is being built in is that folder now.
    if (own.empty())
        app.Session().Provider().SetBasePath(folder);

    // The document's half, as one step: the texture, and the material that wears it.
    std::string stored = name;
    std::replace(stored.begin(), stored.end(), '/', '\\');
    const std::string label = "MCP: texture_import";
    session->BeginGroup(label);
    json::Value addArgs = json::Value::object();
    addArgs.set("path", Str(stored));
    commands::CommandResult added = Invoke(*session, *commands::Registry().Get("texture_add"), addArgs);
    const std::string texture = added.data.stringOf("handle");
    commands::CommandResult worn;
    if (added.ok) {
        if (const std::string& material = args.stringOf("material"); !material.empty()) {
            json::Value layer = json::Value::object();
            layer.set("material", Str(material));
            layer.set("texture", Str(texture));
            worn = Invoke(*session, *commands::Registry().Get("material_layer"), layer);
        } else if (args.boolOf("new_material", false)) {
            json::Value make = json::Value::object();
            make.set("texture", Str(texture));
            worn = Invoke(*session, *commands::Registry().Get("material_add"), make);
        }
    }
    if (!added.ok || !worn.error.empty()) {
        session->AbortGroup();
        return Done(ErrorResult("The file was written to " + io::PathToUtf8(full) + ", but the document was not "
                                "changed: " + (added.ok ? worn.error : added.error)));
    }
    session->EndGroup();

    json::Value out = json::Value::object();
    out.set("file", Str(io::PathToUtf8(full)));
    out.set("texture", Str(texture));
    out.set("texture_path", Str(stored));
    out.set("width", json::Value::number(picture.texture->width()));
    out.set("height", json::Value::number(picture.texture->height()));
    out.set("format", Str(ext == ".blp" ? "blp1" : "dds"));
    out.set("alpha", json::Value::boolean(HasAlpha(*picture.texture)));
    if (const std::string& made = worn.data.stringOf("handle"); !made.empty())
        out.set("material", Str(made));
    out.set("undo_label", Str(label));
    std::string text = "Wrote " + io::PathToUtf8(full) + " (" + std::to_string(picture.texture->width()) + "x" +
                       std::to_string(picture.texture->height()) + ", " + (ext == ".blp" ? "BLP1" : "DDS") +
                       ") and added texture '" + texture + "' as " + stored + ".";
    if (!worn.text.empty())
        text += " " + worn.text;
    else
        text += " material_set layer {material, texture: \"" + texture + "\"} puts it on a material.";
    return Done(TextResult(text + " Undo: \"" + label + "\".", std::move(out)));
}

// ---- asset_find ---------------------------------------------------------------------------

namespace {

/// The names one game's storages hold, listed once: listing is the slow part.
/// Main thread only, as every tool's run is.
struct AssetIndex {
    std::string key;
    std::shared_ptr<const std::vector<std::string>> names;
    bool listing = false;
};

AssetIndex& Index() {
    static AssetIndex index;
    return index;
}

const char* GameName(ProductId game) {
    switch (game) {
    case ProductId::Wc3:
        return "wc3";
    case ProductId::Wow:
        return "wow";
    case ProductId::Sc2:
        return "sc2";
    case ProductId::D3:
        return "d3";
    case ProductId::D2r:
        return "d2r";
    case ProductId::D4:
        return "d4";
    case ProductId::Overwatch:
        return "ow";
    default:
        return "none";
    }
}

bool KindMatches(const std::string& name, const std::string& kind) {
    if (kind.empty() || kind == "any")
        return true;
#if WDX_ENABLE_OVERWATCH
    // Its paths say what a file is by number, and end in `.model` as another game's do.
    if (io::OwIsCascPath(name))
        return io::Any(io::BrowseTypeOfFile(name) &
                       (kind == "texture" ? io::BrowseType::Textures : io::BrowseType::OwHero | io::BrowseType::OwModel));
#endif
    const usize dot = name.rfind('.');
    const std::string ext = dot == std::string::npos ? std::string() : Lower(name.substr(dot));
    if (kind == "texture")
        return ext == ".blp" || ext == ".dds" || ext == ".tga" || ext == ".png" || ext == ".tex" ||
               ext == ".texture";
    if (kind == "model")
        return ext == ".mdx" || ext == ".mdl" || ext == ".m3" || ext == ".m2" || ext == ".wmo" || ext == ".app" ||
               ext == ".acr" || ext == ".model";
    return true;
}

/// @p listfile: Overwatch's names, which its paths do not have in them.
ToolResult FindIn(const std::vector<std::string>& names, const json::Value& args, ProductId game,
                  const io::OwNames* listfile) {
    const auto givenTo = [&]([[maybe_unused]] const std::string& path) -> std::string_view {
#if WDX_ENABLE_OVERWATCH
        if (listfile)
            return listfile->PathOf(io::OwGuidOfPath(path));
#endif
        return {};
    };
    const std::string& query = args.stringOf("query");
    const std::string& kind = args.stringOf("kind");
    const usize limit = args.find("limit") ? std::clamp<usize>(args.u32Of("limit"), 1, 500) : 50;
    std::vector<std::string> words;
    std::istringstream split(query);
    for (std::string word; split >> word;)
        words.push_back(word);
    std::vector<const std::string*> found;
    for (const std::string& name : names) {
        if (!KindMatches(name, kind))
            continue;
        bool all = true;
        const std::string given(givenTo(name));
        for (const std::string& word : words)
            all = all && io::MatchesFilter(given.empty() ? name : name + "\\" + given, word);
        if (all)
            found.push_back(&name);
    }
    // The file's own name matching first, then the shorter paths.
    const std::string first = words.empty() ? std::string() : Lower(words.front());
    const auto ownName = [&](const std::string& name) {
        const usize slash = name.find_last_of("/\\");
        return Lower(slash == std::string::npos ? name : name.substr(slash + 1)).find(first) != std::string::npos;
    };
    std::stable_sort(found.begin(), found.end(), [&](const std::string* a, const std::string* b) {
        const bool ownA = ownName(*a);
        const bool ownB = ownName(*b);
        return ownA != ownB ? ownA : a->size() < b->size();
    });
    json::Value list = json::Value::array(), called = json::Value::object();
    for (usize i = 0; i < found.size() && i < limit; ++i) {
        std::string path = *found[i];
        if (const std::string_view given = givenTo(path); !given.empty())
            called.set(path, Str(std::string(given)));
        // As Warcraft III names its files, which is what a model stores, and
        // Diablo IV's under the root its listing leaves out, which doc_open needs.
        if (game == ProductId::Wc3 || game == ProductId::D4)
            std::replace(path.begin(), path.end(), '/', '\\');
        if (game == ProductId::D4 && !path.starts_with("base:"))
            path.insert(0, "base:");
        list.push(Str(path));
    }
    json::Value out = json::Value::object();
    out.set("game", Str(GameName(game)));
    out.set("total", json::Value::number(static_cast<f64>(found.size())));
    out.set("listed", json::Value::number(static_cast<f64>(names.size())));
    out.set("matches", std::move(list));
    if (listfile)
        out.set("names", std::move(called));
    std::string text = std::to_string(found.size()) + " of " + std::to_string(names.size()) + " " + GameName(game) +
                       " names match '" + query + "'";
    if (found.size() > limit)
        text += "; the first " + std::to_string(limit) + " are listed (limit raises it, words narrow it)";
    text += ". material_set texture_add {path} adds a texture; doc_open {path} opens a model.";
    return TextResult(std::move(text), std::move(out));
}

} // namespace

ToolOutcome RunAssetFind(ToolContext& context) {
    ViewerApp& app = context.app;
    io::FileContentProvider& provider = app.Session().Provider();
    const ProductId game = provider.Game();
    if (const std::string& wanted = context.args.stringOf("game"); !wanted.empty() && wanted != GameName(game))
        return Done(ErrorResult(std::string("The viewer reads ") + GameName(game) + "'s storages now, not " + wanted +
                                "'s: it follows the game of the model last opened. Open one of that game's models "
                                "first, or leave game out."));
    if (context.args.stringOf("query").empty())
        return Done(ErrorResult("query is required: words a name holds, such as \"footman blp\"; * and ? glob."));
    AssetIndex& index = Index();
    const std::string key = std::string(GameName(game)) + "|" + provider.InstallPath();
    if (index.names && index.key == key)
        return Done(FindIn(*index.names, context.args, game, provider.OverwatchNames().get()));
    if (index.listing)
        return Done(ErrorResult("The storage's names are still being listed for an earlier asset_find; job_status "
                                "shows it. Call again when it is done."));

    // The first search lists the storage on a task; its answer is this call's.
    index.listing = true;
    ToolOutcome outcome;
    outcome.job = context.host.StartJob("asset_find", context.owner);
    std::shared_ptr<JobState> state = outcome.job;
    auto listed = std::make_shared<std::vector<std::string>>();
    auto args = std::make_shared<json::Value>(context.args);
    ViewerApp* host = &app;
    io::FileContentProvider* source = &provider;
    app.Tasks().Run(
        "Agent: listing game files",
        [listed, source](io::ProgressMonitor& monitor) {
            monitor.Begin("Listing game files", 0);
            *listed = source->ListFiles("", true);
            return io::TaskResult::Ok();
        },
        [host, state, listed, args, key, game](const io::TaskOutcome& done) {
            AssetIndex& index = Index();
            index.listing = false;
            if (done.ok) {
                index.key = key;
                index.names = listed;
            }
            McpHost* mcp = host->Mcp();
            if (!mcp)
                return;
            const auto listfile = host->Session().Provider().OverwatchNames();
            mcp->FinishJob(state, done.ok ? FindIn(*listed, *args, game, listfile.get())
                                          : ErrorResult("Listing the storage failed; nothing was searched."));
        },
        /*cancellable=*/true, /*modal=*/false);
    return outcome;
}

} // namespace whiteout::flakes::mcp
