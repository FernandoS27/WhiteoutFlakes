#include "edit/track_set_edits.h"

#include <algorithm>
#include <cctype>
#include <string>

namespace whiteout::flakes::edit {

namespace {

bool Same(const wem::TrackSet& a, const wem::TrackSet& b) {
    return a.name == b.name && a.channels == b.channels;
}

bool Same(const std::vector<wem::ClipTrackSet>& a, const std::vector<wem::ClipTrackSet>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const wem::ClipTrackSet& x, const wem::ClipTrackSet& y) {
        return x.set == y.set && x.priority == y.priority;
    });
}

bool Same(const TrackSetState& a, const TrackSetState& b) {
    return std::equal(a.sets.begin(), a.sets.end(), b.sets.begin(), b.sets.end(),
                      [](const wem::TrackSet& x, const wem::TrackSet& y) { return Same(x, y); }) &&
           std::equal(a.uses.begin(), a.uses.end(), b.uses.begin(), b.uses.end(),
                      [](const auto& x, const auto& y) { return Same(x, y); }) &&
           a.defaults == b.defaults;
}

std::vector<wem::TrackSet>* SetsOf(wem::Document& document, u32 model) {
    return model < document.models.size() ? &document.models[model].trackSets : nullptr;
}

std::string Lower(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

} // namespace

TrackSetState CaptureTrackSets(const wem::Document& document, u32 model) {
    TrackSetState state;
    if (model >= document.models.size())
        return state;
    state.sets = document.models[model].trackSets;
    state.uses.resize(document.clips.size());
    state.defaults.resize(document.clips.size(), 0);
    for (usize c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model)
            continue;
        state.uses[c] = clip.trackSets;
        state.defaults[c] = clip.containers.empty() ? 0 : clip.containers.front().priority;
    }
    return state;
}

TrackSetEdit FinishTrackSets(const wem::Document& document, u32 model, TrackSetState before,
                             std::vector<wem::AnimChannel> appended) {
    TrackSetEdit edit;
    edit.after = CaptureTrackSets(document, model);
    edit.before = std::move(before);
    edit.appended = std::move(appended);
    edit.changed = !edit.appended.empty() || !Same(edit.before, edit.after);
    return edit;
}

u32 AddTrackSet(wem::Document& document, u32 model, std::string_view name) {
    std::vector<wem::TrackSet>* sets = SetsOf(document, model);
    if (!sets)
        return wem::kInvalidIndex;
    const std::string base = name.empty() ? std::string("TrackSet") : std::string(name);
    std::string unique = base;
    const auto taken = [&](const std::string& candidate) {
        return std::any_of(sets->begin(), sets->end(), [&](const wem::TrackSet& s) { return s.name == candidate; });
    };
    for (u32 n = 2; taken(unique); ++n)
        unique = base + std::to_string(n);
    wem::TrackSet& made = sets->emplace_back();
    made.name = unique;
    return static_cast<u32>(sets->size() - 1);
}

void RenameTrackSet(wem::Document& document, u32 model, u32 set, std::string_view name) {
    std::vector<wem::TrackSet>* sets = SetsOf(document, model);
    if (sets && set < sets->size() && !name.empty())
        (*sets)[set].name = std::string(name);
}

void RemoveTrackSet(wem::Document& document, u32 model, u32 set) {
    std::vector<wem::TrackSet>* sets = SetsOf(document, model);
    if (!sets || set >= sets->size())
        return;
    sets->erase(sets->begin() + set);
    for (wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        std::erase_if(clip.trackSets, [&](const wem::ClipTrackSet& use) { return use.set == set; });
        for (wem::ClipTrackSet& use : clip.trackSets)
            if (use.set > set && use.set != wem::kInvalidIndex)
                --use.set;
    }
}

std::vector<wem::AnimChannel> SetTrackSetRows(wem::Document& document, u32 model, u32 set,
                                              std::span<const TrackRow> rows, bool include) {
    std::vector<wem::AnimChannel> appended;
    std::vector<wem::TrackSet>* sets = SetsOf(document, model);
    if (!sets || set >= sets->size())
        return appended;
    wem::Model& owner = document.models[model];
    for (const TrackRow& row : rows) {
        const wem::AnimChannel* channel = FindChannel(owner, row.target);
        if (!channel) {
            if (!include)
                continue;
            // Declared the way a first key declares it, so a key set later
            // joins the same channel and plays in this set.
            wem::AnimChannel made;
            made.id = owner.animChannels.nextFreeId();
            made.target = row.target;
            made.valueType = row.type;
            owner.animChannels.add(made);
            appended.push_back(made);
            channel = owner.animChannels.find(made.id);
        }
        std::vector<u32>& ids = (*sets)[set].channels;
        const auto at = std::find(ids.begin(), ids.end(), channel->id);
        if (include && at == ids.end())
            ids.push_back(channel->id);
        else if (!include && at != ids.end())
            ids.erase(at);
    }
    return appended;
}

const wem::ClipTrackSet* ClipTrackSetUse(const wem::Document& document, u32 clip, u32 set) {
    if (clip >= document.clips.size())
        return nullptr;
    for (const wem::ClipTrackSet& use : document.clips[clip].trackSets)
        if (use.set == set)
            return &use;
    return nullptr;
}

i32 LowestTrackSetPriority(const wem::Document& document, u32 clip, u32 set) {
    if (clip >= document.clips.size() || document.clips[clip].model >= document.models.size())
        return 0;
    const wem::Clip& target = document.clips[clip];
    const std::vector<wem::TrackSet>& sets = document.models[target.model].trackSets;
    // A game that plays one layer gets nothing from a set below what it splits
    // from, and loses its tracks to rest in the preview (§3.4).
    if (wem::GameOf(document.defaultProfile) != wem::Game::Warcraft || set >= sets.size())
        return 0;
    return wem::TrackSetFloor(target, sets[set]) + 1;
}

void SetClipTrackSet(wem::Document& document, u32 model, u32 clip, u32 set, bool used, i32 priority) {
    if (clip >= document.clips.size() || document.clips[clip].model != model || model >= document.models.size() ||
        set >= document.models[model].trackSets.size())
        return;
    std::vector<wem::ClipTrackSet>& uses = document.clips[clip].trackSets;
    const auto at = std::find_if(uses.begin(), uses.end(), [&](const wem::ClipTrackSet& use) { return use.set == set; });
    if (used && at == uses.end())
        uses.push_back({set, std::max(priority, LowestTrackSetPriority(document, clip, set))});
    else if (!used && at != uses.end())
        uses.erase(at);
}

void SetClipTrackSetPriority(wem::Document& document, u32 clip, u32 set, i32 priority) {
    if (clip >= document.clips.size())
        return;
    const i32 lowest = LowestTrackSetPriority(document, clip, set);
    for (wem::ClipTrackSet& use : document.clips[clip].trackSets)
        if (use.set == set)
            use.priority = std::max(priority, lowest);
}

i32 ClipDefaultPriority(const wem::Document& document, u32 clip) {
    if (clip >= document.clips.size() || document.clips[clip].containers.empty())
        return 0;
    return document.clips[clip].containers.front().priority;
}

void SetClipDefaultPriority(wem::Document& document, u32 clip, i32 priority) {
    if (clip >= document.clips.size())
        return;
    wem::Clip& target = document.clips[clip];
    if (target.containers.empty())
        target.containers.emplace_back();
    // The default may not climb to a set it plays (§3.4).
    if (wem::GameOf(document.defaultProfile) == wem::Game::Warcraft)
        for (const wem::ClipTrackSet& use : target.trackSets)
            priority = std::min(priority, use.priority - 1);
    target.containers.front().priority = priority;
}

i32 Sc2NamePriority(std::string_view clipName) {
    // The appendix's expressions in its order, the first match winning. Each is
    // a prefix (`^Name.*`, and `^Name` alone, which a search matches the same
    // way) but for `.*Fidget.*`, matched without case. Rows a broader one
    // shadows (`Stand Channel End`) stay, in the shipped order.
    struct Rule {
        const char* text;
        bool anywhere;
        i32 priority;
    };
    static constexpr Rule kRules[] = {
        {"attack", false, 9},
        {"birth", false, 7},
        {"build", false, 8},
        {"burrow", false, 8},
        {"unburrow", false, 8},
        {"click", false, 3},
        {"cover", false, 4},
        {"death", false, 11},
        {"dead", false, 11},
        {"fidget", true, 7},
        {"flail", false, 8},
        {"gather", false, 8},
        {"gl", false, 12},
        {"highlight", false, 11},
        {"hover", false, 6},
        {"jump", false, 8},
        {"kill", false, 8},
        {"lighting", false, 11},
        {"land", false, 8},
        {"morph", false, 8},
        {"pickup", false, 4},
        {"ready", false, 5},
        {"reload", false, 8},
        {"run", false, 6},
        {"silentkill", false, 8},
        {"spell", false, 9},
        {"stand victory", false, 7},
        {"stand dance", false, 7},
        {"stand channel start", false, 8},
        {"stand channel", false, 6},
        {"stand channel end", false, 8},
        {"stand cover ready talk", false, 6},
        {"stand attached start", false, 6},
        {"stand attached end", false, 6},
        {"stand burrow start", false, 8},
        {"stand burrow end", false, 8},
        {"stand burrow", false, 6},
        {"stand listen", false, 4},
        {"stand morph", false, 6},
        {"stand start", false, 4},
        {"stand unpowered start", false, 10},
        {"stand unpowered end", false, 10},
        {"stand unpowered", false, 8},
        {"stand work start", false, 8},
        {"stand work end", false, 8},
        {"stand work", false, 6},
        {"stand", false, 3},
        {"thrown", false, 11},
        {"walk start", false, 6},
        {"walk end", false, 6},
        {"walk", false, 5},
        {"talk", false, 4},
        {"corrupted", false, 6},
        {"work", false, 6},
        {"fly start", false, 6},
        {"fly end", false, 6},
        {"fly", false, 5},
        {"dialog", false, 10},
        {"angryeyes", false, 12},
        {"closedeyes", false, 13},
        {"feareyes", false, 12},
        {"happyeyes", false, 12},
        {"neutraleyes", false, 12},
        {"sadeyes", false, 12},
        {"seriouseyes", false, 12},
        {"surpriseeyes", false, 12},
        {"eye glow", false, 11},
        {"eye detect", false, 12},
        {"eye blink", false, 12},
    };
    const std::string name = Lower(clipName);
    for (const Rule& rule : kRules) {
        const usize at = name.find(rule.text);
        if (rule.anywhere ? at != std::string::npos : at == 0)
            return rule.priority;
    }
    return 5;
}

u32 ApplySc2NamePriorities(wem::Document& document, u32 model) {
    u32 changed = 0;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        const i32 wanted = Sc2NamePriority(document.clips[c].name);
        if (ClipDefaultPriority(document, c) == wanted && !document.clips[c].containers.empty())
            continue;
        SetClipDefaultPriority(document, c, wanted);
        ++changed;
    }
    return changed;
}

u32 TrackSetUses(const wem::Document& document, u32 model, u32 set) {
    u32 clips = 0;
    for (u32 c = 0; c < document.clips.size(); ++c)
        clips += document.clips[c].model == model && ClipTrackSetUse(document, c, set) ? 1u : 0u;
    return clips;
}

} // namespace whiteout::flakes::edit
