#include "io/wow/character_roster.h"

#include "io/wow/client_table.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/database/table.h>

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstdio>

namespace whiteout::flakes::io::wow {

namespace {

namespace db = ::whiteout::database;

// Field indices of 12.1.0.69587.
constexpr ClientTableRef kClasses{"dbfilesclient/chrclasses.db2", 1361031, 29};
constexpr u32 kClassName = 0, kClassFile = 1, kClassIcon = 12, kClassArmour = 17;
/// 14 and 15 are an Adventurer and a Traveler, which no player is.
constexpr u32 kPlayerClasses = 13;
constexpr ClientTableRef kGroups{"dbfilesclient/chrcustomizationcategory.db2", 3526439, 6};
constexpr u32 kGroupName = 0, kGroupIcon = 1, kGroupIconChosen = 2, kGroupOrder = 3, kGroupForm = 6;
constexpr u32 kGroupFields = 8; ///< Classic has no name, and the rest one place before.
constexpr ClientTableRef kAtlases{"dbfilesclient/uitextureatlas.db2", 897470, 3};
constexpr u32 kAtlasFile = 0; ///< Its id aside.
constexpr ClientTableRef kPieces{"dbfilesclient/uitextureatlasmember.db2", 897532, 9};
constexpr u32 kPieceName = 0, kPieceAtlas = 2, kPieceLeft = 5, kPieceRight = 6, kPieceTop = 7,
              kPieceBottom = 8, kPieceElement = 9;

constexpr ClientTableRef kPlaces{"dbfilesclient/paperdollitemframe.db2", 1252503, 1};

/// The pieces worth keeping of an interface's 25,000.
constexpr std::array<std::string_view, 8> kKept = {
    "raceicon128-",
    "raceicon-",
    "charactercreate-gendericon-",
    "transmog-gearslot-unassigned-",
    "transmog-icon-hidden",
    "charactercreate-icon-customize-",
    "charactercreate-druidform-",
    "dragonriding-barbershop-icon-category-",
};

/// Portraits that do not go by the race's file name.
constexpr std::array<std::pair<std::string_view, std::string_view>, 6> kPortraits = {{
    {"scourge", "undead"},
    {"highmountaintauren", "highmountain"},
    {"lightforgeddraenei", "lightforged"},
    {"zandalaritroll", "zandalari"},
    {"earthendwarf", "earthen"},
    {"harronir", "haranir"},
}};

std::string Lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

template <class Fn> void EachRow(const db::Table& table, Fn&& fn) {
    for (usize i = 0; i < table.rowCount(); ++i)
        if (const db::Row row = table.row(i); !row.isEncrypted())
            fn(row);
}

u32 U(const db::Row& row, u32 field) {
    return static_cast<u32>(row.getUInt(field));
}

template <class T> const T* ById(const std::vector<T>& rows, u32 id) {
    const auto it = std::find_if(rows.begin(), rows.end(), [&](const T& r) { return r.id == id; });
    return it != rows.end() ? &*it : nullptr;
}

} // namespace

bool CharacterRoster::Load(IContentProvider& provider) {
    *this = {};
    const auto raceRows = ReadClientTable(provider, kChrRacesTable);
    const auto classRows = ReadClientTable(provider, kClasses);
    if (!raceRows || !classRows)
        return false;
    EachRow(*raceRows, [&, at = ChrRacesFields(*raceRows)](const db::Row& row) {
        RosterRace r;
        r.id = row.id();
        r.file = std::string(row.getString(at.file));
        r.name = std::string(row.getString(at.name));
        r.order = static_cast<i32>(row.getInt(at.order));
        // The bits past 31 are the makers' own placeholders.
        const i64 bit = row.getInt(at.bit);
        r.playable = bit >= 0 && bit < 32;
        r.bit = r.playable ? static_cast<i32>(bit) : -1;
        r.side = static_cast<u8>(U(row, at.side));
        r.otherForm = U(row, at.otherForm);
        r.defaultClass = U(row, at.defaultClass);
        races.push_back(std::move(r));
    });
    std::stable_sort(races.begin(), races.end(),
                     [](const RosterRace& a, const RosterRace& b) { return a.order < b.order; });
    EachRow(*classRows, [&](const db::Row& row) {
        if (row.id() == 0 || row.id() > kPlayerClasses)
            return;
        RosterClass c;
        c.id = row.id();
        c.name = std::string(row.getString(kClassName));
        c.file = std::string(row.getString(kClassFile));
        c.icon = U(row, kClassIcon);
        // Its best kind of the four: a paladin's mask has plate alone, a
        // hunter's mail, and the shield's bit is above them.
        const u32 kinds = (U(row, kClassArmour) >> 1) & 0xFu;
        c.armour = static_cast<u8>(std::bit_width(kinds));
        classes.push_back(std::move(c));
    });
    std::sort(classes.begin(), classes.end(),
              [](const RosterClass& a, const RosterClass& b) { return a.id < b.id; });

    // ---- Pictures ----------------------------------------------------------
    std::unordered_map<u32, AtlasPiece> byElement;
    const auto atlasRows = ReadClientTable(provider, kAtlases);
    const auto pieceRows = atlasRows ? ReadClientTable(provider, kPieces) : std::nullopt;
    if (pieceRows) {
        std::unordered_map<u32, u32> files;
        EachRow(*atlasRows, [&, at = FieldsBesideId(*atlasRows)(kAtlasFile)](const db::Row& row) {
            files.emplace(row.id(), U(row, at));
        });
        EachRow(*pieceRows, [&](const db::Row& row) {
            const std::string name = Lower(row.getString(kPieceName));
            if (std::none_of(kKept.begin(), kKept.end(),
                             [&](std::string_view k) { return name.starts_with(k); }))
                return;
            const auto file = files.find(U(row, kPieceAtlas));
            if (file == files.end())
                return;
            const u32 left = U(row, kPieceLeft), right = U(row, kPieceRight);
            const u32 top = U(row, kPieceTop), bottom = U(row, kPieceBottom);
            if (right <= left || bottom <= top)
                return;
            const AtlasPiece piece{file->second, static_cast<u16>(left), static_cast<u16>(top),
                                   static_cast<u16>(right - left), static_cast<u16>(bottom - top)};
            byElement.emplace(U(row, kPieceElement), piece);
            pieces_.emplace(name, piece);
        });
    }

    if (PlaceSign("head").file == 0) {
        if (const auto rows = ReadClientTable(provider, kPlaces)) {
            EachRow(*rows, [&](const db::Row& row) {
                places_.emplace(Lower(row.getString(0)), U(row, 1));
            });
        }
    }

    if (const auto rows = ReadClientTable(provider, kGroups))
        EachRow(*rows,
                [&, before = rows->fields().size() < kGroupFields ? 1u : 0u](const db::Row& row) {
                    RosterGroup g;
                    g.id = row.id();
                    if (before == 0) {
                        g.name = std::string(row.getString(kGroupName));
                    }
                    g.order = static_cast<i32>(row.getInt(kGroupOrder - before));
                    g.form = U(row, kGroupForm - before);
                    const auto piece = [&](u32 field) {
                        const auto it = byElement.find(U(row, field - before));
                        return it != byElement.end() ? it->second : AtlasPiece{};
                    };
                    g.icon = piece(kGroupIcon);
                    g.iconChosen = piece(kGroupIconChosen);
                    groups.push_back(std::move(g));
                });
    std::printf("[wow] roster: %zu races, %zu classes, %zu option groups, %zu pictures\n", races.size(),
                classes.size(), groups.size(), pieces_.size());
    return !races.empty() && !classes.empty();
}

const RosterRace* CharacterRoster::Race(u32 id) const {
    return ById(races, id);
}
const RosterClass* CharacterRoster::Class(u32 id) const {
    return ById(classes, id);
}
const RosterGroup* CharacterRoster::Group(u32 id) const {
    return ById(groups, id);
}

AtlasPiece CharacterRoster::Piece(std::string_view name) const {
    const auto it = pieces_.find(Lower(name));
    return it != pieces_.end() ? it->second : AtlasPiece{};
}

AtlasPiece CharacterRoster::Portrait(std::string_view raceFile, u32 sex) const {
    std::string file = Lower(raceFile);
    for (const auto& [from, to] : kPortraits)
        if (file == from)
            file = to;
    file += sex == 0 ? "-male" : "-female";
    const AtlasPiece large = Piece("raceicon128-" + file);
    return large.file != 0 ? large : Piece("raceicon-" + file); // Classic has the small ones alone.
}

AtlasPiece CharacterRoster::BodySign(u32 sex, bool chosen) const {
    return Piece(std::string("charactercreate-gendericon-") + (sex == 0 ? "male" : "female") +
                 (chosen ? "-selected" : ""));
}

AtlasPiece CharacterRoster::PlaceSign(std::string_view place) const {
    return Piece("transmog-gearslot-unassigned-" + std::string(place) + "-2x");
}

u32 CharacterRoster::PlacePicture(std::string_view place) const {
    const std::string_view name = place == "shoulders" ? "shoulder"
                                  : place == "offhand" ? "secondaryhand"
                                                       : place;
    const auto it = places_.find(std::string(name) + "slot");
    return it != places_.end() ? it->second : 0;
}

bool CharacterRoster::IsPlacePicture(u32 file) const {
    return std::any_of(places_.begin(), places_.end(),
                       [file](const auto& place) { return place.second == file; });
}

} // namespace whiteout::flakes::io::wow
