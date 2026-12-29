#if WDX_ENABLE_D2R

#include "io/smart/d2r/d2r_records.h"

#include "io/d2r/d2r_paths.h"
#include "io/name_filter.h" // LowerAscii
#include "io/progress.h"
#include "io/smart/read_files.h"
#include "io/storage/casc_registry.h"

#include <whiteout/models/gltf/json.h>

#include <algorithm>
#include <array>
#include <utility>

namespace whiteout::flakes::io::d2r::smart {

namespace {

namespace json = whiteout::models::gltf::json;

constexpr std::string_view kTables[] = {"monstats",   "superuniques", "monpreset", "levels",    "lvlprest", "objects",
                                        "objpreset",  "armor",        "weapons",   "misc",      "setitems", "uniqueitems",
                                        "skills",     "skilldesc",    "missiles",  "states",    "overlay"};
constexpr std::string_view kIndexes[] = {"character/monsters", "objects/objects", "items/items",
                                         "items/uniques",      "items/sets",      "missiles/missiles"};
constexpr std::string_view kHd = "data/hd/", kTexts = "data/local/lng/strings/", kOverlays = "data/hd/overlays/",
                           kMakers = "data/hd/vfx/personal/";

/// Words of the game's names that its texts lack or have but once.
constexpr std::string_view kWords =
    "fog flat drip blood glow hit get skill root foot energy leg arm hand base torso motes dust haze mist wind wing "
    "candle group ghost shield splat cast core burst loop start end left right back front fire ice cold poison light "
    "spark smoke ember ash leaf leaves snow sand rain water lava rock debris chunk bone skull soul spirit magic holy "
    "trail ring disk disc plane sphere cylinder cone mesh portal edge lip carpet hole beam ray flare flash impact "
    "explode explosion death dead spawn idle attack walk run ground air sky floor ceiling wall door window torch "
    "brazier forge drop drips stream splash ripple bubble steam vapor flame flames gradient noise swirl swipe slash "
    "claw bite spit web egg small medium large big tiny huge wide long short dark bright neutral active open close "
    "operating ambient intro outro mouth eye eyes head body tail weapon sword axe bow arrow bolt orb wave nova storm "
    "cloud shaft shell cap corpse gore gut guts pool puddle splatter splurt squib finger print step corner column "
    "pillar war low ear rat alert npc permanent intermittent horizontal vertical falloff sharp shock treewall overlay "
    "objectfx missile blessed aim adjustable stone";
/// Words that other words would be cut into by mistake.
constexpr std::string_view kNoWords =
    "the and for his her its ing ion ate ers est ant ent ist age ore oat ran act ama nec pal dru ass bar sor par tar "
    "pre pro con dis per sub ail aid ale lin tor ter den ton art ast min lee hea tro ure ble tic ina als ons ens ath "
    "ith horizon tal permenant imp up";

std::string_view Trim(std::string_view s) {
    constexpr std::string_view kBlank = " \t\r\n";
    const usize first = s.find_first_not_of(kBlank);
    return first == std::string_view::npos ? std::string_view() : s.substr(first, s.find_last_not_of(kBlank) + 1 - first);
}

/// `[fs]schwere Axt`: some languages mark the gender and number, and may give the
/// text once for each. The first is the noun's own.
std::string_view WithoutGrammar(std::string_view s) {
    const auto isMark = [](std::string_view at) {
        return at.size() > 3 && at[0] == '[' && at[3] == ']' && std::string_view("mfnp").find(at[1]) != std::string_view::npos;
    };
    if (!isMark(s))
        return s;
    s.remove_prefix(4);
    for (usize at = s.find('['); at != std::string_view::npos; at = s.find('[', at + 1))
        if (isMark(s.substr(at)))
            return s.substr(0, at);
    return s;
}

/// A text as a title: its last line, without the marks that color it.
std::string Clean(std::string_view text) {
    constexpr std::string_view kColor = "\xC3\xBF" "c"; // `ÿc`, and one more letter.
    std::string out;
    while (!text.empty()) {
        const usize at = std::min(text.find(kColor), text.size());
        out += text.substr(0, at);
        text.remove_prefix(std::min(at + kColor.size() + 1, text.size()));
    }
    const usize line = out.rfind('\n');
    return std::string(Trim(WithoutGrammar(Trim(std::string_view(out).substr(line == std::string::npos ? 0 : line + 1)))));
}

bool HasEnd(std::string_view s, std::string_view lower) {
    if (s.size() < lower.size())
        return false;
    s.remove_prefix(s.size() - lower.size());
    return std::equal(s.begin(), s.end(), lower.begin(), [](char a, char b) { return LowerAscii(a) == b; });
}

/// Call @p each with every run of at least three letters of @p text, in lower case.
template <typename Each>
void ForEachWord(std::string_view text, Each&& each) {
    std::string word;
    for (usize i = 0; i <= text.size(); ++i) {
        const char c = i < text.size() ? static_cast<char>(LowerAscii(text[i])) : '\0';
        if (c >= 'a' && c <= 'z') {
            word += c;
            continue;
        }
        if (word.size() >= 3)
            each(word);
        word.clear();
    }
}

/// Adds what it is given to counts, each word of one text once.
class WordCounts {
public:
    void Add(std::string_view text) {
        ++text_;
        ForEachWord(text, [&](const std::string& word) {
            Count& count = counts_[word];
            if (count.last != text_) {
                count.last = text_;
                ++count.texts;
            }
        });
    }
    template <typename Each>
    void ForEach(Each&& each) const {
        for (const auto& [word, count] : counts_)
            each(word, count.texts);
    }

private:
    struct Count {
        u32 texts = 0, last = 0;
    };
    std::unordered_map<std::string, Count> counts_;
    u32 text_ = 0;
};

} // namespace

Table::Table(std::vector<char> text) : text_(std::move(text)) {
    const std::string_view all(text_.data(), text_.size());
    for (usize at = 0; at < all.size();) {
        const usize end = std::min(all.find('\n', at), all.size());
        std::string_view line = all.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (Trim(line).empty())
            continue;
        std::vector<std::string_view> cells;
        for (usize from = 0; from <= line.size();) {
            const usize tab = std::min(line.find('\t', from), line.size());
            cells.push_back(line.substr(from, tab - from));
            from = tab + 1;
        }
        if (columns_.empty()) {
            columns_ = std::move(cells);
            for (usize i = 0; i < columns_.size(); ++i)
                columnAt_[columns_[i]] = i;
            continue;
        }
        cells.resize(columns_.size());
        cells_.insert(cells_.end(), cells.begin(), cells.end());
    }
}

class Records::Reader {
public:
    explicit Reader(const SmartGame& game) : game_(game), storage_(game.casc.Storage()) {}

    std::unique_ptr<const Records> Run(ProgressMonitor& progress) {
        progress.Begin("Reading names", 10);
        TakeFiles();
        ListStorage();
        progress.Worked(1);
        if (progress.Cancelled() || !ReadTables(progress.Split(3)) || !ReadTexts(progress.Split(2)) ||
            !ReadUnits(progress.Split(4)))
            return nullptr;
        MakeVocabulary();
        return std::move(out_);
    }

private:
    /// What a JSON file names: a file of the list, or another JSON file.
    struct Named {
        u32 file = kNoIndex;
        std::string json;
        u32 drawn = 0; ///< How many of a unit's entities draw it.
    };

    std::string TextOf(const std::string& path) const {
        const auto bytes = storage_.readFile(D2rCascPath(path));
        if (!bytes)
            return {};
        std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
        if (text.starts_with("\xEF\xBB\xBF"))
            text.remove_prefix(3);
        return std::string(text);
    }

    void TakeFiles() {
        const StorageList& list = game_.list;
        out_->files_.resize(list.files.size());
        for (u32 i = 0; i < list.files.size(); ++i)
            out_->files_[i] = {D2rGamePathKey(list.ArchivePath(i)), i};
        std::sort(out_->files_.begin(), out_->files_.end(),
                  [](const File& a, const File& b) { return a.path < b.path; });
    }

    /// The files no list has: the texts and the overlays, and the names words are from.
    void ListStorage() {
        storage_.enumerate([&](const storages::casc::EnumerateEntry& entry) {
            const std::string path = D2rGamePathKey(entry.path);
            const bool isJson = path.ends_with(".json");
            if (path.starts_with(kHd) && (isJson || path.ends_with(".model") || path.ends_with(".particles")))
                fileWords_.Add(std::string_view(path).substr(path.rfind('/') + 1));
            if (isJson && path.starts_with(kOverlays))
                overlays_.push_back(path);
            // This one has other texts under the keys of the others.
            if (isJson && path.starts_with(kTexts) && path.find('/', kTexts.size()) == std::string::npos &&
                !path.ends_with("chinese-overlay.json"))
                texts_.push_back(path);
            if (path.starts_with(kMakers))
                out_->makers_.insert(path.substr(kMakers.size(), path.find('/', kMakers.size()) - kMakers.size()));
            return true;
        });
        std::sort(overlays_.begin(), overlays_.end());
        std::sort(texts_.begin(), texts_.end());
    }

    bool ReadTables(ProgressMonitor progress) {
        std::array<Table, std::size(kTables)> tables;
        std::array<std::vector<NamedValues>, std::size(kIndexes)> indexes;
        progress.Begin("Reading names", tables.size() + indexes.size());
        if (!ForEachFile(tables.size() + indexes.size(), progress, [&](usize i) {
                if (i < tables.size()) {
                    const std::string text = TextOf("data/global/excel/" + std::string(kTables[i]) + ".txt");
                    tables[i] = Table({text.begin(), text.end()});
                } else {
                    indexes[i - tables.size()] =
                        IndexOf(TextOf(std::string(kHd) + std::string(kIndexes[i - tables.size()]) + ".json"));
                }
            }))
            return false;
        for (usize i = 0; i < tables.size(); ++i)
            out_->tables_.emplace(kTables[i], std::move(tables[i]));
        for (usize i = 0; i < indexes.size(); ++i)
            out_->indexes_.emplace(kIndexes[i].substr(kIndexes[i].find('/') + 1), std::move(indexes[i]));
        return out_->Of("monstats").Count() != 0;
    }

    static void AddNames(const json::Value& object, std::vector<NamedValues>& out) {
        for (usize i = 0; i < object.size(); ++i) {
            const json::Member& member = object.memberAt(i);
            NamedValues row{member.key, {}};
            if (member.value.isString())
                row.values.push_back(member.value.asString());
            else if (member.value.isObject())
                for (usize v = 0; v < member.value.size(); ++v)
                    if (const json::Value& value = member.value.memberAt(v).value; value.isString())
                        row.values.push_back(value.asString());
            if (!row.values.empty())
                out.push_back(std::move(row));
        }
    }
    static std::vector<NamedValues> IndexOf(const std::string& text) {
        std::vector<NamedValues> out;
        const json::ParseResult parsed = json::Parse(text);
        if (!parsed.ok())
            return out;
        if (parsed.value->isObject())
            AddNames(*parsed.value, out);
        else
            for (usize i = 0; i < parsed.value->size(); ++i)
                AddNames(parsed.value->at(i), out);
        return out;
    }

    bool ReadTexts(ProgressMonitor progress) {
        struct Entry {
            std::string key, english, local;
        };
        std::vector<std::vector<Entry>> files(texts_.size());
        progress.Begin("Reading names", files.size());
        if (!ForEachFile(files.size(), progress, [&](usize i) {
                const json::ParseResult parsed = json::Parse(TextOf(texts_[i]));
                for (usize e = 0; parsed.ok() && e < parsed.value->size(); ++e) {
                    const json::Value& entry = parsed.value->at(e);
                    files[i].push_back({entry.stringOf("Key"), entry.stringOf("enUS"),
                                        Clean(entry.stringOf(game_.words.locale))});
                }
            }))
            return false;
        std::unordered_set<std::string> seen;
        for (usize i = 0; i < files.size(); ++i) {
            const auto isOf = [&](std::initializer_list<std::string_view> names) {
                return std::any_of(names.begin(), names.end(), [&](std::string_view name) {
                    return texts_[i].substr(kTexts.size()) == std::string(name) + ".json";
                });
            };
            const bool things = isOf({"objects", "levels", "monsters", "npcs", "skills"}), items = isOf({"item-names"});
            for (Entry& entry : files[i]) {
                const auto [it, fresh] = out_->texts_.try_emplace(std::move(entry.key));
                if (!fresh)
                    continue;
                it->second = {Clean(entry.english), std::move(entry.local)};
                if (seen.insert(entry.english).second)
                    textWords_.Add(entry.english);
                const Records::Text& text = it->second;
                // One word alone may be another thing there: the armor `Mesh`.
                if (!text.local.empty() && text.local != text.english &&
                    (things || (items && text.english.find(' ') != std::string::npos)))
                    out_->alike_.try_emplace(Lower(text.english), text.local);
            }
        }
        return true;
    }

    /// The name of @p path in the list: units name their models without the LOD.
    u32 Listed(const std::string& path) const {
        constexpr std::string_view kModel = ".model";
        if (const u32 file = out_->Find(path); file != kNoIndex || !path.ends_with(kModel))
            return file;
        const std::string stem = path.substr(0, path.size() - kModel.size());
        if (const u32 file = out_->Find(stem + "_lod0.model"); file != kNoIndex)
            return file;
        const usize lod = stem.rfind("_lod");
        return lod != std::string::npos && lod + 5 == stem.size() ? out_->Find(stem.substr(0, lod) + "_lod0.model")
                                                                  : kNoIndex;
    }

    std::vector<Named> NamedIn(const std::string& path) const {
        constexpr usize kShortest = 8, kLongest = 310;
        const std::string text = TextOf(path);
        std::vector<Named> out;
        std::unordered_map<std::string, usize> seen; // Where in out.
        for (usize at = text.find('"'); at != std::string::npos;) {
            const usize end = text.find('"', at + 1);
            if (end == std::string::npos)
                break;
            const std::string_view quoted = std::string_view(text).substr(at + 1, end - at - 1);
            const bool isJson = HasEnd(quoted, ".json");
            const bool part = HasEnd(quoted, ".model") || HasEnd(quoted, ".particles");
            if (quoted.size() < kShortest || quoted.size() > kLongest || !(isJson || part)) {
                at = end; // It may be what ends one and begins the next.
                continue;
            }
            // What an entity has is its component's; what the file needs is a `path`.
            const bool drawn = part && Trim(std::string_view(text).substr(0, at)).ends_with("\"filename\":");
            at = text.find('"', end + 1);
            std::string named = D2rGamePathKey(quoted);
            if (const usize two = named.find("//"); two != std::string::npos) {
                std::string single;
                for (const char c : named)
                    if (c != '/' || single.empty() || single.back() != '/')
                        single += c;
                named = std::move(single);
            }
            const auto [known, fresh] = seen.try_emplace(named, out.size());
            if (fresh)
                out.push_back(isJson ? Named{kNoIndex, std::move(named)} : Named{Listed(named), {}});
            out[known->second].drawn += drawn;
        }
        return out;
    }

    void Collect(const std::string& path, u32 depth, std::vector<u32>& out) const {
        constexpr u32 kDeepest = 3;
        const auto it = named_.find(path);
        if (it == named_.end())
            return;
        for (const Named& named : it->second)
            if (named.json.empty()) {
                if (named.file != kNoIndex && std::find(out.begin(), out.end(), named.file) == out.end())
                    out.push_back(named.file);
            } else if (named.json != path && depth < kDeepest) {
                Collect(named.json, depth + 1, out);
            }
    }

    /// The units and overlays, then the files they name, and so on.
    bool ReadUnits(ProgressMonitor progress) {
        std::vector<u32> units;
        std::vector<std::string> wave = overlays_;
        for (u32 file = 0; file < out_->FileCount(); ++file)
            if (out_->Path(file).ends_with(".json")) {
                units.push_back(file);
                wave.emplace_back(out_->Path(file));
            }
        progress.Begin("Reading names", 2);
        while (!wave.empty()) {
            std::vector<std::vector<Named>> read(wave.size());
            ProgressMonitor step = progress.Split(1);
            step.Begin("Reading names", wave.size());
            if (!ForEachFile(wave.size(), step, [&](usize i) { read[i] = NamedIn(wave[i]); }))
                return false;
            for (usize i = 0; i < wave.size(); ++i)
                named_[wave[i]] = std::move(read[i]);
            std::unordered_set<std::string> next;
            for (const std::string& path : wave)
                for (const Named& named : named_.at(path))
                    if (!named.json.empty() && !named_.contains(named.json))
                        next.insert(named.json);
            wave.assign(next.begin(), next.end());
        }
        for (const u32 unit : units) {
            const std::string path(out_->Path(unit));
            Collect(path, 0, out_->parts_[unit]);
            std::vector<u32>& drawn = out_->drawn_[unit];
            // Some start an effect that shows nothing: `vfx_empty`.
            for (const Named& named : named_.at(path))
                if (named.file != kNoIndex && !out_->Path(named.file).ends_with("_empty.particles"))
                    drawn.insert(drawn.end(), named.drawn, named.file);
        }
        for (const std::string& path : overlays_) {
            const usize name = path.rfind('/') + 1;
            Overlay& overlay = out_->overlays_.emplace_back();
            overlay.name = path.substr(name, path.rfind('.') - name);
            Collect(path, 0, overlay.parts);
        }
        return true;
    }

    void MakeVocabulary() {
        std::unordered_set<std::string>& words = out_->vocabulary_;
        textWords_.ForEach([&](const std::string& word, u32 texts) {
            if (texts >= 2)
                words.insert(word);
        });
        constexpr u32 kOften = 25;
        constexpr usize kLongest = 7;
        fileWords_.ForEach([&](const std::string& word, u32 files) {
            if (files >= kOften && word.size() <= kLongest)
                words.insert(word);
        });
        for (const std::string_view word : SplitAt(kNoWords, " "))
            words.erase(std::string(word));
        for (const std::string_view word : SplitAt(kWords, " "))
            words.emplace(word);
    }

    const SmartGame& game_;
    const storages::casc::Storage& storage_;
    std::unique_ptr<Records> out_ = std::make_unique<Records>();
    std::vector<std::string> overlays_, texts_;
    WordCounts fileWords_, textWords_;
    std::unordered_map<std::string, std::vector<Named>> named_;
};

std::unique_ptr<const Records> Records::Read(const SmartGame& game, ProgressMonitor& progress) {
    return Reader(game).Run(progress);
}

std::string_view Records::FileName(u32 file) const {
    const std::string_view path = Path(file);
    return path.substr(path.rfind('/') + 1);
}

u32 Records::Find(std::string_view path) const {
    const auto it = std::lower_bound(files_.begin(), files_.end(), path,
                                     [](const File& file, std::string_view p) { return file.path < p; });
    return it != files_.end() && it->path == path ? static_cast<u32>(it - files_.begin()) : kNoIndex;
}

std::pair<u32, u32> Records::In(std::string_view folder) const {
    const auto first = std::lower_bound(files_.begin(), files_.end(), folder,
                                        [](const File& file, std::string_view p) { return file.path < p; });
    const auto last =
        std::partition_point(first, files_.end(), [&](const File& file) { return file.path.starts_with(folder); });
    return {static_cast<u32>(first - files_.begin()), static_cast<u32>(last - files_.begin())};
}

std::span<const u32> Records::PartsOf(u32 unit) const {
    const auto it = parts_.find(unit);
    return it == parts_.end() ? std::span<const u32>() : it->second;
}

std::span<const u32> Records::DrawnBy(u32 unit) const {
    const auto it = drawn_.find(unit);
    return it == drawn_.end() ? std::span<const u32>() : it->second;
}

const Table& Records::Of(std::string_view table) const {
    static const Table kNone;
    const auto it = tables_.find(table);
    return it == tables_.end() ? kNone : it->second;
}

const std::vector<NamedValues>& Records::Index(std::string_view name) const {
    static const std::vector<NamedValues> kNone;
    const auto it = indexes_.find(name);
    return it == indexes_.end() ? kNone : it->second;
}

std::string_view Records::Name(std::string_view key) const {
    // What the game calls whatever it has no name for.
    constexpr std::string_view kNobody = "an evil force";
    const auto it = texts_.find(std::string(key));
    if (it == texts_.end() || it->second.english == kNobody)
        return {};
    Know(it->second.english, it->second.local);
    return it->second.english;
}

std::string_view Records::LocalOf(std::string_view key) const {
    const auto it = texts_.find(std::string(key));
    if (it == texts_.end())
        return {};
    return it->second.local.empty() ? it->second.english : it->second.local;
}

std::string_view Records::Local(std::string_view english) const {
    if (const auto it = local_.find(english); it != local_.end())
        return it->second;
    const auto it = alike_.find(Lower(english));
    return it == alike_.end() ? english : std::string_view(it->second);
}

void Records::Unglue(std::string_view word, std::vector<std::string>& out) const {
    constexpr usize kShortest = 6, kShortestPart = 3, kMostParts = 3;
    if (word.size() < kShortest || vocabulary_.contains(std::string(word))) {
        out.emplace_back(word);
        return;
    }
    // For every place in the word the fewest words that reach it, and where the last begins.
    struct Reach {
        usize words = 0, from = 0;
    };
    std::vector<Reach> reach(word.size() + 1);
    for (usize i = 0; i < word.size(); ++i) {
        if (i != 0 && reach[i].words == 0)
            continue;
        for (usize j = i + kShortestPart; j <= word.size(); ++j)
            if ((reach[j].words == 0 || reach[j].words > reach[i].words + 1) &&
                vocabulary_.contains(std::string(word.substr(i, j - i))))
                reach[j] = {reach[i].words + 1, i};
    }
    const usize count = reach.back().words;
    if (count == 0 || count > kMostParts) {
        out.emplace_back(word);
        return;
    }
    out.resize(out.size() + count);
    for (usize end = word.size(), i = out.size(); end != 0; end = reach[end].from)
        out[--i] = std::string(word.substr(reach[end].from, end - reach[end].from));
}

} // namespace whiteout::flakes::io::d2r::smart

#endif // WDX_ENABLE_D2R
