#include "platform/update_release.h"

#include <whiteout/models/gltf/json.h>

#include <algorithm>
#include <charconv>
#include <utility>

namespace whiteout::flakes::update {

namespace json = ::whiteout::models::gltf::json;

namespace {

bool IsHex(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    });
}

std::string Lower(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return out;
}

/// One commit when the shorter, at least a short hash long, starts the longer.
bool SameCommit(std::string_view a, std::string_view b) {
    constexpr usize kShortHash = 7;
    if (a.size() < kShortHash || b.size() < kShortHash)
        return false;
    const std::string x = Lower(a);
    const std::string y = Lower(b);
    return x.size() <= y.size() ? y.starts_with(x) : x.starts_with(y);
}

/// A name Windows may read as another file's 8.3 alias: a `~` before a digit.
bool IsShortName(std::string_view part) {
    for (usize i = 0; i + 1 < part.size(); ++i)
        if (part[i] == '~' && part[i + 1] >= '0' && part[i + 1] <= '9')
            return true;
    return false;
}

/// CON, PRN, AUX, NUL, COM0-9, LPT0-9 and the console's two, whatever follows
/// the first dot.
bool IsDeviceName(std::string_view part) {
    std::string stem = Lower(part.substr(0, part.find('.')));
    while (!stem.empty() && stem.back() == ' ')
        stem.pop_back();
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" || stem == "conin$" || stem == "conout$")
        return true;
    return stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '0' &&
           stem[3] <= '9';
}

/// Reads a number off the front of @p text; false when none is there.
bool TakeNumber(std::string_view& text, u32& value) {
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc())
        return false;
    text.remove_prefix(static_cast<usize>(end - text.data()));
    return true;
}

} // namespace

std::optional<std::vector<Release>> ParseReleases(std::string_view text, std::string* error,
                                                  std::string_view package) {
    json::ParseResult parsed = json::Parse(text);
    if (!parsed.ok() || !parsed.value->isArray()) {
        if (error)
            *error = parsed.ok() ? "not a list of releases" : parsed.error;
        return std::nullopt;
    }
    const json::Value& list = *parsed.value;
    std::vector<Release> releases;
    for (usize i = 0; i < list.size(); ++i) {
        const json::Value& item = list.at(i);
        if (!item.isObject() || item.boolOf("draft") || item.stringOf("tag_name").empty())
            continue;
        Release release;
        release.tag = item.stringOf("tag_name");
        release.page = item.stringOf("html_url");
        release.published = item.stringOf("published_at");
        release.prerelease = item.boolOf("prerelease");
        // release.yml names the commit (`--target`); a branch name says nothing.
        if (const std::string& target = item.stringOf("target_commitish"); IsHex(target))
            release.commit = Lower(target);
        const json::Value& assets = item.arrayOf("assets");
        for (usize a = 0; a < assets.size(); ++a) {
            const json::Value& asset = assets.at(a);
            if (!std::string_view(asset.stringOf("name")).ends_with(package))
                continue;
            release.packageName = asset.stringOf("name");
            // GitHub's own address or none: the package is fetched from
            // nowhere else, whatever the list says.
            if (const std::string& url = asset.stringOf("browser_download_url"); url.starts_with(kDownloadHost))
                release.packageUrl = url;
            // Below 2^53, where a JSON number is still a whole one.
            if (const f64 size = asset.numberOf("size"); size > 0.0 && size < 9007199254740992.0)
                release.packageSize = static_cast<u64>(size);
            constexpr std::string_view kSha256 = "sha256:";
            constexpr usize kSha256Hex = 64;
            const std::string_view digest = asset.stringOf("digest");
            if (digest.starts_with(kSha256) && digest.size() == kSha256.size() + kSha256Hex &&
                IsHex(digest.substr(kSha256.size())))
                release.packageSha256 = Lower(digest.substr(kSha256.size()));
            break;
        }
        releases.push_back(std::move(release));
    }
    // GitHub lists by creation; a release drafted early and published late is
    // as new as its publication. The timestamps share one format, so they sort
    // as text.
    std::stable_sort(releases.begin(), releases.end(),
                     [](const Release& a, const Release& b) { return a.published > b.published; });
    return releases;
}

std::optional<Version> ParseVersion(std::string_view text) {
    if (!text.empty() && (text.front() == 'v' || text.front() == 'V'))
        text.remove_prefix(1);
    Version version;
    usize count = 0;
    for (;;) {
        u32 part = 0;
        if (!TakeNumber(text, part) || count == version.parts.size())
            return std::nullopt;
        version.parts[count++] = part;
        if (text.empty() || text.front() != '.')
            break;
        text.remove_prefix(1);
    }
    if (count < 2)
        return std::nullopt;
    if (text.empty())
        return version;
    if (text.front() != '-')
        return std::nullopt;
    text.remove_prefix(1);
    // `-<n>-g<hash>`: n commits past the tag. Any other tail -- the `g<hash>`
    // of a build on the way to the number, a `rc1` -- comes before it.
    u32 commits = 0;
    std::string_view rest = text;
    version.stage = TakeNumber(rest, commits) && rest.starts_with("-g") && IsHex(rest.substr(2)) ? 1 : -1;
    return version;
}

bool IsNewer(const Release& release, std::string_view version, std::string_view commit) {
    // A numbered release cut by hand (release.yml's manual run) is built before
    // its tag exists, so its own build reads as on the way to the number, and
    // would be offered the release it came out of for ever.
    if (SameCommit(release.commit, commit))
        return false;
    if (const std::optional<Version> theirs = ParseVersion(release.tag)) {
        const std::optional<Version> ours = ParseVersion(version);
        if (!ours)
            return false;
        if (theirs->parts != ours->parts)
            return theirs->parts > ours->parts;
        return theirs->stage > ours->stage;
    }
    return !release.commit.empty() && !commit.empty();
}

const Release* PickUpdate(std::span<const Release> releases, bool nightly, std::string_view version,
                          std::string_view commit) {
    // The highest number, not the last published: a fix to an older line
    // comes out after the line that replaced it.
    const Release* numbered = nullptr;
    std::optional<Version> highest;
    const Release* rolling = nullptr;
    for (const Release& release : releases) {
        if (release.prerelease && !nightly)
            continue;
        const std::optional<Version> number = ParseVersion(release.tag);
        if (!number) {
            // Newest first, so the first is the one.
            rolling = rolling ? rolling : &release;
        } else if (!highest || std::pair(number->parts, number->stage) > std::pair(highest->parts, highest->stage)) {
            numbered = &release;
            highest = number;
        }
    }
    // A rolling build counts while it is the later of the two; once a
    // numbered release is out after it, that release is the channel's newest.
    const Release* newest = rolling && (!numbered || rolling->published > numbered->published) ? rolling : numbered;
    return newest && IsNewer(*newest, version, commit) ? newest : nullptr;
}

std::optional<std::string> SafeEntryPath(std::string_view name) {
    if (name.empty() || name.front() == '/' || name.front() == '\\')
        return std::nullopt;
    constexpr std::string_view kRefused = "<>:\"|?*";
    std::string out;
    usize start = 0;
    while (start <= name.size()) {
        usize end = name.find_first_of("/\\", start);
        if (end == std::string_view::npos)
            end = name.size();
        const std::string_view part = name.substr(start, end - start);
        start = end + 1;
        if (part.empty() || part == ".")
            continue;
        if (part == "..")
            return std::nullopt;
        for (const char c : part)
            if (static_cast<unsigned char>(c) < 0x20 || kRefused.find(c) != std::string_view::npos)
                return std::nullopt;
        // Windows drops a trailing dot or space, and would write another name.
        if (part.back() == '.' || part.back() == ' ')
            return std::nullopt;
        // So it would for a short name (`WHITEO~1.EXE`), and a device's name
        // opens the device, with any extension.
        if (IsShortName(part) || IsDeviceName(part))
            return std::nullopt;
        if (!out.empty())
            out += '/';
        out += part;
    }
    if (out.empty())
        return std::nullopt;
    return out;
}

} // namespace whiteout::flakes::update
