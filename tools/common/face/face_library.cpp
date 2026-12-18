#include "face/face_library.h"

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/event_data.h"

#include <frostface/wfd/convert.h>
#include <frostface/wfd/document.h>
#include <frostface/wfd/parser.h>
#include <frostface/wfd/player.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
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

std::shared_ptr<FaceRigFile> MakeRigFile(FaceGame game, std::string path, wfd::Document document) {
    auto file = std::make_shared<FaceRigFile>();
    file->game = game;
    file->path = std::move(path);
    auto doc = std::make_shared<wfd::Document>(std::move(document));
    file->rig = std::make_shared<wfd::FaceRig>(*doc->rig);
    if (doc->rig->playback.audioStart != wfd::AudioStart::Zero) {
        wfd::Rig authored = *doc->rig;
        authored.playback.audioStart = wfd::AudioStart::Zero;
        file->authored = std::make_shared<wfd::FaceRig>(authored);
    }
    for (const wfd::Group& group : doc->groups)
        for (const wfd::Line& line : group.lines)
            file->ownLines.push_back({line.name, group.name, line.name, std::string(), line.audio});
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
        return MakeRigFile(game, path, std::move(*imported.document));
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
    auto file = MakeRigFile(FaceGame::Wfd, std::string(name.begin(), name.end()), std::move(*document));
    // A WFD's lines are its own groups.
    for (FaceLine& line : file->ownLines)
        line.label = line.group + " / " + line.line;
    return file;
}

std::shared_ptr<const wfd::Document> ReadSet(io::IContentProvider& provider, FaceGame game, const std::string& set) {
    const std::vector<std::string> candidates =
        game == FaceGame::Warcraft3 ? Warcraft3SetCandidates(set) : std::vector<std::string>{set};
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

std::vector<FaceLine> LineIndex::LinesFor(std::string_view rigName) const {
    const auto it = byRig_.find(Lower(rigName));
    return it != byRig_.end() ? it->second : std::vector<FaceLine>{};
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
    for (const auto& [rig, lines] : byRig_)
        n += lines.size();
    return n;
}

LineIndex LineIndex::BuildWarcraft3(io::IContentProvider& provider, const Cancelled& cancelled,
                                    const Progress& progress) {
    LineIndex index;
    const std::vector<io::DialogueRow> rows = io::ListDialogueRows();
    // Each set once, with every row that plays from it.
    std::map<std::string, std::vector<const io::DialogueRow*>> bySet;
    for (const io::DialogueRow& row : rows)
        bySet[Lower(row.set)].push_back(&row);

    std::vector<std::string> sets;
    std::vector<std::string> paths; // the first candidate of each, then the misses' second
    sets.reserve(bySet.size());
    for (const auto& [key, setRows] : bySet) {
        sets.push_back(setRows.front()->set);
        paths.push_back(Warcraft3SetCandidates(sets.back()).front());
    }
    std::vector<std::string> opened(sets.size());
    std::vector<std::string> rigOf(sets.size());
    usize done = 0;
    const auto peek = [&](usize i, const std::vector<u8>* bytes, const std::string& path) {
        if (!bytes)
            return false;
        const std::optional<wfd::GameFile> kind = wfd::gameFileFromPath(path);
        if (!kind)
            return true;
        const wfd::PeekResult peeked = wfd::peekGameFile(*bytes, *kind);
        if (peeked.names)
            rigOf[i] = peeked.names->rigName;
        opened[i] = path;
        return true;
    };
    std::vector<usize> missed;
    ReadWindowed(provider, paths, cancelled, [&](usize i, const std::vector<u8>* bytes) {
        if (!peek(i, bytes, paths[i]))
            missed.push_back(i);
        if (progress)
            progress(++done, sets.size() + missed.size());
    });
    if (cancelled && cancelled())
        return {};
    std::vector<std::string> second;
    second.reserve(missed.size());
    for (const usize i : missed)
        second.push_back(Warcraft3SetCandidates(sets[i]).back());
    ReadWindowed(provider, second, cancelled, [&](usize k, const std::vector<u8>* bytes) {
        (void)peek(missed[k], bytes, second[k]);
        if (progress)
            progress(++done, sets.size() + missed.size());
    });

    for (usize i = 0; i < sets.size(); ++i) {
        if (rigOf[i].empty())
            continue;
        std::vector<FaceLine>& lines = index.byRig_[Lower(rigOf[i])];
        for (const io::DialogueRow* row : bySet[Lower(sets[i])])
            lines.push_back({row->label, row->group, row->line, opened[i], row->voice});
    }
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
        std::vector<FaceLine>& lines = index.byRig_[Lower(peeked.names->rigName)];
        for (const wfd::GroupNames& group : peeked.names->groups)
            for (const std::string& line : group.lines)
                lines.push_back({std::string(Stem(path)), group.name, line, path, voice});
    });
    if (cancelled && cancelled())
        return {};
    for (auto& [rig, lines] : index.byRig_)
        std::sort(lines.begin(), lines.end(), [](const FaceLine& a, const FaceLine& b) { return a.label < b.label; });
    return index;
}

// 2: Warcraft III's sets are read from the locale overlays; an index of 1 was
// built without them, and is empty. 3: StarCraft II's lists the speech
// locale's sets alone; one of 2 lists every locale's. 4: StarCraft II's voices
// are files the storage lists, own lines' too; one of 3 names a set's
// neighbour, there or not.
constexpr std::string_view kIndexHeader = "frostface-lines 4";

bool LineIndex::Save(const std::filesystem::path& file, std::string_view stamp) const {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out << kIndexHeader << '\n' << "stamp\t" << stamp << '\n';
    for (const auto& [rig, lines] : byRig_)
        for (const FaceLine& l : lines)
            out << "L\t" << rig << '\t' << l.label << '\t' << l.group << '\t' << l.line << '\t' << l.set << '\t'
                << l.voice << '\n';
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
        if (!cells.empty() && cells[0] == "L") {
            cells.resize(7);
            index.byRig_[cells[1]].push_back({cells[2], cells[3], cells[4], cells[5], cells[6]});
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
