// `wardrobe`: a Diablo or World of Warcraft player's outfit, or a Diablo IV
// mount's or NPC's, read, changed and picked for, over the same feature Preview's panels are on
// (features/wardrobe.h).

#include "mcp/tools.h"

#include "app/viewer_app.h"
#include "features/d4_wardrobe.h"
#include "features/game_features.h"
#include "features/wardrobe_text.h"
#include "features/wow_wardrobe.h"

#include <algorithm>
#include <array>
#include <optional>

namespace whiteout::flakes::mcp {

namespace {

using Cell = Wardrobe::Cell;

json::Value Str(std::string_view s) {
    return json::Value::string(std::string(s));
}

json::Value Num(usize n) {
    return json::Value::number(static_cast<f64>(n));
}

ToolOutcome Done(ToolResult result) {
    ToolOutcome outcome;
    outcome.result = std::move(result);
    return outcome;
}

/// What an outfit's word for a look, a choice or a dye starts with, by what
/// `list` names.
constexpr std::array<std::string_view, D4Wardrobe::kBodies> kBodyWords = {
    "face", "skin", "hair", "hair_color", "eyes", "beard", "marking", "marking_color", "makeup", "jewelry"};

/// The wardrobe whose character the active tab shows, a Diablo IV NPC's too.
Wardrobe* Shown(const GameFeatures& features) {
    for (Wardrobe* w : features.Wardrobes())
        if (w && w->Who() != Wardrobe::Kind::None)
            return w;
    return nullptr;
}

/// @p cell as a row; @p word is what wears it.
json::Value RowOf(const Wardrobe& wardrobe, const Cell& cell, std::string word) {
    json::Value row = json::Value::object();
    row.set("word", Str(word));
    if (!cell.name.empty())
        row.set("name", Str(cell.name));
    if (!cell.set.empty())
        row.set("set", Str(cell.set));
    // `d4_wardrobe.origin.shop`: a kind goes by the end of its key.
    const auto kinds = wardrobe.Has().kinds;
    if (cell.kind != 0 && cell.kind < kinds.size()) {
        const std::string_view key = kinds[cell.kind];
        row.set("kind", Str(key.substr(key.rfind('.') + 1)));
    }
    if (!cell.also.empty()) {
        json::Value also = json::Value::array();
        for (const std::string& name : cell.also)
            also.push(Str(name));
        row.set("looks_the_same", std::move(also));
    }
    if (cell.versions > 1)
        row.set("versions", Num(cell.versions));
    return row;
}

/// What @p cell is called in an outfit's words.
const std::string& WordOf(const Cell& cell) {
    return cell.word.empty() ? cell.file : cell.word;
}

json::Value Named(std::string word, std::string_view name) {
    json::Value row = json::Value::object();
    row.set("word", Str(word));
    row.set("name", Str(name));
    return row;
}

/// A World of Warcraft body's own lists: the races, the forms it takes and each
/// of its options by name.
std::optional<std::vector<json::Value>> ListBody(const WowWardrobe& wow, const std::string& list,
                                                 const std::string& search) {
    std::vector<json::Value> out;
    const auto add = [&](std::string word, const std::string& name) {
        if (wow.Matches({.name = name}, search))
            out.push_back(Named(std::move(word), name));
    };
    if (list == "race") {
        for (const WowWardrobe::RaceRow& race : wow.Races())
            add("race:" + race.name, race.name);
        return out;
    }
    if (list == "form") {
        for (const WowWardrobe::FormRow& form : wow.Forms())
            add("form:" + (form.word.empty() ? "none" : form.word), form.name);
        return out;
    }
    for (const WowWardrobe::BodyOption& option : wow.BodyOptions()) {
        if (Folded(option.name) != Folded(list))
            continue;
        for (usize i = 0; i < option.choices.size(); ++i)
            add("option" + std::to_string(option.id) + ":" + std::to_string(option.choices[i].id),
                option.choices[i].name.empty() ? std::to_string(i + 1) : option.choices[i].name);
        return out;
    }
    return std::nullopt;
}

/// The rows of @p list, a slot, a part of the body, the colours, `sets` or an
/// option with words; none when it names nothing this character has.
std::optional<std::vector<json::Value>> List(Wardrobe& wardrobe, D4Wardrobe* body, const WowWardrobe* wow,
                                             const std::string& list, const std::string& search) {
    std::vector<json::Value> out;
    const auto add = [&](const std::vector<Cell>& cells, const std::string& prefix, bool filter) {
        for (usize i = 0; i < cells.size(); ++i) {
            if (filter && !wardrobe.Matches(cells[i], search))
                continue;
            // A skin goes by its place.
            out.push_back(RowOf(wardrobe, cells[i],
                                prefix + (list == "skin" ? std::to_string(cells[i].id) : WordOf(cells[i]))));
        }
    };
    const std::vector<Wardrobe::Slot> slots = wardrobe.Slots();
    for (const Wardrobe::Slot& slot : slots)
        if (slot.word == list) {
            add(wardrobe.Looks(slot.id, search), list + ":", false);
            return out;
        }
    const Wardrobe::Traits& has = wardrobe.Has();
    if (list == has.colourList) {
        const auto dyed = std::find_if(slots.begin(), slots.end(), [](const auto& s) { return s.dyed; });
        add(wardrobe.Colours(dyed == slots.end() ? 0 : dyed->id), has.colourWord, true);
        return out;
    }
    if (list == "sets" && has.setsTab) {
        for (const Wardrobe::SetEntry& set : wardrobe.Sets(search))
            for (const Cell& version : set.versions) {
                json::Value row = Named("set:" + WordOf(version), version.set.empty() ? set.name : version.set);
                if (set.versions.size() > 1)
                    row.set("version", Str(version.name));
                row.set("from", Str(set.place.empty() ? set.heading : set.place + ", " + set.heading));
                out.push_back(std::move(row));
            }
        return out;
    }
    if (list == "sets" && has.bundleWord) {
        const std::vector<std::string> bundles = wardrobe.Bundles();
        for (usize b = 0; b < bundles.size(); ++b)
            if (wardrobe.Matches({.name = bundles[b]}, search))
                out.push_back(Named(has.bundleWord + (has.bundleByName ? bundles[b] : std::to_string(b)), bundles[b]));
        return out;
    }
    for (const Wardrobe::Option& option : wardrobe.Options())
        if (!option.word.empty() && option.word == list) {
            for (usize v = 0; v < option.values.size(); ++v)
                out.push_back(Named(option.word + ":" + option.values[v],
                                    v < option.names.size() ? option.names[v] : option.values[v]));
            return out;
        }
    if (wow)
        return ListBody(*wow, list, search);
    const auto part = std::find(kBodyWords.begin(), kBodyWords.end(), list);
    if (!body || part == kBodyWords.end())
        return std::nullopt;
    add(body->Choices(static_cast<D4Wardrobe::Body>(part - kBodyWords.begin())), list + ":", true);
    return out;
}

} // namespace

ToolOutcome RunWardrobe(ToolContext& context) {
    Wardrobe* wardrobe = Shown(context.app.Features());
    D4Wardrobe* d4 = context.app.Features().D4Outfit();
    D4Wardrobe* body = wardrobe == d4 ? d4 : nullptr;
    const WowWardrobe* wow = context.app.Features().WowOutfit();
    wow = wardrobe == wow ? wow : nullptr;
    using Kind = Wardrobe::Kind;
    if (!wardrobe)
        return Done(ErrorResult("The active document is no Diablo or World of Warcraft player, nor a Diablo IV mount or "
                                "dressed NPC. doc_open one by its storage path, such as "
                                "base:meta\\Actor\\barbarianM.acr (Diablo IV), Base/Appearance/Barbarian_Male.app "
                                "(Diablo III) or character/human/male/humanmale_hd.m2 (World of Warcraft)."));
    const Kind who = wardrobe->Who();
    json::Value out = json::Value::object();
    std::string text;

    // Another class or gender first: the outfit is for that one.
    const std::string& name = context.args.stringOf("class");
    const std::string& gender = context.args.stringOf("gender");
    const std::string& list = context.args.stringOf("list");
    const bool read = wardrobe->ReadNow();
    if (!name.empty() || !gender.empty()) {
        if (!read)
            return Done(ErrorResult("This install's wardrobe could not be read, so its classes are not known."));
        if (who != Kind::Player)
            return Done(ErrorResult("class and gender are a player's; the active document is none."));
        std::optional<i32> id;
        std::string known;
        for (const Wardrobe::ClassRow& row : wardrobe->Classes()) {
            known += (known.empty() ? "" : ", ") + row.file;
            if (name.empty() ? row.id == wardrobe->Class() : wardrobe->Matches({.name = row.name, .file = row.file}, name))
                id = row.id;
        }
        if (!id)
            return Done(ErrorResult("No class is called '" + name + "'. The install has " + known + "."));
        wardrobe->Become(*id, gender.empty() ? wardrobe->Female() : gender == "female");
        wardrobe->Settle();
    }
    std::vector<std::string> issues;
    if (const std::string& outfit = context.args.stringOf("outfit"); !outfit.empty()) {
        wardrobe->SetWords(outfit, issues);
        wardrobe->Settle();
    }

    out.set("outfit", Str(wardrobe->Words()));
    text = "It wears " + (wardrobe->Words().empty() ? std::string("nothing") : wardrobe->Words()) + ".";
    if (who == Kind::Player) {
        for (const Wardrobe::ClassRow& row : wardrobe->Classes())
            if (row.id == wardrobe->Class())
                out.set("class", Str(row.file));
        out.set("gender", Str(wardrobe->Female() ? "female" : "male"));
    }
    if (who == Kind::Npc && body)
        out.set("looks", Num(body->NpcLookCount()));
    json::Value slots = json::Value::array();
    std::string lists;
    for (const Wardrobe::Slot& slot : wardrobe->Slots()) {
        json::Value row = slot.worn.id >= 0 ? RowOf(*wardrobe, wardrobe->Told(slot.worn), slot.word + ":" + WordOf(slot.worn))
                                            : json::Value::object();
        row.set("slot", Str(slot.word));
        if (slot.dye.id >= 0)
            row.set("dye", Str(WordOf(slot.dye)));
        if (slot.weapon && wardrobe->Has().arms)
            row.set("in_hand", json::Value::boolean(slot.drawn));
        slots.push(std::move(row));
        lists += slot.word + ", ";
    }
    out.set("slots", std::move(slots));
    if (!issues.empty()) {
        json::Value said = json::Value::array();
        text += " Not all of it was understood:";
        for (const std::string& issue : issues) {
            said.push(Str(issue));
            text += " " + issue + ".";
        }
        out.set("issues", std::move(said));
    }
    if (const std::vector<std::string> missing = wardrobe->Missing(); !missing.empty()) {
        json::Value said = json::Value::array();
        for (const std::string& m : missing)
            said.push(Str(m));
        out.set("missing", std::move(said));
    }

    if (list.empty())
        return Done(TextResult(std::move(text), std::move(out)));
    if (!read)
        return Done(ErrorResult("This install's wardrobe could not be read, so there is nothing to list."));
    const auto rows = List(*wardrobe, body, wow, list, context.args.stringOf("search"));
    if (!rows) {
        if (body && who == Kind::Player)
            for (const std::string_view part : kBodyWords)
                lists += std::string(part) + ", ";
        if (wow) {
            lists += "race, form, ";
            for (const WowWardrobe::BodyOption& option : wow->BodyOptions())
                lists += option.name + ", ";
        }
        for (const Wardrobe::Option& option : wardrobe->Options())
            if (!option.word.empty())
                lists += option.word + ", ";
        if (wardrobe->Has().bundleWord || wardrobe->Has().setsTab)
            lists += "sets, ";
        return Done(ErrorResult("It has no '" + list + "' to list. It has " + lists + "and " +
                                wardrobe->Has().colourList + "."));
    }
    const usize limit = static_cast<usize>(std::max(1.0, context.args.numberOf("limit", 30)));
    const usize from = std::min(rows->size(), static_cast<usize>(std::max(0.0, context.args.numberOf("offset", 0))));
    json::Value shown = json::Value::array();
    for (usize i = from; i < std::min(rows->size(), from + limit); ++i)
        shown.push((*rows)[i]);
    text += " " + std::to_string(rows->size()) + " for " + list + ", " + std::to_string(shown.size()) + " of them from " +
            std::to_string(from) + " here.";
    out.set("list", std::move(shown));
    out.set("list_total", Num(rows->size()));
    return Done(TextResult(std::move(text), std::move(out)));
}

} // namespace whiteout::flakes::mcp
