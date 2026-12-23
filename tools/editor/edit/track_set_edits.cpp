#include "edit/track_set_edits.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

bool Same(const wem::TrackSet& a, const wem::TrackSet& b) {
    return a.name == b.name && a.channels == b.channels;
}

bool Same(const std::vector<wem::ClipTrackSet>& a, const std::vector<wem::ClipTrackSet>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const wem::ClipTrackSet& x, const wem::ClipTrackSet& y) {
        return x.set == y.set && x.priority == y.priority && x.concurrent == y.concurrent;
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

void SetClipTrackSetConcurrent(wem::Document& document, u32 clip, u32 set, bool concurrent) {
    if (clip >= document.clips.size())
        return;
    for (wem::ClipTrackSet& use : document.clips[clip].trackSets)
        if (use.set == set)
            use.concurrent = concurrent;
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

namespace {

// The subset of expressions `animpriorities.txt` writes: `^` anchors, `.` is
// any character, `x*` repeats; everything else is itself, compared without
// case. Unanchored, it is a search, as the game's is.
bool Same(char a, char b) {
    return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
}

bool MatchHere(std::string_view re, std::string_view text);

bool MatchStar(char c, std::string_view re, std::string_view text) {
    for (;;) {
        if (MatchHere(re, text))
            return true;
        if (text.empty() || (c != '.' && !Same(text.front(), c)))
            return false;
        text.remove_prefix(1);
    }
}

bool MatchHere(std::string_view re, std::string_view text) {
    if (re.empty())
        return true;
    if (re.size() > 1 && re[1] == '*')
        return MatchStar(re[0], re.substr(2), text);
    if (re == "$")
        return text.empty();
    if (!text.empty() && (re[0] == '.' || Same(re[0], text.front())))
        return MatchHere(re.substr(1), text.substr(1));
    return false;
}

bool Matches(std::string_view re, std::string_view text) {
    if (!re.empty() && re.front() == '^')
        return MatchHere(re.substr(1), text);
    for (;; text.remove_prefix(1)) {
        if (MatchHere(re, text))
            return true;
        if (text.empty())
            return false;
    }
}

/// The StarCraft II Art Tools' Animation Priorities appendix, in its order:
/// what the game's own file holds, for when it cannot be read.
constexpr std::pair<const char*, i32> kBuiltInPriorities[] = {
    {"^Attack.*", 9},
    {"^Birth.*", 7},
    {"^Build.*", 8},
    {"^Burrow.*", 8},
    {"^Unburrow.*", 8},
    {"^Click.*", 3},
    {"^Cover.*", 4},
    {"^Death.*", 11},
    {"^Dead.*", 11},
    {".*Fidget.*", 7},
    {"^Flail B*", 9},
    {"^Flail.*", 8},
    {"^Gather.*", 8},
    {"^GL.*", 12},
    {"^Highlight.*", 11},
    {"^Hover.*", 6},
    {"^Jump.*", 8},
    {"^Kill.*", 8},
    {"^Lighting.*", 11},
    {"^Land.*", 8},
    {"^Morph.*", 8},
    {"^Pickup.*", 4},
    {"^Ready.*", 5},
    {"^Reload.*", 8},
    {"^Run.*", 6},
    {"^Silentkill.*", 8},
    {"^Spell.*", 9},
    {"^Stand Victory", 7},
    {"^Stand Dance", 7},
    {"^Stand Channel Start", 8},
    {"^Stand Channel", 6},
    {"^Stand Channel End", 8},
    {"^Stand Cover Ready Talk", 6},
    {"^Stand Cover.*", 4},
    {"^Stand Attached Start", 6},
    {"^Stand Attached End", 6},
    {"^Stand Burrow Start", 8},
    {"^Stand Burrow End", 8},
    {"^Stand Burrow", 6},
    {"^Stand Listen.*", 4},
    {"^Stand Morph", 6},
    {"^Stand Start", 4},
    {"^Stand Unpowered Start", 10},
    {"^Stand Unpowered End", 10},
    {"^Stand Unpowered", 8},
    {"^Stand Work Start", 8},
    {"^Stand Work End", 8},
    {"^Stand Work", 6},
    {"^Stand.*", 3},
    {"^Thrown.*", 11},
    {"^Walk Start", 6},
    {"^Walk End", 6},
    {"^Walk.*", 5},
    {"^Talk.*", 4},
    {"^Corrupted.*", 6},
    {"^Work.*", 6},
    {"^Fly Start", 6},
    {"^Fly End", 6},
    {"^Fly", 5},
    {"^Dialog.*", 10},
    {"^AngryEyes", 12},
    {"^ClosedEyes", 13},
    {"^FearEyes", 12},
    {"^HappyEyes", 12},
    {"^NeutralEyes", 12},
    {"^SadEyes", 12},
    {"^SeriousEyes", 12},
    {"^SurpriseEyes", 12},
    {"^Eye Glow", 11},
    {"^Eye Detect.*", 12},
    {"^Eye Blink", 12},
    {".*", 5},
};

} // namespace

std::vector<NamePriorityRule> ParseAnimPriorities(std::string_view text) {
    std::vector<NamePriorityRule> rules;
    while (!text.empty()) {
        const usize end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        const usize open = line.find('"');
        const usize close = open == std::string_view::npos ? open : line.find('"', open + 1);
        if (close == std::string_view::npos)
            continue;
        NamePriorityRule rule;
        rule.pattern = std::string(line.substr(open + 1, close - open - 1));
        std::string_view number = line.substr(close + 1);
        while (!number.empty() && (number.front() == ' ' || number.front() == '\t'))
            number.remove_prefix(1);
        if (number.empty() || !std::isdigit(static_cast<unsigned char>(number.front())))
            continue;
        rule.priority = static_cast<i32>(std::strtol(std::string(number).c_str(), nullptr, 10));
        rules.push_back(std::move(rule));
    }
    return rules;
}

std::string AnimPrioritiesPath(wem::ProfileId profile) {
    if (profile == wem::ProfileId::Sc2)
        return "mods/core.sc2mod/base.sc2data/animpriorities.txt";
    if (profile == wem::ProfileId::Heroes)
        return "mods/core.stormmod/base.stormdata/animpriorities.txt";
    return {};
}

i32 Sc2NamePriority(std::string_view clipName, std::span<const NamePriorityRule> rules) {
    if (!rules.empty()) {
        for (const NamePriorityRule& rule : rules)
            if (Matches(rule.pattern, clipName))
                return rule.priority;
        return 5;
    }
    for (const auto& [pattern, priority] : kBuiltInPriorities)
        if (Matches(pattern, clipName))
            return priority;
    return 5;
}

u32 ApplySc2NamePriorities(wem::Document& document, u32 model, std::span<const NamePriorityRule> rules) {
    u32 changed = 0;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        const i32 wanted = Sc2NamePriority(document.clips[c].name, rules);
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
