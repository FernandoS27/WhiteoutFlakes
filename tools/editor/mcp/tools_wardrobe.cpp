// `wardrobe`: a Diablo IV player's or mount's outfit, read, changed and picked
// for, over the same feature Preview's panels are on (features/d4_wardrobe.h).

#include "mcp/tools.h"

#include "app/viewer_app.h"
#include "features/d4_wardrobe.h"
#include "features/game_features.h"

#include <algorithm>
#include <array>
#include <optional>

namespace whiteout::flakes::mcp {

namespace {

using Cell = D4Wardrobe::Cell;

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

/// @p cell as a row; @p word is what wears it.
json::Value RowOf(const Cell& cell, std::string word) {
    static constexpr std::array<std::string_view, D4Wardrobe::kOrigins> kOrigins = {
        "found", "shop", "season", "reliquary", "expansion", "achievement"};
    json::Value row = json::Value::object();
    row.set("word", Str(word));
    if (!cell.name.empty())
        row.set("name", Str(cell.name));
    if (!cell.set.empty())
        row.set("set", Str(cell.set));
    if (cell.origin != D4Wardrobe::Origin::Found)
        row.set("from", Str(kOrigins[static_cast<usize>(cell.origin)]));
    return row;
}

/// The rows of @p list, a slot, a part of the body or `dye`; none when it names
/// nothing this character has.
std::optional<std::vector<json::Value>> List(D4Wardrobe& wardrobe, const std::string& list, const std::string& search) {
    std::vector<json::Value> out;
    const auto add = [&](const std::vector<Cell>& cells, const std::string& prefix, bool filter) {
        for (usize i = 0; i < cells.size(); ++i) {
            if (filter && !wardrobe.Matches(cells[i], search))
                continue;
            // A skin goes by its place.
            out.push_back(RowOf(cells[i], prefix + (list == "skin" ? std::to_string(cells[i].id) : cells[i].file)));
        }
    };
    for (const D4Wardrobe::Slot& slot : wardrobe.Slots())
        if (slot.word == list) {
            add(wardrobe.Looks(slot.id, search), list + ":", false);
            return out;
        }
    if (list == "dye") {
        add(wardrobe.Pigments(), "dye:", true);
        return out;
    }
    const auto body = std::find(kBodyWords.begin(), kBodyWords.end(), list);
    if (body == kBodyWords.end())
        return std::nullopt;
    add(wardrobe.Choices(static_cast<D4Wardrobe::Body>(body - kBodyWords.begin())), list + ":", true);
    return out;
}

} // namespace

ToolOutcome RunWardrobe(ToolContext& context) {
    D4Wardrobe* wardrobe = context.app.Features().D4Outfit();
    using Kind = D4Wardrobe::Kind;
    const Kind who = wardrobe ? wardrobe->Who() : Kind::None;
    if (who == Kind::None)
        return Done(ErrorResult("The active document is no Diablo IV player, mount or dressed NPC. doc_open one by its "
                                "storage path, such as base:meta\\Actor\\barbarianM.acr."));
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
        for (const D4Wardrobe::ClassRow& row : wardrobe->Classes()) {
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
        for (const D4Wardrobe::ClassRow& row : wardrobe->Classes())
            if (row.id == wardrobe->Class())
                out.set("class", Str(row.file));
        out.set("gender", Str(wardrobe->Female() ? "female" : "male"));
    }
    if (who == Kind::Npc)
        out.set("looks", Num(wardrobe->NpcLookCount()));
    json::Value slots = json::Value::array();
    std::string lists;
    for (const D4Wardrobe::Slot& slot : wardrobe->Slots()) {
        json::Value row = slot.worn.id >= 0 ? RowOf(slot.worn, slot.word + ":" + slot.worn.file) : json::Value::object();
        row.set("slot", Str(slot.word));
        if (slot.dye.id >= 0)
            row.set("dye", Str(slot.dye.file));
        if (slot.weapon)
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
    const auto rows = List(*wardrobe, list, context.args.stringOf("search"));
    if (!rows) {
        for (const std::string_view body : kBodyWords)
            if (who == Kind::Player)
                lists += std::string(body) + ", ";
        return Done(ErrorResult("It has no '" + list + "' to list. It has " + lists + "and dye."));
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
