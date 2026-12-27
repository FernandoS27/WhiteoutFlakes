#if WDX_ENABLE_D4

#include "io/smart/d4/world_names.h"

#include "io/name_filter.h" // LowerAscii
#include "io/smart/d4/d4_part.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <utility>

namespace whiteout::flakes::io::d4::smart {

namespace world {

namespace {

constexpr auto kAnyCase = NamePattern::Letters::AnyCase;
/// A word of this strength is a thing or a real part of a building.
constexpr double kThing = 1.95;
/// Two words that say a kind together count for more than one of the same strength.
constexpr double kTwoWords = .2;

/// Helpers and tests, not things: the folder each goes to.
std::string_view HiddenOf(std::string_view name) {
    static const std::pair<std::string_view, NamePattern> kHidden[] = {
        {"Shadow and collision helpers",
         NamePattern(R"((^|_)(shadow(_?[a-z]?\d*)?|shadowproxy|shadow_proxy)(_\d+|_[a-z])?$|)"
                     R"(_shadow_[a-z0-9]{1,2}(_|$)|^shadowblocker|(^|_)(non|un)?walkable|shadow_?caster|^phys?_|)"
                     R"(collision(_|$)(?!.*prop)|lom_water|shadow_proxy|(^|_)occluder|invis(ible)?(_|$)|navmesh|)"
                     R"(invisible|camera_?blocker)",
                     kAnyCase)},
        {"Markers and symbols",
         NamePattern(R"(^symbol|^\d*m?_?(cube|sphere|plane|ring)$|^1mcube|^material_sphere|^dmp_|particle_marker|)"
                     R"(shadersample|^scece_dev|black_?screen|bknd_plane|obscurer|proxy_emitter|^spawned_|)"
                     R"(proximity_arr|interactive_blending|^(igc|chr)_.*plane|_plane$|_spawner_|hardpoint|)"
                     R"(^start_location|^axe[ _]|^emitter|^nav_)",
                     kAnyCase)},
        {"Tests and blockouts",
         NamePattern(R"(^(z?z?test|smoketest|blockout|gizmoblockout|debug|placeholder|prototype|dnu|do_not_use|)"
                     R"(template_|templateworld|nscott)|_blockout|techart|clicky_template|)"
                     R"(^(surface|style|talkinghead)test|^designkit|_prototype(_|$)|placementtest|)"
                     R"((?<!^igc)_test(_|$)|testasset|_tinytest|_wip(_|$)|_proto$)",
                     kAnyCase)},
        {"Encrypted names", NamePattern("^_encrypted_", kAnyCase)}};
    for (const auto& [folder, pattern] : kHidden)
        if (pattern.In(name))
            return folder;
    return {};
}

bool IsEffect(std::string_view name) {
    static const NamePattern kEffect(
        R"(^(fxkit|vfx|environmentvfx|env_vfx|interactivevfx|vfxworld)|_vfxonly|^propvfx|^tempfx|projectile|)"
        R"(_proj\d*$|movingtrail|^(necro|sorcerer|rogue|legendary)_|^electriclance|^pvp_openworld|planedrift|)"
        R"(_light_object)",
        kAnyCase);
    return kEffect.In(name);
}

/// A word of a name in small letters, and what is known of it.
struct Token {
    std::string_view text;
    const Word* word = nullptr;

    bool Is(u16 role) const {
        return word && word->Is(role);
    }
    double Strength() const {
        return word ? word->strength : 0;
    }
};

/// The words of a name as its rules see them, in three steps: glued ones are cut,
/// places are taken out, and two that are one are joined.
class Reader {
public:
    explicit Reader(std::string_view name) : name_(name) {
        const Words::Kit kit = words_.KitOf(name);
        kit_ = kit.path;
        // The size of a piece says nothing, nor that it is there once more for the wardrobe.
        static const NamePattern kWardrobe(R"(_wardrobe(_mount)?(_world)?(?=_|$))", kAnyCase);
        static const NamePattern kSize(
            R"((?i:(?<![a-z])\d*mx\d*m?(?![a-z]))|)"
            R"((?<![A-Za-z])\d+(?:pt\d+)?(?:[mM](?![a-z]))?(?:[xX]\d*(?:pt\d+)?[mM]?(?![a-z]))?(?=[_\-A-Z ]|$))");
        text_ = kSize.Replace(kWardrobe.Replace(kit.rest, ""), "_");
        const std::vector<std::string_view> parts = PartsOf(text_);
        for (char& c : text_)
            c = LowerAscii(c);
        Cut(parts);
        TakePlaces();
        JoinTwos();
    }
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;

    Thing Read() const {
        Thing thing;
        thing.kit = kit_;
        thing.place = place_;
        const std::vector<bool> covers = Covers();
        FindKind(covers, thing);
        Keep(covers, thing);
        return thing;
    }

private:
    void Cut(const std::vector<std::string_view>& parts) {
        std::vector<std::string_view> cut;
        for (const std::string_view part : parts) {
            if (IsDigit(part[0]))
                continue;
            const Word* word = words_.Find(part);
            if (word && (word->kind || word->Is(Word::kState | Word::kSize))) {
                tokens_.push_back({part, word});
                continue;
            }
            cut.clear();
            words_.Cut(part, cut);
            for (const std::string_view each : cut)
                tokens_.push_back({each, words_.Find(each)});
        }
    }

    /// The place stands in the row's folders: its words say no more.
    void TakePlaces() {
        std::vector<Token> left;
        for (usize i = 0; i < tokens_.size(); ++i) {
            const Word* place = Two(i);
            if (place && place->place)
                ++i;
            else if (place = tokens_[i].word; !place || !place->place) {
                left.push_back(tokens_[i]);
                continue;
            }
            if (!place_)
                place_ = place->place;
        }
        tokens_ = std::move(left);
    }

    void JoinTwos() {
        std::vector<Token> joined;
        for (usize i = 0; i < tokens_.size(); ++i)
            if (const Word* two = Two(i); two && !two->one.empty()) {
                joined.push_back({two->one, words_.Find(two->one)});
                ++i;
            } else {
                joined.push_back(tokens_[i]);
            }
        tokens_ = std::move(joined);
    }

    /// What the words @p i and the one behind it say together.
    const Word* Two(usize i) const {
        return i + 1 < tokens_.size() && tokens_[i].Is(Word::kFirstOfTwo)
                   ? words_.FindTwo(tokens_[i].text, tokens_[i + 1].text)
                   : nullptr;
    }

    /// Which words only say what lies on the thing.
    std::vector<bool> Covers() const {
        const usize count = tokens_.size();
        const bool heap = std::any_of(tokens_.begin(), tokens_.end(), [](const Token& token) {
            return token.text == "clicky" || token.text == "clickies" || token.text == "clickable" ||
                   token.text == "clickables";
        });
        usize thing = count;
        for (usize i = 0; i < count && thing == count; ++i) {
            const Word* two = i != 0 ? Two(i - 1) : nullptr;
            if ((!tokens_[i].Is(Word::kCover) && tokens_[i].Strength() >= kThing) || (two && two->strength >= kThing))
                thing = i;
        }
        std::vector<bool> covers(count);
        for (usize i = 0; i < count; ++i)
            covers[i] = tokens_[i].Is(Word::kCover) &&
                        (heap || (i > thing && (i + 1 == count || !tokens_[i + 1].Is(Word::kPile))));
        return covers;
    }

    void FindKind(const std::vector<bool>& covers, Thing& thing) const {
        constexpr double kFirm = 2.5, kFirmer = 3.2;
        const Word* best = nullptr;
        for (usize i = 0; i < tokens_.size(); ++i) {
            if (covers[i])
                continue;
            const Word* word = i != 0 ? Two(i - 1) : nullptr;
            double strength = kTwoWords;
            if (!word || !word->kind) {
                word = tokens_[i].word;
                strength = 0;
            }
            if (!word || !word->kind)
                continue;
            strength += word->strength;
            const bool inside = thing.strength >= kFirm && best->holds && word->held && strength < kFirmer;
            if (strength >= thing.strength && !inside) {
                best = word;
                thing.strength = strength;
            }
        }
        if (!best) {
            // Props of films are glued words: `donandeskbowl`.
            static const NamePattern kFilm("igc|conv", kAnyCase);
            if (kFilm.Starts(name_))
                for (const Token& token : tokens_)
                    if (const Word* end = ThingAtEnd(token.text)) {
                        best = end;
                        thing.strength = end->strength;
                    }
        }
        if (best)
            thing.kind = best->kind;
    }

    /// The longest end of @p run that names a thing.
    const Word* ThingAtEnd(std::string_view run) const {
        constexpr usize kShortest = 4;
        constexpr double kSure = 2.9;
        for (usize from = 1; from + kShortest <= run.size(); ++from)
            if (const Word* word = words_.Find(run.substr(from)); word && word->strength >= kSure)
                return word;
        return nullptr;
    }

    /// The words of the row, and those that tell a state.
    void Keep(const std::vector<bool>& covers, Thing& thing) const {
        constexpr double kFirm = 2.9;
        std::vector<Token> kept, states;
        for (usize i = 0; i < tokens_.size(); ++i) {
            const Token& token = tokens_[i];
            if (token.text.size() == 1 || token.Is(Word::kNoise))
                continue;
            const bool ofPile =
                token.Is(Word::kSurface) && i + 1 < tokens_.size() && tokens_[i + 1].Is(Word::kPile);
            (covers[i] || (token.Is(Word::kState) && !ofPile) ? states : kept).push_back(token);
        }
        if (kept.empty())
            std::swap(kept, states);
        // The state is the thing itself: `Mossy_02` is moss.
        const auto namesKind = [](const Token& token) { return token.word && token.word->kind; };
        if (thing.kind && thing.strength < kFirm && std::none_of(kept.begin(), kept.end(), namesKind)) {
            const auto isThing = [&](const Token& token) { return namesKind(token) && token.word->kind == thing.kind; };
            const usize had = kept.size();
            for (const Token& token : states)
                if (isThing(token) && std::none_of(kept.begin(), kept.begin() + had, [&](const Token& other) {
                        return other.text == token.text;
                    }))
                    kept.push_back(token);
            std::erase_if(states, isThing);
        }
        for (const Token& token : kept)
            thing.words.emplace_back(token.text);
        thing.states = static_cast<u32>(states.size());
    }

    const Words& words_ = Words::Get();
    std::string_view name_;
    std::string text_; ///< What the tokens point into.
    std::vector<Token> tokens_;
    Path kit_, place_;
};

/// @p words as they are written, none twice in a row.
std::string Shown(std::span<const std::string> words) {
    std::string out;
    std::string_view before;
    for (const std::string& word : words) {
        const std::string_view shown = Words::Get().Shown(word);
        if (!shown.empty() && shown != before) {
            if (!out.empty())
                out += ' ';
            out += shown;
        }
        before = shown;
    }
    return out;
}

/// `N`, `SE`, `NSEW`: the sides a piece of ground is open to.
bool IsSides(std::string_view s) {
    return !s.empty() && s.size() <= 4 && s.find_first_not_of("NSEW") == std::string_view::npos;
}

/// Whether @p s is a code of a piece and no word of a name.
bool IsCode(std::string_view s) {
    static const NamePattern kCode(
        R"(^(CN\d+|CNX[NSEW]{1,2}|[NSEW]{1,4}|TR\d*|FLEX\d*|POI|FILLER|Filler|Arena|Entrance|[NS]\d+|[EW]\d+)$)");
    return kCode.Starts(s);
}

bool IsOfGrid(std::string_view s, std::string_view sides) {
    return s.size() > 1 && sides.find(s[0]) != std::string_view::npos && IsDigits(s.substr(1));
}

/// The parts of @p s between `_`, empty ones too.
std::vector<std::string_view> Fields(std::string_view s) {
    std::vector<std::string_view> out;
    for (usize from = 0;;) {
        const usize end = s.find('_', from);
        out.push_back(s.substr(from, end - from));
        if (end == std::string_view::npos)
            return out;
        from = end + 1;
    }
}

std::string LowerWords(std::string_view s) {
    std::vector<std::string> words;
    for (const std::string_view part : PartsOf(s))
        words.push_back(Lower(part));
    return Join(words);
}

/// What the piece with these @p codes is.
std::string PieceOfCodes(std::span<const std::string_view> codes) {
    const auto any = [&](auto&& is) { return std::any_of(codes.begin(), codes.end(), is); };
    if (any([](std::string_view c) { return c == "Arena"; }))
        return "arenas";
    if (any([](std::string_view c) { return c == "Entrance"; }))
        return "entrances";
    if (any([](std::string_view c) { return Lower(c) == "filler"; }))
        return "filler";
    if (any([](std::string_view c) { return c.starts_with("TR"); }))
        return "climbs and drops";
    if (any([](std::string_view c) { return c.starts_with("CN"); }))
        return "open areas";
    static constexpr std::string_view kBySides[] = {"pieces", "dead ends", "corridors and corners", "junctions",
                                                    "crossings"};
    const auto sides = std::find_if(codes.begin(), codes.end(), IsSides);
    return std::string(kBySides[sides == codes.end() ? 0 : sides->size()]);
}

} // namespace

std::vector<std::string_view> PartsOf(std::string_view name) {
    std::vector<std::string_view> out;
    const auto run = [&](usize from, auto&& is) {
        while (from < name.size() && is(name[from]))
            ++from;
        return from;
    };
    for (usize i = 0; i < name.size();) {
        usize end = i + 1;
        if (IsDigit(name[i])) {
            end = run(i, IsDigit);
        } else if (IsSmall(name[i])) {
            end = run(i, IsSmall);
        } else if (IsCapital(name[i])) {
            // The last capital of `BIGDoor` is of the next word.
            end = run(i, IsCapital);
            if (end < name.size() && IsSmall(name[end]))
                end = end - i > 1 ? end - 1 : run(end, IsSmall);
        } else {
            ++i;
            continue;
        }
        out.push_back(name.substr(i, end - i));
        i = end;
    }
    return out;
}

Thing ThingOf(std::string_view name) {
    Thing thing = Reader(name).Read();
    thing.hidden = HiddenOf(name);
    thing.effect = IsEffect(name);
    return thing;
}

std::string TitleOf(std::span<const std::string> words, const Path& head) {
    const Words& known = Words::Get();
    usize cut = 0;
    if (head)
        for (usize i = 0; i < words.size(); ++i) {
            const Word* two = i != 0 ? known.FindTwo(words[i - 1], words[i]) : nullptr;
            if (known.KindOf(words[i]) == head || (two && two->kind == head))
                cut = i + 1;
        }
    if (cut == 0) {
        cut = words.size();
        while (cut > 1 && known.Is(words[cut - 1], Word::kAdjective | Word::kSize))
            --cut;
    }
    std::string title = Shown(words.first(cut));
    const std::string rest = Shown(words.subspan(cut));
    if (!title.empty() && !rest.empty())
        title += ", ";
    return Capital(title + rest);
}

GroundPiece GroundPieceOf(std::string_view name) {
    const std::vector<std::string_view> parts = Fields(name);
    if (Lower(parts[0]) == "tt") {
        static const NamePattern kCodes(R"(_(FLEX|POI|TR8|[NSEW]{1,4}|\d+)(?=_|$))");
        std::string piece = kCodes.Replace(name.substr(std::min<usize>(3, name.size())), "");
        std::replace(piece.begin(), piece.end(), '_', ' ');
        return {{}, std::string(kTransitions), piece};
    }
    usize at = 1;
    while (at < parts.size() && !IsCode(parts[at]))
        ++at;
    const std::string front = Join(std::span(parts).first(at), "_");
    const std::span<const std::string_view> rest = std::span(parts).subspan(at);

    GroundPiece out;
    const Words::Kit kit = Words::Get().KitOf(front);
    out.kit = kit.path;
    if (kit.path) {
        out.set = kit.path.sub.empty() || kit.path.sub.starts_with("Shared") ? kit.path.folder : kit.path.sub;
        for (const std::string_view part : PartsOf(kit.rest))
            if (!IsDigit(part[0]) && part.size() > 1)
                out.set += ' ' + Lower(part);
    } else {
        out.set = Capital(LowerWords(front));
    }
    if (rest.size() > 1 && IsOfGrid(rest[0], "NS") && IsOfGrid(rest[1], "EW"))
        return out;
    std::vector<std::string_view> names, codes;
    for (const std::string_view part : rest)
        if (IsCode(part))
            codes.push_back(part);
        else if (!IsDigits(part))
            names.push_back(part);
    out.piece = names.empty() ? PieceOfCodes(codes) : LowerWords(Join(names));
    return out;
}

} // namespace world

namespace {

std::vector<std::string> Levels(const world::Path& path) {
    if (!path)
        return {};
    return {std::string(path.top), std::string(path.folder), std::string(path.sub)};
}

} // namespace

WorldName WorldOfName(std::string_view name) {
    const world::Thing thing = world::ThingOf(name);
    return {!thing.hidden.empty(), Levels(thing.kind), Levels(thing.kit ? thing.kit : thing.place)};
}

std::vector<std::string> GroundOfName(std::string_view name) {
    return Levels(world::GroundPieceOf(name).kit);
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4
