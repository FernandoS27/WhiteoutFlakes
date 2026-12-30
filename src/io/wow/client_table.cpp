#include "io/wow/client_table.h"

#include "io/wow/unreadable_table.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/database/parser.h>

#include <cstdio>
#include <limits>
#include <utility>

namespace whiteout::flakes::io::wow {

namespace db = ::whiteout::database;

std::optional<db::Table> ReadClientTable(IContentProvider& provider, const ClientTableRef& ref) {
    auto bytes = provider.ReadFile(ref.path);
    if (!bytes || bytes->empty())
        bytes = provider.ReadFile(ContentRef::FromFileId(ref.fileId));
    return ParseClientTable(std::move(bytes), ref);
}

std::optional<db::Table> ParseClientTable(std::optional<std::vector<u8>> bytes, const ClientTableRef& ref) {
    if (!bytes || bytes->empty()) {
        if (FirstReportOf(ref.path))
            std::fprintf(stderr, "[wow] '%s' unreadable by path or by id %u\n", ref.path,
                         ref.fileId);
        return std::nullopt;
    }
    db::Parser parser;
    auto table = parser.parse(std::move(*bytes));
    if (!table) {
        if (FirstReportOf(ref.path))
            for (const auto& issue : parser.getIssues())
                std::fprintf(stderr, "[wow] '%s': %s\n", ref.path, issue.c_str());
        return std::nullopt;
    }
    if (table->fields().size() <= ref.lastField) {
        if (FirstReportOf(ref.path))
            std::fprintf(stderr, "[wow] '%s' has %zu fields, field %u is needed\n", ref.path,
                         table->fields().size(), ref.lastField);
        return std::nullopt;
    }
    return table;
}

FieldsBesideId::FieldsBesideId(const db::Table& table)
    : id_(table.info().hasNonInlineIds ? std::numeric_limits<u32>::max() : table.info().idIndex) {}

ChrRacesFields::ChrRacesFields(const db::Table& races) {
    // Classic has two fields more before its two lists of three, which is what
    // tells it apart, and four more between them and the side.
    constexpr u32 kSecondList = 24;
    if (races.fields().size() <= kSecondList || races.fields()[kSecondList].arrayCount == 3) {
        return;
    }
    for (u32* field : {&order, &bit}) {
        *field += 2;
    }
    for (u32* field : {&side, &otherForm, &defaultClass, &models, &textures, &helmet}) {
        *field += 6;
    }
}

} // namespace whiteout::flakes::io::wow
