#include "io/smart/name_folders.h"

#include "io/name_filter.h" // LowerAscii
#include "io/storage_list.h" // CompareNames

#include <algorithm>

namespace whiteout::flakes::io {

namespace {

/// Fewer names than this do not make a folder.
constexpr usize kFewNames = 8;

struct Row {
    std::string_view name;
    u32 row = 0;
    u32 word = 0, end = 0; ///< The words not yet used, into Words.
};
using Words = std::vector<std::string_view>;

void PutWords(std::string_view name, Words& out) {
    usize from = 0;
    for (usize i = 0; i <= name.size(); ++i) {
        const char c = i < name.size() ? name[i] : '_';
        const bool gap = c == '_' || c == '-' || c == ' ' || c == '.';
        const bool capital = !gap && i > from && c >= 'A' && c <= 'Z' && name[i - 1] >= 'a' && name[i - 1] <= 'z';
        if (!gap && !capital)
            continue;
        if (i > from)
            out.push_back(name.substr(from, i - from));
        from = gap ? i + 1 : i;
    }
}

usize CodePointSize(std::string_view s) {
    usize n = s.empty() ? 0 : 1;
    while (n < s.size() && (static_cast<u8>(s[n]) & 0xC0) == 0x80)
        ++n;
    return n;
}

/// The first @p count letters of @p s.
std::string_view Letters(std::string_view s, usize count) {
    usize n = 0;
    for (; count > 0 && n < s.size(); --count)
        n += CodePointSize(s.substr(n));
    return s.substr(0, n);
}

std::string Capital(std::string_view s) {
    std::string out(s);
    if (!out.empty() && out[0] >= 'a' && out[0] <= 'z')
        out[0] = static_cast<char>(out[0] - ('a' - 'A'));
    return out;
}

class Cutter {
public:
    explicit Cutter(const Words& words) : words_(words) {}

    void Cut(std::span<Row> rows, NameGroup& out) const {
        if (rows.size() <= kCutFolder) {
            Take(rows, out);
            return;
        }
        // `bear` among `bear_brown` and `bear_cub` is what their folder is called:
        // it stays there itself.
        const auto rest = std::stable_partition(rows.begin(), rows.end(), [&](const Row& r) { return Word(r).empty(); });
        if (const usize done = static_cast<usize>(rest - rows.begin()); done > 0 && done <= kCutFolder) {
            Take(rows.first(done), out);
            Cut(rows.subspan(done), out);
            return;
        }
        std::vector<std::span<Row>> runs;
        for (;;) {
            std::stable_sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
                return CompareNames(Word(a), Word(b)) < 0;
            });
            runs.clear();
            for (usize i = 0; i < rows.size();) {
                usize j = i + 1;
                while (j < rows.size() && CompareNames(Word(rows[j]), Word(rows[i])) == 0)
                    ++j;
                runs.push_back(rows.subspan(i, j - i));
                i = j;
            }
            const auto most = *std::max_element(runs.begin(), runs.end(), [](const auto& a, const auto& b) {
                return a.size() < b.size();
            });
            if (most.size() * 10 < rows.size() * 8)
                break;
            // `helm_` on nearly all of them tells none apart.
            if (Word(most.front()).empty()) {
                Take(rows, out);
                return;
            }
            for (Row& row : most)
                ++row.word;
        }
        const auto makes = [&](std::span<Row> run) { return run.size() >= kFewNames && !Word(run.front()).empty(); };
        if (std::none_of(runs.begin(), runs.end(), makes)) {
            ByLetter(rows, out);
            return;
        }
        std::vector<Row> few;
        for (const std::span<Row> run : runs) {
            if (!makes(run)) {
                few.insert(few.end(), run.begin(), run.end());
                continue;
            }
            NameGroup& group = out.groups.emplace_back();
            group.name = std::string(Word(run.front()));
            for (Row& row : run)
                ++row.word;
            Cut(run, group);
        }
        if (few.empty())
            return;
        NameGroup& other = out.groups.emplace_back();
        if (few.size() > kCutFolder)
            ByLetter(few, other);
        else
            Take(few, other);
    }

private:
    std::string_view Word(const Row& row) const {
        return row.word < row.end ? words_[row.word] : std::string_view();
    }
    /// The name from its first word not yet used.
    std::string_view Rest(const Row& row) const {
        if (row.word >= row.end)
            return row.name;
        return row.name.substr(static_cast<usize>(words_[row.word].data() - row.name.data()));
    }
    static void Take(std::span<const Row> rows, NameGroup& out) {
        out.rows.reserve(out.rows.size() + rows.size());
        for (const Row& row : rows)
            out.rows.push_back(row.row);
    }

    void ByLetter(std::span<Row> rows, NameGroup& out) const {
        std::stable_sort(rows.begin(), rows.end(),
                         [&](const Row& a, const Row& b) { return CompareNames(Rest(a), Rest(b)) < 0; });
        std::vector<NameGroup> groups;
        CutLetters(rows, groups);
        if (groups.size() > 1)
            for (NameGroup& group : groups)
                out.groups.push_back(std::move(group));
        else
            Take(rows, out);
    }

    /// How many letters all of @p rows, which are sorted, begin with alike.
    usize SharedLetters(std::span<const Row> rows) const {
        const std::string_view a = Rest(rows.front()), b = Rest(rows.back());
        usize letters = 0;
        while (Letters(a, letters).size() < a.size() && Letters(b, letters).size() < b.size() &&
               CompareNames(Letters(a, letters + 1), Letters(b, letters + 1)) == 0)
            ++letters;
        return letters;
    }

    /// Runs of sorted names, each from one first letter to another.
    void CutLetters(std::span<Row> rows, std::vector<NameGroup>& out) const {
        const usize letters = SharedLetters(rows) + 1;
        const auto same = [&](const Row& a, const Row& b) {
            return CompareNames(Letters(Rest(a), letters), Letters(Rest(b), letters)) == 0;
        };
        usize from = 0;
        const auto close = [&](usize to) {
            if (to == from)
                return;
            const std::string first = Capital(Letters(Rest(rows[from]), letters)),
                              last = Capital(Letters(Rest(rows[to - 1]), letters));
            NameGroup& group = out.emplace_back();
            group.name = CompareNames(first, last) == 0 ? first : first + " - " + last;
            Take(rows.subspan(from, to - from), group);
            from = to;
        };
        for (usize i = 0; i < rows.size();) {
            usize j = i + 1;
            while (j < rows.size() && same(rows[i], rows[j]))
                ++j;
            // All of one name cannot be told apart at all.
            if (const auto run = rows.subspan(i, j - i);
                run.size() > kCutFolder * 2 && run.size() < rows.size()) {
                close(i);
                CutLetters(run, out);
                from = j;
            } else if (i - from >= kCutFolder / 2) {
                close(i);
            }
            i = j;
        }
        close(rows.size());
    }

    const Words& words_;
};

} // namespace

std::string_view NameStem(std::string_view fileName) {
    const usize dot = fileName.rfind('.');
    return dot == std::string_view::npos || dot == 0 ? fileName : fileName.substr(0, dot);
}

NameGroup GroupByName(std::span<const std::string_view> names) {
    Words words;
    words.reserve(names.size() * 4);
    std::vector<Row> rows;
    rows.reserve(names.size());
    for (const std::string_view name : names) {
        Row row{name, static_cast<u32>(rows.size()), static_cast<u32>(words.size()), 0};
        PutWords(name, words);
        row.end = static_cast<u32>(words.size());
        rows.push_back(row);
    }
    NameGroup out;
    Cutter(words).Cut(rows, out);
    return out;
}

} // namespace whiteout::flakes::io
