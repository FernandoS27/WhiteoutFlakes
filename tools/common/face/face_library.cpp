#include "face/face_library.h"

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/event_data.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <frostface/wfd/convert.h>
#include <frostface/wfd/document.h>
#include <frostface/wfd/parser.h>
#include <frostface/wfd/player.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace whiteout::flakes::face {

namespace wfd = frostface::wfd;

namespace {

// A window of reads at a time: a task thread's ReadFile waits for the host's
// next pump, so asking for one file at a time costs a frame a file.
constexpr usize kReadWindow = 128;

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool EndsWith(std::string_view s, std::string_view tail) {
    if (s.size() < tail.size())
        return false;
    for (usize i = 0; i < tail.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(s[s.size() - tail.size() + i])) !=
            std::tolower(static_cast<unsigned char>(tail[i])))
            return false;
    return true;
}

std::string_view FileName(std::string_view path) {
    const usize slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

std::string_view Stem(std::string_view path) {
    std::string_view name = FileName(path);
    const usize dot = name.rfind('.');
    return dot == std::string_view::npos ? name : name.substr(0, dot);
}

/// @p path with its last extension replaced by @p ext.
std::string WithExtension(std::string_view path, std::string_view ext) {
    const usize slash = path.find_last_of("/\\");
    const usize dot = path.rfind('.');
    const usize cut = (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) ? path.size()
                                                                                                         : dot;
    return std::string(path.substr(0, cut)) + std::string(ext);
}

/// @p path as two spellings of it compare: lowercase, '/' between folders.
std::string PathKey(std::string_view path) {
    std::string out = Lower(path);
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

std::string_view Folder(std::string_view path) {
    const usize slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? std::string_view() : path.substr(0, slash);
}

/// The stem of a set's or a model's file, without the art tier a Warcraft III
/// set has in its name (`footman_portrait.sd.animset`).
std::string_view NameOfFile(std::string_view path) {
    const std::string_view stem = Stem(path);
    return EndsWith(stem, ".sd") || EndsWith(stem, ".hd") ? stem.substr(0, stem.size() - 3) : stem;
}

/// Case ignored, and a run of digits by its value: `What2` before `What10`.
bool NaturalLess(std::string_view a, std::string_view b) {
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    usize i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (digit(a[i]) && digit(b[j])) {
            while (i < a.size() && a[i] == '0')
                ++i;
            while (j < b.size() && b[j] == '0')
                ++j;
            usize ie = i, je = j;
            while (ie < a.size() && digit(a[ie]))
                ++ie;
            while (je < b.size() && digit(b[je]))
                ++je;
            if (ie - i != je - j)
                return ie - i < je - j;
            if (const int order = a.substr(i, ie - i).compare(b.substr(j, je - j)); order != 0)
                return order < 0;
            i = ie;
            j = je;
            continue;
        }
        const int x = std::tolower(static_cast<unsigned char>(a[i]));
        const int y = std::tolower(static_cast<unsigned char>(b[j]));
        if (x != y)
            return x < y;
        ++i;
        ++j;
    }
    if (a.size() - i != b.size() - j)
        return a.size() - i < b.size() - j;
    return a < b; // `01` and `1`: one of them first, always the same
}

void SortLines(std::vector<FaceLine>& lines) {
    std::stable_sort(lines.begin(), lines.end(),
                     [](const FaceLine& a, const FaceLine& b) { return NaturalLess(a.label, b.label); });
}

void SortSets(std::vector<FaceSet>& sets) {
    std::stable_sort(sets.begin(), sets.end(), [](const FaceSet& a, const FaceSet& b) {
        if (NaturalLess(a.name, b.name) || NaturalLess(b.name, a.name))
            return NaturalLess(a.name, b.name);
        return NaturalLess(a.place, b.place);
    });
}

/// A Warcraft III set's folder, cut to the map for a campaign's:
/// `sound/dialogue/faceanimation/human01/facialanimation`.
std::string Warcraft3Place(std::string_view path) {
    constexpr std::string_view kMaps = "sound/dialogue/faceanimation/";
    constexpr std::string_view kTail = "/facialanimation";
    std::string_view folder = Folder(path);
    if (!PathKey(folder).starts_with(kMaps))
        return std::string(folder);
    folder.remove_prefix(kMaps.size());
    if (EndsWith(folder, kTail))
        folder.remove_suffix(kTail.size());
    return std::string(folder);
}

/// A StarCraft II folder cut to its mod or campaign, and what is under its
/// `sounds/` but the `vo` nearly all are in.
std::string StarCraft2Place(std::string_view folder) {
    const std::string key = PathKey(folder);
    std::string mod;
    for (const std::string_view ext : {".sc2campaign/", ".sc2mod/", ".stormmod/"}) {
        const usize at = key.find(ext);
        if (at == std::string::npos)
            continue;
        const usize slash = key.rfind('/', at);
        const usize from = slash == std::string::npos ? 0 : slash + 1;
        mod = folder.substr(from, at - from);
        break;
    }
    if (mod.empty())
        return std::string(folder);
    constexpr std::string_view kSounds = "/sounds/";
    const usize sounds = key.find(kSounds);
    if (sounds == std::string::npos)
        return mod;
    std::string_view under = folder.substr(sounds + kSounds.size());
    if (PathKey(under) == "vo")
        return mod;
    if (PathKey(under).starts_with("vo/"))
        under.remove_prefix(3);
    return mod + "/" + std::string(under);
}

/// What a StarCraft II line's name shares with the rest of its set: all but
/// its number, and the letter or two after it (`zMission_Char02_Kerrigan_014b`).
std::string_view WithoutNumber(std::string_view name) {
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    usize end = name.size();
    while (end > 0 && name.size() - end < 2 && std::isalpha(static_cast<unsigned char>(name[end - 1])))
        --end;
    if (end == 0 || !digit(name[end - 1]))
        end = name.size();
    const usize letters = end;
    while (end > 0 && digit(name[end - 1]))
        --end;
    if (end == letters)
        return name;
    while (end > 0 && (name[end - 1] == '_' || name[end - 1] == ' '))
        --end;
    return end ? name.substr(0, end) : name;
}

constexpr std::string_view kSoundExtensions[] = {".flac", ".ogg", ".mp3", ".wav"};

bool IsSoundPath(std::string_view path) {
    return std::any_of(std::begin(kSoundExtensions), std::end(kSoundExtensions),
                       [&](std::string_view ext) { return EndsWith(path, ext); });
}

/// The files a Warcraft III set name may open as, in the order the game
/// tries them: it replaces the last extension, and `_ingame` is registered first.
std::vector<std::string> Warcraft3SetCandidates(std::string_view set) {
    return {WithExtension(set, ".animset_ingame"), WithExtension(set, ".animset")};
}

/// Of @p paths, the one sharing the most of its path with @p near: the same
/// mod or campaign and locale, and beside it when it is there. Empty for none.
std::string Nearest(const std::vector<std::string>* paths, std::string_view near) {
    if (!paths)
        return {};
    const std::string* best = nullptr;
    usize bestLength = 0;
    for (const std::string& path : *paths) {
        const usize length = static_cast<usize>(
            std::mismatch(path.begin(), path.end(), near.begin(), near.end()).first - path.begin());
        if (!best || length > bestLength) {
            best = &path;
            bestLength = length;
        }
    }
    return *best;
}

/// Where a StarCraft II or Heroes path's assets folder starts: the offset of
/// its `<name>.sc2assets/` or `<name>.stormassets/` segment, and that folder's
/// extension. npos when it is in none.
std::pair<usize, std::string_view> AssetsFolder(std::string_view path) {
    const std::string lower = Lower(path);
    for (const std::string_view ext : {std::string_view(".sc2assets/"), std::string_view(".stormassets/")}) {
        const usize at = lower.find(ext);
        if (at == std::string::npos)
            continue;
        const usize slash = lower.find_last_of('/', at);
        return {slash == std::string::npos ? 0 : slash + 1, ext};
    }
    return {std::string_view::npos, {}};
}

std::string FirstRefusal(const wfd::Report& report) {
    for (const auto& entry : report.entries)
        if (entry.kind == wfd::ReportKind::Refused)
            return entry.record.empty() ? entry.message : entry.record + ": " + entry.message;
    return "refused";
}

std::shared_ptr<FaceRigFile> MakeRigFile(FaceGame game, std::string path,
                                         std::shared_ptr<const wfd::Document> doc) {
    auto file = std::make_shared<FaceRigFile>();
    file->game = game;
    file->path = std::move(path);
    file->rig = std::make_shared<wfd::FaceRig>(*doc->rig);
    if (doc->rig->playback.audioStart != wfd::AudioStart::Zero) {
        wfd::Rig authored = *doc->rig;
        authored.playback.audioStart = wfd::AudioStart::Zero;
        file->authored = std::make_shared<wfd::FaceRig>(authored);
    }
    for (const wfd::Group& group : doc->groups) {
        if (group.lines.empty())
            continue;
        // "Default" is what FaceFX calls the group nobody named.
        const bool named = !group.name.empty() && group.name != "Default";
        FaceSet set{named ? group.name : std::string(NameOfFile(file->path)),
                    std::string(FileName(file->path)),
                    file->path,
                    doc->rig->name,
                    {},
                    nullptr};
        for (const wfd::Line& line : group.lines)
            set.lines.push_back({line.name, group.name, line.name, std::string(), line.audio});
        SortLines(set.lines);
        file->ownSets.push_back(std::move(set));
    }
    file->document = std::move(doc);
    return file;
}

/// Reads @p paths a window at a time, handing each to @p each with its bytes,
/// or null when it does not open.
void ReadWindowed(io::IContentProvider& provider, std::span<const std::string> paths,
                  const LineIndex::Cancelled& cancelled,
                  const std::function<void(usize, const std::vector<u8>*)>& each) {
    for (usize base = 0; base < paths.size(); base += kReadWindow) {
        struct Slot {
            io::RequestId id = io::kInvalidRequestId;
            std::shared_ptr<std::vector<u8>> bytes;
            std::shared_ptr<bool> ok;
        };
        std::vector<Slot> window;
        const usize end = (std::min)(paths.size(), base + kReadWindow);
        window.reserve(end - base);
        for (usize i = base; i < end; ++i) {
            Slot slot;
            slot.bytes = std::make_shared<std::vector<u8>>();
            slot.ok = std::make_shared<bool>(false);
            slot.id = provider.Request(paths[i], [bytes = slot.bytes, ok = slot.ok](io::RequestResult&& r) {
                if (r.ok) {
                    *bytes = std::move(r.data);
                    *ok = true;
                }
            });
            window.push_back(std::move(slot));
        }
        for (usize k = 0; k < window.size(); ++k) {
            if (window[k].id != io::kInvalidRequestId)
                provider.Wait(window[k].id);
            each(base + k, *window[k].ok ? window[k].bytes.get() : nullptr);
        }
        // Between windows: a cancel must retire the requests in flight first.
        if (cancelled && cancelled())
            return;
    }
}

} // namespace

std::string FaceRigFile::RigName() const {
    return document && document->rig ? document->rig->name : std::string();
}

bool IsWfdPath(std::string_view path) {
    return EndsWith(path, ".wfd") || EndsWith(path, ".wfd.json");
}

std::vector<std::string> Warcraft3RigCandidates(std::string_view stored) {
    if (EndsWith(stored, ".facefx") || EndsWith(stored, ".facefx_ingame"))
        return {WithExtension(stored, ".facefx_ingame"), WithExtension(stored, ".facefx")};
    return {std::string(stored)};
}

std::vector<std::string> StarCraft2RigCandidates(std::string_view model, std::string_view controller,
                                                 std::string_view locale) {
    std::vector<std::string> out;
    std::string named;
    if (controller.empty() && !model.empty())
        named = "localizeddata/facial/" + Lower(Stem(model)) + ".fxa";
    if (controller.empty())
        controller = named;
    const auto [folder, ext] = AssetsFolder(model);
    if (folder != std::string_view::npos && !controller.empty()) {
        const std::string root(model.substr(0, folder));
        const std::string tail = "/" + std::string(controller);
        if (!locale.empty())
            out.push_back(root + Lower(locale) + std::string(ext.substr(0, ext.size() - 1)) + tail);
        out.push_back(root + "base" + std::string(ext.substr(0, ext.size() - 1)) + tail);
    }
    if (!controller.empty())
        out.emplace_back(controller);
    return out;
}

std::shared_ptr<const FaceRigFile> ReadRig(io::IContentProvider& provider, FaceGame game,
                                           std::span<const std::string> candidates, std::string* error) {
    for (const std::string& path : candidates) {
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
        if (!bytes)
            continue;
        // The first that opens is the one the game takes, read or not.
        const std::optional<wfd::GameFile> kind = wfd::gameFileFromPath(path);
        if (!kind) {
            if (error)
                *error = path + ": not a face file";
            return nullptr;
        }
        wfd::ImportResult imported = wfd::importGameFile(*bytes, *kind);
        if (!imported.document || !imported.document->rig) {
            if (error)
                *error = path + ": " + FirstRefusal(imported.report);
            return nullptr;
        }
        return MakeRigFile(game, path, std::make_shared<wfd::Document>(std::move(*imported.document)));
    }
    if (error)
        error->clear();
    return nullptr;
}

std::shared_ptr<const FaceRigFile> ReadWfdRig(const std::filesystem::path& path, std::string* error) {
    wfd::Parser parser;
    const std::u8string utf8 = path.u8string();
    std::optional<wfd::Document> document = parser.parse(std::string(utf8.begin(), utf8.end()));
    if (!document || !document->rig) {
        if (error)
            *error = parser.hasIssues() ? parser.getIssues().front() : std::string("no rig in the document");
        return nullptr;
    }
    const std::u8string name = path.filename().u8string();
    return MakeRigFile(FaceGame::Wfd, std::string(name.begin(), name.end()),
                       std::make_shared<wfd::Document>(std::move(*document)));
}

std::shared_ptr<const wfd::Document> ReadFaceDocument(
    const std::string& path, std::span<const u8> bytes, std::string* error) {
    if (IsWfdPath(path)) {
        wfd::Parser parser;
        const auto encoding = EndsWith(path, ".json") ? wfd::Encoding::Json : wfd::Encoding::Binary;
        if (auto document = parser.parse(bytes, encoding))
            return std::make_shared<wfd::Document>(std::move(*document));
        if (error)
            *error = path + ": " + (parser.hasIssues() ? parser.getIssues().front() : "invalid WFD");
    } else if (const auto kind = wfd::gameFileFromPath(path)) {
        auto imported = wfd::importGameFile(bytes, *kind);
        if (imported.document)
            return std::make_shared<wfd::Document>(std::move(*imported.document));
        if (error)
            *error = path + ": " + FirstRefusal(imported.report);
    } else if (error) {
        *error = path + ": not a face file";
    }
    return nullptr;
}

std::shared_ptr<const FaceRigFile> ReadFaceRig(
    const std::string& path, std::span<const u8> bytes, std::string* error) {
    auto document = ReadFaceDocument(path, bytes, error);
    if (!document)
        return nullptr;
    if (!document->rig) {
        if (error)
            *error = path + ": no rig in the document";
        return nullptr;
    }
    const FaceGame game = IsWfdPath(path) ? FaceGame::Wfd :
                          EndsWith(path, ".fxa") ? FaceGame::StarCraft2 : FaceGame::Warcraft3;
    return MakeRigFile(game, path, std::move(document));
}

std::shared_ptr<const wfd::Document> ReadSet(io::IContentProvider& provider, const std::string& set) {
    const std::vector<std::string> candidates =
        EndsWith(set, ".fxe") ? std::vector<std::string>{set} : Warcraft3SetCandidates(set);
    for (const std::string& path : candidates) {
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
        if (!bytes)
            continue;
        const std::optional<wfd::GameFile> kind = wfd::gameFileFromPath(path);
        if (!kind)
            return nullptr;
        wfd::ImportResult imported = wfd::importGameFile(*bytes, *kind);
        if (!imported.document)
            return nullptr;
        return std::make_shared<const wfd::Document>(std::move(*imported.document));
    }
    return nullptr;
}

std::optional<FaceSet> ReadSetFile(const std::filesystem::path& path, std::string* error) {
    const std::string utf8 = io::PathToUtf8(path);
    const auto refuse = [&](std::string why) -> std::optional<FaceSet> {
        if (error)
            *error = std::move(why);
        return std::nullopt;
    };
    std::optional<wfd::Document> document;
    if (IsWfdPath(utf8)) {
        wfd::Parser parser;
        document = parser.parse(utf8);
        if (!document)
            return refuse(parser.hasIssues() ? parser.getIssues().front() : std::string("not a WFD document"));
    } else {
        const std::optional<wfd::GameFile> kind = wfd::gameFileFromPath(utf8);
        if (!kind)
            return refuse("not a face file");
        std::ifstream in(path, std::ios::binary);
        const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        wfd::ImportResult imported = wfd::importGameFile(bytes, *kind);
        if (!imported.document)
            return refuse(FirstRefusal(imported.report));
        document = std::move(imported.document);
    }
    FaceSet set;
    set.name = NameOfFile(utf8);
    set.place = io::PathToUtf8(path.parent_path().filename());
    set.path = utf8;
    set.rig = document->rig ? document->rig->name : document->rigName;
    // Its voices sit beside it, named by the line or by the document.
    const auto voice = [&](const wfd::Line& line) {
        std::error_code ec;
        if (!line.audio.empty())
            if (const auto named = path.parent_path() / io::FsPathFromUtf8(line.audio);
                std::filesystem::is_regular_file(named, ec))
                return io::PathToUtf8(named);
        for (const std::string_view ext : kSoundExtensions)
            if (const auto beside = path.parent_path() / io::FsPathFromUtf8(line.name + std::string(ext));
                std::filesystem::is_regular_file(beside, ec))
                return io::PathToUtf8(beside);
        return std::string();
    };
    for (const wfd::Group& group : document->groups)
        for (const wfd::Line& line : group.lines)
            set.lines.push_back({line.name, group.name, line.name, std::string(), voice(line)});
    if (set.lines.empty())
        return refuse("no lines in it");
    SortLines(set.lines);
    set.document = std::make_shared<const wfd::Document>(std::move(*document));
    return set;
}

std::vector<FaceSet> GroupStarCraft2Lines(std::vector<FaceLine> lines, const std::string& rig) {
    std::vector<FaceSet> sets;
    std::unordered_map<std::string, usize> at;
    for (FaceLine& line : lines) {
        const std::string_view folder = Folder(line.set);
        const std::string_view shared = WithoutNumber(line.label);
        std::string path = std::string(folder) + "/" + Lower(shared);
        const auto [it, fresh] = at.try_emplace(path, sets.size());
        if (fresh) {
            // The line's own name keeps the case its file's has lost.
            const bool cased = Lower(line.line) == Lower(line.label);
            sets.push_back({std::string(cased ? WithoutNumber(line.line) : shared), StarCraft2Place(folder),
                            std::move(path), rig, {}, nullptr});
        }
        sets[it->second].lines.push_back(std::move(line));
    }
    for (FaceSet& set : sets)
        SortLines(set.lines);
    SortSets(sets);
    return sets;
}

namespace {

/// How near a set is to a model: 2 for its folder and 1 for its name, which a
/// campaign's sets share with the unit's and are in no folder of.
i32 NearModel(const FaceSet& set, std::string_view modelKey) {
    const std::string at = PathKey(set.path);
    const std::string_view folder = Folder(modelKey), name = NameOfFile(modelKey);
    return (!folder.empty() && Folder(at) == folder ? 2 : 0) + (!name.empty() && NameOfFile(at) == name ? 1 : 0);
}

} // namespace

bool IsSetOfModel(const FaceSet& set, std::string_view model) {
    return NearModel(set, PathKey(model)) == 3;
}

i32 DefaultSet(std::span<const FaceSet* const> sets, std::string_view model) {
    const std::string key = PathKey(model);
    i32 best = -1;
    i32 bestScore = -1;
    for (usize i = 0; i < sets.size(); ++i) {
        const i32 score = NearModel(*sets[i], key);
        if (score > bestScore ||
            (score == bestScore && sets[i]->lines.size() > sets[static_cast<usize>(best)]->lines.size())) {
            best = static_cast<i32>(i);
            bestScore = score;
        }
    }
    return best;
}

std::string LineIndex::VoiceOf(std::string_view line) const {
    const auto it = voices_.find(Lower(line));
    return it != voices_.end() ? it->second : std::string();
}

std::string LineIndex::RigFileNamed(std::string_view fileName) const {
    const auto it = rigFiles_.find(Lower(fileName));
    return it != rigFiles_.end() ? it->second : std::string();
}

usize LineIndex::LineCount() const {
    usize n = 0;
    for (const FaceSet& set : sets_)
        n += set.lines.size();
    return n;
}

LineIndex LineIndex::BuildWarcraft3(io::IContentProvider& provider, const Cancelled& cancelled,
                                    const Progress& progress) {
    LineIndex index;
    if (progress)
        progress(0, 0);
    // A set by its path without the last extension, which the game replaces.
    const auto setKey = [](std::string_view path) { return PathKey(WithExtension(path, "")); };
    const auto lineKey = [](std::string_view group, std::string_view line) {
        return Lower(group) + '\t' + Lower(line);
    };
    // The rows that play each line of each set; more than one may.
    const std::vector<io::DialogueRow> rows = io::ListDialogueRows();
    std::unordered_map<std::string, std::unordered_map<std::string, std::vector<const io::DialogueRow*>>> rowsOf;
    for (const io::DialogueRow& row : rows)
        rowsOf[setKey(row.set)][lineKey(row.group, row.line)].push_back(&row);

    const std::vector<std::string> listing = provider.ListFiles("", true);
    std::map<std::string, std::string> found;
    for (const std::string& path : listing) {
        const bool ingame = EndsWith(path, ".animset_ingame");
        if (!ingame && !EndsWith(path, ".animset"))
            continue;
        std::string& at = found[setKey(path)];
        if (at.empty() || ingame)
            at = path;
    }
    std::vector<std::string> keys, paths;
    for (auto& [key, path] : found) {
        keys.push_back(key);
        paths.push_back(std::move(path));
    }

    // The voices still to find, by the line's name.
    std::unordered_map<std::string, std::vector<std::string>> voices;
    usize done = 0;
    ReadWindowed(provider, paths, cancelled, [&](usize i, const std::vector<u8>* bytes) {
        if (progress)
            progress(++done, paths.size());
        const std::optional<wfd::GameFile> kind = bytes ? wfd::gameFileFromPath(paths[i]) : std::nullopt;
        if (!kind)
            return;
        const wfd::PeekResult peeked = wfd::peekGameFile(*bytes, *kind);
        if (!peeked.names || peeked.names->rigName.empty())
            return;
        FaceSet set;
        set.name = NameOfFile(paths[i]);
        set.place = Warcraft3Place(paths[i]);
        set.path = paths[i];
        set.rig = peeked.names->rigName;
        const auto tabled = rowsOf.find(keys[i]);
        // A table's spelling keeps the case the listing has lost.
        if (tabled != rowsOf.end() && !tabled->second.empty()) {
            const std::string& named = tabled->second.begin()->second.front()->set;
            set.name = NameOfFile(named);
            set.place = Warcraft3Place(named);
        }
        for (const wfd::GroupNames& group : peeked.names->groups)
            for (const std::string& line : group.lines) {
                if (tabled != rowsOf.end())
                    if (const auto it = tabled->second.find(lineKey(group.name, line)); it != tabled->second.end()) {
                        for (const io::DialogueRow* row : it->second)
                            set.lines.push_back({row->label, group.name, line, paths[i], row->voice});
                        continue;
                    }
                voices.try_emplace(Lower(line));
                set.lines.push_back({line, group.name, line, paths[i], std::string()});
            }
        if (set.lines.empty())
            return;
        SortLines(set.lines);
        index.sets_.push_back(std::move(set));
    });
    if (cancelled && cancelled())
        return {};
    for (const std::string& path : listing)
        if (IsSoundPath(path))
            if (const auto it = voices.find(Lower(Stem(path))); it != voices.end())
                it->second.push_back(path);
    for (FaceSet& set : index.sets_)
        for (FaceLine& line : set.lines)
            if (line.voice.empty())
                if (const auto it = voices.find(Lower(line.line)); it != voices.end() && !it->second.empty())
                    line.voice = Nearest(&it->second, set.path);
    SortSets(index.sets_);
    return index;
}

LineIndex LineIndex::BuildStarCraft2(io::IContentProvider& provider, std::string_view locale,
                                     const Cancelled& cancelled, const Progress& progress) {
    LineIndex index;
    if (progress)
        progress(0, 0);
    // A set is mounted from base and from the speech locale's assets only.
    const std::string speaks = Lower(locale);
    const auto mounted = [&](const std::string& path) {
        const auto [folder, ext] = AssetsFolder(path);
        if (speaks.empty() || folder == std::string_view::npos)
            return true;
        const std::string name = Lower(std::string_view(path).substr(folder, path.size() - folder));
        return name.starts_with("base.") || name.starts_with(speaks + ".");
    };
    const std::vector<std::string> listing = provider.ListFiles("", true);
    std::vector<std::string> sets, rigs;
    for (const std::string& path : listing) {
        if (EndsWith(path, ".fxe") && mounted(path)) {
            sets.push_back(path);
        } else if (EndsWith(path, ".fxa")) {
            index.rigFiles_[Lower(FileName(path))] = path;
            if (mounted(path))
                rigs.push_back(path);
        }
    }
    usize done = 0;
    const usize total = rigs.size() + sets.size();

    // A rig's own lines, which the game speaks by name.
    std::vector<std::pair<std::string, std::string>> ownLines; // lowercase line, its rig file
    ReadWindowed(provider, rigs, cancelled, [&](usize i, const std::vector<u8>* bytes) {
        if (progress)
            progress(++done, total);
        if (!bytes)
            return;
        const wfd::PeekResult peeked = wfd::peekGameFile(*bytes, wfd::GameFile::StarCraft2Actor);
        if (peeked.names)
            for (const wfd::GroupNames& group : peeked.names->groups)
                for (const std::string& line : group.lines)
                    ownLines.emplace_back(Lower(line), rigs[i]);
    });
    if (cancelled && cancelled())
        return {};

    // A line's voice is the `.ogg` of its name: SoundData names a line's sound
    // and its face after the line, and most sit side by side.
    std::unordered_map<std::string, std::vector<std::string>> voices;
    for (const std::string& set : sets)
        voices.emplace(Lower(Stem(set)), std::vector<std::string>{});
    for (const auto& [line, rig] : ownLines)
        voices.emplace(line, std::vector<std::string>{});
    for (const std::string& path : listing) {
        if (!EndsWith(path, ".ogg") || !mounted(path))
            continue;
        if (const auto it = voices.find(Lower(Stem(path))); it != voices.end())
            it->second.push_back(path);
    }
    const auto voiceOf = [&](const std::string& stem, std::string_view near) {
        const auto it = voices.find(stem);
        return Nearest(it != voices.end() && !it->second.empty() ? &it->second : nullptr, near);
    };
    for (const auto& [line, rig] : ownLines)
        if (!index.voices_.contains(line))
            if (std::string voice = voiceOf(line, rig); !voice.empty())
                index.voices_.emplace(line, std::move(voice));

    std::map<std::string, std::vector<FaceLine>> byRig; // lowercase rig name
    ReadWindowed(provider, sets, cancelled, [&](usize i, const std::vector<u8>* bytes) {
        if (progress)
            progress(++done, total);
        if (!bytes)
            return;
        const wfd::PeekResult peeked = wfd::peekGameFile(*bytes, wfd::GameFile::StarCraft2AnimSet);
        if (!peeked.names || peeked.names->rigName.empty())
            return;
        const std::string& path = sets[i];
        const std::string voice = voiceOf(Lower(Stem(path)), path);
        std::vector<FaceLine>& lines = byRig[Lower(peeked.names->rigName)];
        for (const wfd::GroupNames& group : peeked.names->groups)
            for (const std::string& line : group.lines)
                lines.push_back({std::string(Stem(path)), group.name, line, path, voice});
    });
    if (cancelled && cancelled())
        return {};
    for (auto& [rig, lines] : byRig)
        for (FaceSet& set : GroupStarCraft2Lines(std::move(lines), rig))
            index.sets_.push_back(std::move(set));
    SortSets(index.sets_);
    return index;
}

// 2: Warcraft III's sets are read from the locale overlays; an index of 1 was
// built without them, and is empty. 3: StarCraft II's lists the speech
// locale's sets alone; one of 2 lists every locale's. 4: StarCraft II's voices
// are files the storage lists, own lines' too; one of 3 names a set's
// neighbour, there or not. 5: lines are kept by set, and Warcraft III's are
// every set the storage lists; one of 4 has the dialogue tables' alone.
constexpr std::string_view kIndexHeader = "frostface-lines 5";

bool LineIndex::Save(const std::filesystem::path& file, std::string_view stamp) const {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out << kIndexHeader << '\n' << "stamp\t" << stamp << '\n';
    for (const FaceSet& set : sets_) {
        out << "S\t" << set.rig << '\t' << set.name << '\t' << set.place << '\t' << set.path << '\n';
        for (const FaceLine& l : set.lines)
            out << "L\t" << l.label << '\t' << l.group << '\t' << l.line << '\t' << l.set << '\t' << l.voice << '\n';
    }
    for (const auto& [name, path] : rigFiles_)
        out << "F\t" << name << '\t' << path << '\n';
    for (const auto& [line, path] : voices_)
        out << "V\t" << line << '\t' << path << '\n';
    return static_cast<bool>(out);
}

bool LineIndex::Load(const std::filesystem::path& file, std::string_view stamp, LineIndex& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return false;
    std::string header, line;
    if (!std::getline(in, header) || header != kIndexHeader || !std::getline(in, line) ||
        line != "stamp\t" + std::string(stamp))
        return false;
    LineIndex index;
    while (std::getline(in, line)) {
        std::vector<std::string> cells;
        std::stringstream fields(line);
        for (std::string cell; std::getline(fields, cell, '\t');)
            cells.push_back(std::move(cell));
        // A trailing empty cell (no voice) is not read by getline.
        if (!cells.empty() && cells[0] == "S") {
            cells.resize(5);
            index.sets_.push_back({cells[2], cells[3], cells[4], cells[1], {}, nullptr});
        } else if (!cells.empty() && cells[0] == "L" && !index.sets_.empty()) {
            cells.resize(6);
            index.sets_.back().lines.push_back({cells[1], cells[2], cells[3], cells[4], cells[5]});
        } else if (cells.size() >= 3 && cells[0] == "F") {
            index.rigFiles_[cells[1]] = cells[2];
        } else if (cells.size() >= 3 && cells[0] == "V") {
            index.voices_[cells[1]] = cells[2];
        }
    }
    out = std::move(index);
    return true;
}

} // namespace whiteout::flakes::face
