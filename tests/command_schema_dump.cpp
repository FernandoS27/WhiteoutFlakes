// Every command's name, area, summary, hints and schema, in registration order:
// a JSON array, one command a line (MAINTAINABILITY_REDESIGN_PLAN.md M6).
// scripts/schema-diff.py holds two dumps against each other.
//
//   command_schema_dump <out.json>

#include "edit/commands/command_registry.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace commands = whiteout::flakes::edit::commands;
namespace json = commands::json;

namespace {

json::Value Row(const commands::CommandSpec& spec) {
    json::Value hints = json::Value::object();
    hints.set("readOnly", json::Value::boolean(spec.hints.readOnly));
    hints.set("destructive", json::Value::boolean(spec.hints.destructive));
    hints.set("idempotent", json::Value::boolean(spec.hints.idempotent));
    hints.set("job", json::Value::boolean(spec.hints.job));
    json::Value modes = json::Value::array();
    for (const std::string_view mode : spec.hints.jobModes)
        modes.push(json::Value::string(std::string(mode)));
    hints.set("jobModes", std::move(modes));

    json::Value row = json::Value::object();
    row.set("name", json::Value::string(spec.name));
    row.set("area", json::Value::string(spec.area));
    row.set("summary", json::Value::string(spec.summary));
    row.set("hints", std::move(hints));
    row.set("schema", spec.schema);
    return row;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: command_schema_dump <out.json>\n");
        return 2;
    }
    const commands::CommandRegistry& registry = commands::Registry();
    for (const std::string& error : registry.Errors())
        std::fprintf(stderr, "%s\n", error.c_str());
    if (!registry.Errors().empty())
        return 1;
    std::ofstream out(std::filesystem::path(argv[1]), std::ios::binary);
    out << "[\n";
    for (std::size_t i = 0; i < registry.All().size(); ++i)
        out << json::Write(Row(registry.All()[i])) << (i + 1 < registry.All().size() ? ",\n" : "\n");
    out << "]\n";
    if (!out) {
        std::fprintf(stderr, "could not write %s\n", argv[1]);
        return 1;
    }
    std::printf("%zu commands\n", registry.All().size());
    return 0;
}
