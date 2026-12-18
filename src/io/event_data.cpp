#include "renderer/assets/asset_manager.h"
#include "slk.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/event_data.h"
#include "whiteout/flakes/model_types.h"
#include "whiteout/flakes/types.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::io {

namespace {

void LogHeaders(const char*, const SlkTable&) {}

i32 FindAny(const SlkTable& t, std::initializer_list<const char*> names) {
    for (auto* n : names) {
        i32 c = t.FindColumn(n);
        if (c >= 0)
            return c;
    }
    return -1;
}

std::string ToLower(std::string_view s) {
    std::string out(s);
    for (auto& c : out)
        c = (char)std::tolower((unsigned char)c);
    return out;
}

f32 ParseFloat(std::string_view sv) {
    if (sv.empty())
        return 0.0f;
    return std::strtof(std::string(sv).c_str(), nullptr);
}

i32 ParseInt(std::string_view sv) {
    if (sv.empty())
        return 0;
    return (i32)std::strtol(std::string(sv).c_str(), nullptr, 10);
}

std::vector<std::string> SplitComma(std::string_view sv) {
    std::vector<std::string> out;
    usize start = 0;
    for (usize i = 0; i <= sv.size(); ++i) {
        if (i == sv.size() || sv[i] == ',') {
            if (i > start) {
                std::string_view part = sv.substr(start, i - start);
                while (!part.empty() && (part.front() == ' ' || part.front() == '\t'))
                    part.remove_prefix(1);
                while (!part.empty() && (part.back() == ' ' || part.back() == '\t'))
                    part.remove_suffix(1);
                if (!part.empty())
                    out.emplace_back(part);
            }
            start = i + 1;
        }
    }
    return out;
}

struct DataCache {
    std::mutex mu;
    bool loaded = false;
    std::unordered_map<std::string, SpnEntry> spn;
    std::unordered_map<std::string, SplEntry> spl;
    std::unordered_map<std::string, UbrEntry> ubr;
    std::unordered_map<std::string, SndEntry> snd;

    std::unordered_map<std::string, std::string> assetMap;
    std::vector<DialogueRow> dialogue;

    // AssetManager slots held by the eager event-data prefetch. Stays
    // refcounted for the lifetime of the cache so splat textures and
    // SPN child models survive across animation switches once loaded.
    std::vector<u32> prefetchSlots;

    // What each table lists, in its own order (`ListEventRows`).
    std::vector<EventRow> rows[static_cast<usize>(EventTable::Count)];
};
// One table set per render mode. Both the SLKs and the texture paths inside
// them resolve through the HD/SD overlay, so the two modes can legitimately
// parse to different rows — but a mode the session already visited stays
// parsed, so flipping back to it re-reads nothing.
DataCache& Cache(bool hd) {
    static DataCache sd;
    static DataCache hd_;
    return hd ? hd_ : sd;
}
std::atomic<bool> g_hd{false};
std::atomic<u64> g_revision{0};
DataCache& Cache() {
    return Cache(g_hd.load(std::memory_order_relaxed));
}

std::string_view Trimmed(std::string_view sv) {
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t'))
        sv.remove_suffix(1);
    return sv;
}

bool SameCode(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower((unsigned char)x) == std::tolower((unsigned char)y);
           });
}

/// @p row listed in @p rows, over the row of the same code that an earlier
/// pass or an earlier table left there. Not the row whose every column says
/// INIT: it types the table's columns and names nothing.
void ListRow(std::vector<EventRow>& rows, EventRow row) {
    row.code = std::string(Trimmed(row.code));
    if (row.code.empty() || row.code == "INIT")
        return;
    for (EventRow& held : rows) {
        if (SameCode(held.code, row.code)) {
            held = std::move(row);
            return;
        }
    }
    rows.push_back(std::move(row));
}

/// A path's file name without its extension, which is all `SpawnData.slk`
/// says a row is.
std::string Stem(std::string_view path) {
    const usize slash = path.find_last_of("\\/");
    if (slash != std::string_view::npos)
        path.remove_prefix(slash + 1);
    const usize dot = path.rfind('.');
    return std::string(dot == std::string_view::npos ? path : path.substr(0, dot));
}

std::vector<EventRow>& Rows(DataCache& cache, EventTable table) {
    return cache.rows[static_cast<usize>(table)];
}

void RewriteMdlToMdx(std::string& path) {
    if (path.size() >= 4) {
        auto tail = path.substr(path.size() - 4);
        for (auto& c : tail)
            c = (char)std::tolower((unsigned char)c);
        if (tail == ".mdl") {
            path[path.size() - 1] = 'x';
        }
    }
}

void LoadSpawnData(IContentProvider& cp, DataCache& cache) {
    auto data = cp.ReadFile("Splats\\SpawnData.slk", nullptr);
    if (!data) {
        std::fprintf(stderr, "[events] ERR: SpawnData.slk: not found\n");
        return;
    }
    SlkTable t = ParseSlk(*data);
    LogHeaders("SpawnData.slk", t);

    const i32 colId = 0;
    const i32 colModel = FindAny(t, {"Model", "model"});
    if (colModel < 0) {
        std::fprintf(stderr, "[events] ERR: SpawnData.slk missing Model col\n");
        return;
    }
    for (usize r = 1; r < t.RowCount(); ++r) {
        std::string_view id = t.Cell(r, colId);
        std::string_view model = t.Cell(r, colModel);
        if (id.empty() || model.empty())
            continue;
        SpnEntry e;
        e.modelPath.assign(model);
        RewriteMdlToMdx(e.modelPath);
        // A row the table gives no model ("_") is listed with none.
        const bool modelled = model.find('.') != std::string_view::npos;
        ListRow(Rows(cache, EventTable::Spawn),
                {std::string(id), modelled ? Stem(model) : std::string(),
                 modelled ? e.modelPath : std::string(), false});
        // insert_or_assign so re-runs of LoadEventDataFiles refresh
        // entries whose dependencies (assetMap, etc.) populated after
        // the first pass. emplace would no-op on existing keys and lock
        // in the stale entry forever.
        cache.spn.insert_or_assign(ToLower(id), std::move(e));
    }
}

void LoadSplatData(IContentProvider& cp, DataCache& cache) {
    auto data = cp.ReadFile("Splats\\SplatData.slk", nullptr);
    if (!data) {
        std::fprintf(stderr, "[events] ERR: SplatData.slk: not found\n");
        return;
    }
    SlkTable t = ParseSlk(*data);
    LogHeaders("SplatData.slk", t);

    const i32 cId = 0;
    const i32 cDir = FindAny(t, {"Dir", "Texture"});
    const i32 cFile = FindAny(t, {"file", "File", "Tex"});
    const i32 cScale = FindAny(t, {"Scale"});
    const i32 cSR = FindAny(t, {"StartR"}), cSG = FindAny(t, {"StartG"}),
              cSB = FindAny(t, {"StartB"}), cSA = FindAny(t, {"StartA"});
    const i32 cMR = FindAny(t, {"MiddleR"}), cMG = FindAny(t, {"MiddleG"}),
              cMB = FindAny(t, {"MiddleB"}), cMA = FindAny(t, {"MiddleA"});
    const i32 cER = FindAny(t, {"EndR"}), cEG = FindAny(t, {"EndG"}), cEB = FindAny(t, {"EndB"}),
              cEA = FindAny(t, {"EndA"});
    const i32 cCols = FindAny(t, {"Columns"}), cRows = FindAny(t, {"Rows"});
    const i32 cLife = FindAny(t, {"Lifespan"}), cDecay = FindAny(t, {"Decay"});
    const i32 cUvLs = FindAny(t, {"UVLifespanStart"}), cUvLe = FindAny(t, {"UVLifespanEnd"});
    const i32 cLR = FindAny(t, {"LifespanRepeat"});
    const i32 cUvDs = FindAny(t, {"UVDecayStart"}), cUvDe = FindAny(t, {"UVDecayEnd"});
    const i32 cDR = FindAny(t, {"DecayRepeat"});
    const i32 cBl = FindAny(t, {"BlendMode"});
    const i32 cComment = FindAny(t, {"comment", "Comment"});

    for (usize r = 1; r < t.RowCount(); ++r) {
        std::string_view id = t.Cell(r, cId);
        if (id.empty())
            continue;
        SplEntry e;

        if (cFile >= 0) {
            std::string fn(t.Cell(r, cFile));
            if (cDir >= 0 && !t.Cell(r, cDir).empty()) {
                std::string dir(t.Cell(r, cDir));
                if (dir.back() != '\\' && dir.back() != '/')
                    dir += '\\';
                e.file = dir + fn + ".blp";
            } else {
                e.file = "ReplaceableTextures\\Splats\\" + fn + ".blp";
            }
        }
        e.scale = (cScale >= 0) ? ParseFloat(t.Cell(r, cScale)) : 1.0f;
        if (cSR >= 0) {
            e.startC[0] = ParseFloat(t.Cell(r, cSR)) / 255.f;
            e.startC[1] = ParseFloat(t.Cell(r, cSG)) / 255.f;
            e.startC[2] = ParseFloat(t.Cell(r, cSB)) / 255.f;
            e.startC[3] = ParseFloat(t.Cell(r, cSA)) / 255.f;
        }
        if (cMR >= 0) {
            e.midC[0] = ParseFloat(t.Cell(r, cMR)) / 255.f;
            e.midC[1] = ParseFloat(t.Cell(r, cMG)) / 255.f;
            e.midC[2] = ParseFloat(t.Cell(r, cMB)) / 255.f;
            e.midC[3] = ParseFloat(t.Cell(r, cMA)) / 255.f;
        }
        if (cER >= 0) {
            e.endC[0] = ParseFloat(t.Cell(r, cER)) / 255.f;
            e.endC[1] = ParseFloat(t.Cell(r, cEG)) / 255.f;
            e.endC[2] = ParseFloat(t.Cell(r, cEB)) / 255.f;
            e.endC[3] = ParseFloat(t.Cell(r, cEA)) / 255.f;
        }
        e.columns = (cCols >= 0) ? std::max(1, ParseInt(t.Cell(r, cCols))) : 1;
        e.rows = (cRows >= 0) ? std::max(1, ParseInt(t.Cell(r, cRows))) : 1;
        e.lifespan = (cLife >= 0) ? ParseFloat(t.Cell(r, cLife)) : 0.0f;
        e.decay = (cDecay >= 0) ? ParseFloat(t.Cell(r, cDecay)) : 0.0f;
        e.uvLifeStart = (cUvLs >= 0) ? ParseInt(t.Cell(r, cUvLs)) : 0;
        e.uvLifeEnd = (cUvLe >= 0) ? ParseInt(t.Cell(r, cUvLe)) : 0;
        e.lifespanRepeat = (cLR >= 0) ? std::max(1, ParseInt(t.Cell(r, cLR))) : 1;
        e.uvDecayStart = (cUvDs >= 0) ? ParseInt(t.Cell(r, cUvDs)) : 0;
        e.uvDecayEnd = (cUvDe >= 0) ? ParseInt(t.Cell(r, cUvDe)) : 0;
        e.decayRepeat = (cDR >= 0) ? std::max(1, ParseInt(t.Cell(r, cDR))) : 1;
        e.blendMode = (cBl >= 0) ? ParseInt(t.Cell(r, cBl)) : 0;
        // The one table holds blood and footprints alike, and only its
        // comment says which a row is ("FootprintBootLeft", "FooprintSkeleton").
        std::string comment(cComment >= 0 ? t.Cell(r, cComment) : std::string_view());
        const bool footprint = ToLower(comment).find("print") != std::string::npos;
        ListRow(Rows(cache, EventTable::Splat), {std::string(id), std::move(comment), e.file, footprint});
        cache.spl.insert_or_assign(ToLower(id), std::move(e));
    }
}

void LoadUberSplatData(IContentProvider& cp, DataCache& cache) {
    auto data = cp.ReadFile("Splats\\UberSplatData.slk", nullptr);
    if (!data) {
        std::fprintf(stderr, "[events] ERR: UberSplatData.slk: not found\n");
        return;
    }
    SlkTable t = ParseSlk(*data);
    LogHeaders("UberSplatData.slk", t);

    const i32 cId = 0;
    const i32 cDir = FindAny(t, {"Dir"});
    const i32 cFile = FindAny(t, {"file", "File"});
    const i32 cScale = FindAny(t, {"Scale"});
    const i32 cSR = FindAny(t, {"StartR"}), cSG = FindAny(t, {"StartG"}),
              cSB = FindAny(t, {"StartB"}), cSA = FindAny(t, {"StartA"});
    const i32 cMR = FindAny(t, {"MiddleR"}), cMG = FindAny(t, {"MiddleG"}),
              cMB = FindAny(t, {"MiddleB"}), cMA = FindAny(t, {"MiddleA"});
    const i32 cER = FindAny(t, {"EndR"}), cEG = FindAny(t, {"EndG"}), cEB = FindAny(t, {"EndB"}),
              cEA = FindAny(t, {"EndA"});
    const i32 cBirth = FindAny(t, {"BirthTime"});
    const i32 cPause = FindAny(t, {"PauseTime"});
    const i32 cDecay = FindAny(t, {"Decay"});
    const i32 cBl = FindAny(t, {"BlendMode"});
    const i32 cComment = FindAny(t, {"comment", "Comment"});
    for (usize r = 1; r < t.RowCount(); ++r) {
        std::string_view id = t.Cell(r, cId);
        if (id.empty())
            continue;
        UbrEntry e;
        if (cFile >= 0) {
            std::string fn(t.Cell(r, cFile));
            if (cDir >= 0 && !t.Cell(r, cDir).empty()) {
                std::string dir(t.Cell(r, cDir));
                if (dir.back() != '\\' && dir.back() != '/')
                    dir += '\\';
                e.file = dir + fn + ".blp";
            } else {
                e.file = "ReplaceableTextures\\Splats\\" + fn + ".blp";
            }
        }
        e.scale = (cScale >= 0) ? ParseFloat(t.Cell(r, cScale)) : 1.0f;
        if (cSR >= 0) {
            e.c[0][0] = ParseFloat(t.Cell(r, cSR)) / 255.f;
            e.c[0][1] = ParseFloat(t.Cell(r, cSG)) / 255.f;
            e.c[0][2] = ParseFloat(t.Cell(r, cSB)) / 255.f;
            e.c[0][3] = ParseFloat(t.Cell(r, cSA)) / 255.f;
        }
        if (cMR >= 0) {
            e.c[1][0] = ParseFloat(t.Cell(r, cMR)) / 255.f;
            e.c[1][1] = ParseFloat(t.Cell(r, cMG)) / 255.f;
            e.c[1][2] = ParseFloat(t.Cell(r, cMB)) / 255.f;
            e.c[1][3] = ParseFloat(t.Cell(r, cMA)) / 255.f;
        }
        if (cER >= 0) {
            e.c[2][0] = ParseFloat(t.Cell(r, cER)) / 255.f;
            e.c[2][1] = ParseFloat(t.Cell(r, cEG)) / 255.f;
            e.c[2][2] = ParseFloat(t.Cell(r, cEB)) / 255.f;
            e.c[2][3] = ParseFloat(t.Cell(r, cEA)) / 255.f;
        }
        e.birthTime = (cBirth >= 0) ? ParseFloat(t.Cell(r, cBirth)) : 0.0f;
        e.pauseTime = (cPause >= 0) ? ParseFloat(t.Cell(r, cPause)) : 0.0f;
        e.decay = (cDecay >= 0) ? ParseFloat(t.Cell(r, cDecay)) : 0.0f;
        e.blendMode = (cBl >= 0) ? ParseInt(t.Cell(r, cBl)) : 0;
        ListRow(Rows(cache, EventTable::UberSplat),
                {std::string(id), std::string(cComment >= 0 ? t.Cell(r, cComment) : std::string_view()), e.file,
                 false});
        cache.ubr.insert_or_assign(ToLower(id), std::move(e));
    }
}

void LoadAssetSlk(IContentProvider& cp, DataCache& cache, const char* path) {
    auto bytes = cp.ReadFile(path, nullptr);
    if (!bytes) {
        std::fprintf(stderr, "[events] WARN: %s: not found\n", path);
        return;
    }
    SlkTable t = ParseSlk(*bytes);
    LogHeaders(path, t);

    const i32 cLabel = 0;
    const i32 cPath = 1;
    // A dialogue table's face, by name (FACE_PLAYER_DESIGN.md §6.1).
    const i32 cSet = t.FindColumn("FacialAnimationSetFilepath");
    const i32 cGroup = t.FindColumn("FacialAnimationGroupLabel");
    const i32 cLine = t.FindColumn("FacialAnimationLabel");
    const auto cell = [&](usize r, i32 c) {
        const std::string_view v = c >= 0 ? t.Cell(r, c) : std::string_view();
        return v == "_" ? std::string() : std::string(v);
    };
    for (usize r = 1; r < t.RowCount(); ++r) {
        std::string_view label = t.Cell(r, cLabel);
        std::string_view fp = t.Cell(r, cPath);
        if (label.empty() || fp.empty() || fp == "_")
            continue;

        cache.assetMap.insert_or_assign(ToLower(label), std::string(fp));
        if (cSet >= 0) {
            DialogueRow row{std::string(label), std::string(fp), cell(r, cSet), cell(r, cGroup), cell(r, cLine)};
            if (!row.set.empty() && !row.line.empty())
                cache.dialogue.push_back(std::move(row));
        }
    }
}

void LoadSoundSlk(IContentProvider& cp, DataCache& cache, const char* path) {
    auto sounds = cp.ReadFile(path, nullptr);
    if (!sounds) {
        std::fprintf(stderr, "[events] WARN: %s: not found\n", path);
        return;
    }
    SlkTable st = ParseSlk(*sounds);
    LogHeaders(path, st);

    const i32 sCode = FindAny(st, {"AnimationEventCode", "EventCode", "Code"});
    if (sCode < 0)
        return;
    const i32 sFiles = FindAny(st, {"FileNames", "Files", "filenames"});
    const i32 sName = FindAny(st, {"SoundName"});
    const i32 sVol = FindAny(st, {"Volume"});
    const i32 sMin = FindAny(st, {"MinDistance"});
    const i32 sMax = FindAny(st, {"MaxDistance"});
    const i32 sCut = FindAny(st, {"DistanceCutoff"});

    for (usize r = 1; r < st.RowCount(); ++r) {
        std::string_view code = st.Cell(r, sCode);
        if (code.empty() || code == "_")
            continue;
        SndEntry e;
        if (sFiles >= 0) {
            for (auto& tok : SplitComma(st.Cell(r, sFiles))) {
                auto it = cache.assetMap.find(ToLower(tok));
                e.filePaths.push_back(it != cache.assetMap.end() ? it->second : std::move(tok));
            }
        }
        e.volume = (sVol >= 0) ? ParseFloat(st.Cell(r, sVol)) : 1.0f;
        e.minDistance = (sMin >= 0) ? ParseFloat(st.Cell(r, sMin)) : 0.0f;
        e.maxDistance = (sMax >= 0) ? ParseFloat(st.Cell(r, sMax)) : 0.0f;
        e.distanceCutoff = (sCut >= 0) ? ParseFloat(st.Cell(r, sCut)) : 0.0f;

        ListRow(Rows(cache, EventTable::Sound),
                {std::string(code), std::string(sName >= 0 ? st.Cell(r, sName) : std::string_view()),
                 e.filePaths.empty() ? std::string() : e.filePaths.front(), false});
        cache.snd.insert_or_assign(ToLower(code), std::move(e));
    }
}

void LoadAllSoundSlks(IContentProvider& cp, DataCache& cache) {
    static constexpr const char* kAssetSlks[] = {
        "UI\\SoundInfo\\DialogueCreepsBase.slk",   "UI\\SoundInfo\\DialogueDemonBase.slk",
        "UI\\SoundInfo\\DialogueHumanBase.slk",    "UI\\SoundInfo\\DialogueNagaBase.slk",
        "UI\\SoundInfo\\DialogueNightElfBase.slk", "UI\\SoundInfo\\DialogueOrcBase.slk",
        "UI\\SoundInfo\\DialogueUndeadBase.slk",   "UI\\SoundInfo\\SoundAssetCombat.slk",
    };
    static constexpr const char* kSoundSlks[] = {
        "UI\\SoundInfo\\UnitAckSounds.slk", "UI\\SoundInfo\\UnitCombatSounds.slk",
        "UI\\SoundInfo\\UISounds.slk",      "UI\\SoundInfo\\AmbienceSounds.slk",
        "UI\\SoundInfo\\AnimSounds.slk",    "UI\\SoundInfo\\AbilitySounds.slk",
        "UI\\SoundInfo\\DialogSounds.slk",  "UI\\SoundInfo\\AmbientMusic.slk",
        "UI\\SoundInfo\\Music.slk",
        // Warcraft III 3.0's own: the Definitive campaign's cinematics.
        "UI\\SoundInfo\\CinematicSounds.slk",
    };

    for (const char* p : kAssetSlks)
        LoadAssetSlk(cp, cache, p);
    for (const char* p : kSoundSlks)
        LoadSoundSlk(cp, cache, p);
}

template <class Map>
const typename Map::mapped_type* FindIn(const Map& m, std::string_view id) {
    if (id.empty())
        return nullptr;
    auto key = ToLower(id);
    auto it = m.find(key);
    return (it == m.end()) ? nullptr : &it->second;
}

} // namespace

void LoadEventDataFiles(IContentProvider* cp, bool force) {
    if (!cp)
        return;
    // The provider owns the mode; the tables follow whichever one it is
    // serving, and this is what makes the mode-keyed cache switch.
    const bool hd = cp->HdMode();
    if (g_hd.exchange(hd, std::memory_order_relaxed) != hd)
        g_revision.fetch_add(1, std::memory_order_relaxed);
    auto& c = Cache();
    std::lock_guard<std::mutex> lk(c.mu);
    // Restore the original "load once and skip future calls" semantics
    // for desktop — `c.loaded` flips true after one successful pass
    // (synchronous CASC/MPQ I/O loads everything), so subsequent calls
    // early-return at near-zero cost. The web build's wf_tick passes
    // force=true periodically until the JS drain has delivered every SLK
    // (see ChooseForceForRetry below); insert_or_assign on the row
    // emplaces refreshes any stale entries (e.g. sound SLKs that parsed
    // before the assetMap was available).
    if (c.loaded && !force)
        return;
    if (force) {
        c.spn.clear();
        c.spl.clear();
        c.ubr.clear();
        c.snd.clear();
        c.assetMap.clear();
        for (auto& rows : c.rows)
            rows.clear();
    }
    // A list, not a map: a load that runs again would repeat it.
    c.dialogue.clear();
    LoadSpawnData(*cp, c);
    LoadSplatData(*cp, c);
    LoadUberSplatData(*cp, c);
    LoadAllSoundSlks(*cp, c);
    c.loaded = !c.spn.empty() && !c.spl.empty() && !c.ubr.empty();
    g_revision.fetch_add(1, std::memory_order_relaxed);
}

std::vector<EventRow> ListEventRows(EventTable table) {
    if (table >= EventTable::Count)
        return {};
    auto& c = Cache();
    std::lock_guard<std::mutex> lk(c.mu);
    return Rows(c, table);
}

std::vector<DialogueRow> ListDialogueRows() {
    auto& c = Cache();
    std::lock_guard<std::mutex> lk(c.mu);
    return c.dialogue;
}

u64 EventDataRevision() {
    return g_revision.load(std::memory_order_relaxed);
}

const SpnEntry* FindSpn(std::string_view id) {
    auto& c = Cache();
    std::lock_guard<std::mutex> lk(c.mu);
    return FindIn(c.spn, id);
}
const SplEntry* FindSpl(std::string_view id) {
    auto& c = Cache();
    std::lock_guard<std::mutex> lk(c.mu);
    return FindIn(c.spl, id);
}
const UbrEntry* FindUbr(std::string_view id) {
    auto& c = Cache();
    std::lock_guard<std::mutex> lk(c.mu);
    return FindIn(c.ubr, id);
}
const SndEntry* FindSnd(std::string_view id) {
    auto& c = Cache();
    std::lock_guard<std::mutex> lk(c.mu);
    return FindIn(c.snd, id);
}

void PrefetchEventAssetSlots(renderer::assets::AssetManager& assets) {
    using AssetKind = renderer::assets::AssetKind;
    auto& c = Cache();
    // Snapshot the path lists under the cache lock, then Acquire outside
    // it — AssetManager has its own mutex and we'd otherwise hold both.
    std::vector<std::string> textures;
    std::vector<std::string> models;
    std::vector<u32> oldSlots;
    {
        std::lock_guard<std::mutex> lk(c.mu);
        oldSlots.swap(c.prefetchSlots);
        textures.reserve(c.spl.size() + c.ubr.size());
        models.reserve(c.spn.size());
        for (const auto& [_, e] : c.spl)
            if (!e.file.empty()) textures.push_back(e.file);
        for (const auto& [_, e] : c.ubr)
            if (!e.file.empty()) textures.push_back(e.file);
        for (const auto& [_, e] : c.spn)
            if (!e.modelPath.empty()) models.push_back(e.modelPath);
    }
    for (u32 s : oldSlots) assets.Release(s);

    std::vector<u32> fresh;
    fresh.reserve(textures.size() + models.size());
    constexpr auto kSub = renderer::assets::kSoleSubKind;
    for (const auto& p : textures) fresh.push_back(assets.Acquire(AssetKind::Texture, kSub, p));
    for (const auto& p : models)   fresh.push_back(assets.Acquire(AssetKind::Model, kSub, p));

    std::lock_guard<std::mutex> lk(c.mu);
    c.prefetchSlots = std::move(fresh);
}

void PrefetchEventAssetSlotsForEvents(
    renderer::assets::AssetManager& assets,
    const std::vector<renderer::model::EventObjectConfig>& events)
{
    using AssetKind = renderer::assets::AssetKind;
    using K = renderer::model::EventObjectConfig::Kind;

    auto& c = Cache();
    // Walk events once; dedupe paths so the same id appearing on
    // multiple nodes only Acquires once. Hold the cache lock while
    // we read the entry tables, drop it before talking to AssetManager.
    std::unordered_set<std::string> textures;
    std::unordered_set<std::string> models;
    {
        std::lock_guard<std::mutex> lk(c.mu);
        for (const auto& e : events) {
            if (e.id.empty()) continue;
            const std::string id = ToLower(e.id);
            switch (e.kind) {
                case K::SPL:
                case K::FPT: {
                    auto it = c.spl.find(id);
                    if (it != c.spl.end() && !it->second.file.empty())
                        textures.insert(it->second.file);
                    break;
                }
                case K::UBR: {
                    auto it = c.ubr.find(id);
                    if (it != c.ubr.end() && !it->second.file.empty())
                        textures.insert(it->second.file);
                    break;
                }
                case K::SPN: {
                    auto it = c.spn.find(id);
                    if (it != c.spn.end() && !it->second.modelPath.empty())
                        models.insert(it->second.modelPath);
                    break;
                }
                default: break;
            }
        }
    }

    std::vector<u32> fresh;
    fresh.reserve(textures.size() + models.size());
    constexpr auto kSub = renderer::assets::kSoleSubKind;
    for (const auto& p : textures) fresh.push_back(assets.Acquire(AssetKind::Texture, kSub, p));
    for (const auto& p : models)   fresh.push_back(assets.Acquire(AssetKind::Model, kSub, p));

    // Append to the session-level slot list so ReleaseEventAssetSlots
    // (called on teardown / re-parse) frees them along with the rest.
    std::lock_guard<std::mutex> lk(c.mu);
    c.prefetchSlots.insert(c.prefetchSlots.end(), fresh.begin(), fresh.end());
}

void ReleaseEventAssetSlots(renderer::assets::AssetManager& assets) {
    auto& c = Cache();
    std::vector<u32> slots;
    {
        std::lock_guard<std::mutex> lk(c.mu);
        slots.swap(c.prefetchSlots);
    }
    for (u32 s : slots) assets.Release(s);
}

void SyncEventDataMode(IContentProvider* cp, renderer::assets::AssetManager& assets) {
    if (!cp || cp->HdMode() == g_hd.load(std::memory_order_relaxed))
        return;
    // An AssetManager slot is keyed by path alone, so the outgoing mode's
    // textures have to fall to a zero refcount before those same paths can
    // re-resolve under the new overlay: release first, acquire second, never
    // both held at once.
    ReleaseEventAssetSlots(assets);
    // Switches the active tables, and parses them only on the session's first
    // visit to this mode.
    LoadEventDataFiles(cp, /*force=*/false);
    PrefetchEventAssetSlots(assets);
}

bool IsSpnCachePopulated() {
    auto& c = Cache();
    std::lock_guard<std::mutex> lk(c.mu);
    return !c.spn.empty();
}
bool IsSplCachePopulated() {
    auto& c = Cache();
    std::lock_guard<std::mutex> lk(c.mu);
    return !c.spl.empty();
}
bool IsUbrCachePopulated() {
    auto& c = Cache();
    std::lock_guard<std::mutex> lk(c.mu);
    return !c.ubr.empty();
}
bool IsSndCachePopulated() {
    auto& c = Cache();
    std::lock_guard<std::mutex> lk(c.mu);
    return !c.snd.empty();
}

} // namespace whiteout::flakes::io
