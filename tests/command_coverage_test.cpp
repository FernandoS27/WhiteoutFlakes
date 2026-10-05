// ============================================================================
// Every edit verb reachable (MCP_NEXT_PLAN.md 5.10): each free function in
// tools/basic_viewer/edit/*.h that returns an *Edit is named by a command
// (edit/commands/*.cpp) or the MCP layer (mcp/*.cpp), or is listed in
// tests/data/mcp/verb_exemptions.txt with a reason. A new verb with neither
// fails here, and so does an exemption that has gone stale.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include <cctype>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace {

std::string Read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

/// Name -> "file:line" of each free function returning an *Edit.
std::map<std::string, std::string> Verbs(const fs::path& edit) {
    static const std::regex kDecl(R"(^(?:inline\s+)?[A-Za-z_][A-Za-z0-9_:]*Edit\s+([A-Za-z_][A-Za-z0-9_]*)\()");
    std::map<std::string, std::string> verbs;
    for (const fs::directory_entry& entry : fs::directory_iterator(edit)) {
        if (entry.path().extension() != ".h")
            continue;
        std::istringstream lines(Read(entry.path()));
        std::string line;
        for (int n = 1; std::getline(lines, line); ++n) {
            std::smatch match;
            if (std::regex_search(line, match, kDecl))
                verbs.emplace(match[1].str(), entry.path().filename().string() + ":" + std::to_string(n));
        }
    }
    return verbs;
}

std::string Callers(const fs::path& tools) {
    std::string text;
    for (const fs::path& folder : {tools / "edit" / "commands", tools / "mcp"})
        for (const fs::directory_entry& entry : fs::directory_iterator(folder))
            if (entry.path().extension() == ".cpp")
                text += Read(entry.path());
    return text;
}

bool Word(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

/// Whether @p text names @p name as a whole word.
bool Names(const std::string& text, const std::string& name) {
    for (std::size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1))
        if ((at == 0 || !Word(text[at - 1])) && (at + name.size() >= text.size() || !Word(text[at + name.size()])))
            return true;
    return false;
}

} // namespace

TEST_CASE("Every edit verb is a command's, or exempt with a reason", "[mcp][coverage]") {
    const fs::path tools = fs::path(WDX_SOURCE_DIR) / "tools" / "basic_viewer";
    const std::map<std::string, std::string> verbs = Verbs(tools / "edit");
    REQUIRE(verbs.size() > 150);
    const std::string callers = Callers(tools);

    std::map<std::string, std::string> exempt;
    std::istringstream lines(Read(fs::path(WDX_SOURCE_DIR) / "tests" / "data" / "mcp" / "verb_exemptions.txt"));
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        const std::size_t colon = line.find(':');
        INFO(line);
        REQUIRE(colon != std::string::npos);
        const std::string name = line.substr(0, colon);
        const std::string reason = line.substr(colon + 1);
        CHECK(reason.find_first_not_of(' ') != std::string::npos);
        exempt.emplace(name, reason);
        // Stale: gone, or a command names it now.
        CHECK(verbs.count(name) == 1);
        CHECK_FALSE(Names(callers, name));
    }

    std::size_t named = 0;
    for (const auto& [name, where] : verbs) {
        if (Names(callers, name)) {
            ++named;
            continue;
        }
        INFO(name << " (" << where << ") is named by no command: register one in edit/commands/, or list it in "
                     "tests/data/mcp/verb_exemptions.txt with why");
        CHECK(exempt.count(name) == 1);
    }
    CHECK(named + exempt.size() == verbs.size());
}
