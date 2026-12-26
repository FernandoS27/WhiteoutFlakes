#include "io/storage_sieve.h"

#include <algorithm>
#include <bit>
#include <cstring>

#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#define WDX_SIEVE_SSE2 1
#endif

namespace whiteout::flakes::io {

namespace {

using Bits = std::vector<u64>;

void Set(Bits& bits, usize i) {
    bits[i >> 6] |= 1ull << (i & 63);
}
bool Get(const Bits& bits, usize i) {
    return (bits[i >> 6] >> (i & 63) & 1) != 0;
}

bool IsLetter(char c) {
    return c >= 'a' && c <= 'z';
}

bool SameLower(const char* text, std::string_view lower) {
    for (usize i = 0; i < lower.size(); ++i)
        if (LowerAscii(text[i]) != lower[i])
            return false;
    return true;
}

// Calls @p hit with every place in @p text where @p lower is, in any case, in
// order. A block of names is searched whole: only a hit costs a look at whose
// name it is in.
template <typename F>
void FindAll(std::string_view text, std::string_view lower, F&& hit) {
    if (lower.empty() || lower.size() > text.size())
        return;
    const usize last = text.size() - lower.size();
    usize i = 0;
#if WDX_SIEVE_SSE2
    // Where the first and the last letter both are, and only there, the rest.
    const char a = lower.front(), b = lower.back();
    const __m128i foldA = _mm_set1_epi8(IsLetter(a) ? 0x20 : 0), foldB = _mm_set1_epi8(IsLetter(b) ? 0x20 : 0);
    const __m128i wantA = _mm_set1_epi8(a), wantB = _mm_set1_epi8(b);
    const char* p = text.data();
    for (; i + 16 + lower.size() <= text.size(); i += 16) {
        const __m128i x = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i));
        const __m128i y = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i + lower.size() - 1));
        u32 mask = static_cast<u32>(_mm_movemask_epi8(_mm_and_si128(
            _mm_cmpeq_epi8(_mm_or_si128(x, foldA), wantA), _mm_cmpeq_epi8(_mm_or_si128(y, foldB), wantB))));
        for (; mask != 0; mask &= mask - 1) {
            const usize at = i + static_cast<usize>(std::countr_zero(mask));
            if (SameLower(p + at, lower))
                hit(at);
        }
    }
#endif
    for (; i <= last; ++i)
        if (LowerAscii(text[i]) == lower.front() && SameLower(text.data() + i, lower))
            hit(i);
}

/// `*.mdx`: ends in the rest of the term. The common glob, and a search like any
/// other.
std::string_view EndingOf(const NameFilter::Term& term) {
    if (!term.glob || term.text.size() < 2 || term.text.front() != '*' ||
        term.text.find_first_of("*?\\", 1) != std::string::npos)
        return {};
    return std::string_view(term.text).substr(1);
}

/// The files with a name, shown or stored, that @p text is in, or that end so.
Bits FilesNamed(const StorageList& list, std::string_view text, bool ending) {
    Bits out((list.files.size() + 63) / 64, 0);
    if (list.files.empty())
        return out;
    // The names of file i are from files[i].name to files[i + 1].name, and the
    // archive folders come after them all.
    const usize names = list.archiveFolders.empty()
                            ? list.text.size()
                            : *std::min_element(list.archiveFolders.begin(), list.archiveFolders.end());
    auto at = list.files.begin();
    FindAll({list.text.data(), names}, text, [&](usize offset) {
        if (ending && list.text[offset + text.size()] != '\0')
            return;
        at = std::upper_bound(at, list.files.end(), offset,
                              [](usize o, const StorageFile& f) { return o < f.name; }) -
             1;
        Set(out, static_cast<usize>(at - list.files.begin()));
    });
    return out;
}

/// The strings of a view's text, by where they start, that @p text is in.
Bits StringsWith(const std::vector<char>& strings, std::string_view text, bool ending) {
    Bits out((strings.size() + 63) / 64, 0);
    usize next = 0; // The end of the last one that has it: the words of an item are long.
    FindAll({strings.data(), strings.size()}, text, [&](usize offset) {
        if (offset < next || (ending && strings[offset + text.size()] != '\0'))
            return;
        next = offset + std::strlen(strings.data() + offset);
        while (offset > 0 && strings[offset - 1] != '\0')
            --offset;
        Set(out, offset);
    });
    return out;
}

void PutLower(std::string& out, std::string_view s) {
    for (const char c : s)
        out.push_back(LowerAscii(c));
}

/// The items @p term hits, added to @p out.
void HitItems(const StorageList& list, const StorageView& view, const NameFilter::Term& given, Bits& out) {
    NameFilter::Term term = given;
    std::replace(term.text.begin(), term.text.end(), '/', '\\');
    const std::string_view ending = EndingOf(term);
    const bool names = !ending.empty() || (!term.glob && term.text.find('\\') == std::string::npos);
    const usize folderCount = view.folders.size();
    if (names) {
        const std::string_view text = ending.empty() ? std::string_view(term.text) : ending;
        const Bits files = FilesNamed(list, text, !ending.empty());
        const Bits strings = StringsWith(view.text, text, !ending.empty());
        std::vector<u8> inFolder(folderCount, 0);
        for (usize f = 0; f < folderCount; ++f) {
            const StorageFolder& folder = view.folders[f];
            // A folder's own name is part of the path of all that is in it.
            if (f != 0 && ending.empty())
                inFolder[f] = inFolder[folder.parent] || Get(strings, folder.name);
            for (u32 i = folder.firstItem; i < folder.firstItem + folder.itemCount; ++i) {
                bool hit = inFolder[f] || Get(files, view.FileOf(i)) ||
                           (!view.itemTitle.empty() && Get(strings, view.itemTitle[i]));
                if (!hit && ending.empty())
                    for (const std::vector<u32>* more : {&view.itemNote, &view.itemHeading, &view.itemWords})
                        hit = hit || (!more->empty() && Get(strings, (*more)[i]));
                if (!hit && !view.variantStart.empty())
                    for (u32 v = view.variantStart[i]; v < view.variantStart[i + 1] && !hit; ++v)
                        hit = Get(files, view.variants[v].file) || Get(strings, view.variants[v].title);
                if (hit)
                    Set(out, i);
            }
        }
        return;
    }
    // A pattern over the whole path has to be shown each one.
    std::string path;
    for (usize f = 0; f < folderCount; ++f) {
        const StorageFolder& folder = view.folders[f];
        if (folder.itemCount == 0)
            continue;
        path.clear();
        PutLower(path, view.PathOf(static_cast<u32>(f)));
        if (!path.empty())
            path.push_back('\\');
        const usize base = path.size();
        const auto hits = [&](std::string_view name) {
            path.resize(base);
            PutLower(path, name);
            return NameFilter::Hits(term, path);
        };
        for (u32 i = folder.firstItem; i < folder.firstItem + folder.itemCount; ++i) {
            const u32 file = view.FileOf(i);
            bool hit = hits(list.Name(file)) || (!view.Title(i).empty() && hits(view.Title(i))) ||
                       (list.files[file].name != list.files[file].archiveName && hits(list.ArchiveName(file)));
            if (!hit && !view.variantStart.empty())
                for (u32 v = view.variantStart[i]; v < view.variantStart[i + 1] && !hit; ++v)
                    hit = hits(list.Name(view.variants[v].file)) ||
                          (view.variants[v].title != 0 && hits(view.Text(view.variants[v].title)));
            if (hit)
                Set(out, i);
        }
    }
}

/// The items with a file that is not as it was in the last build.
Bits ChangedItems(const StorageList& list, const StorageView& view, usize items) {
    Bits out((items + 63) / 64, 0);
    const auto changed = [&](u32 file) { return list.files[file].Change() != StorageChange::None; };
    for (usize i = 0; i < items; ++i) {
        bool any = changed(view.FileOf(static_cast<u32>(i)));
        if (!any && !view.variantStart.empty())
            for (u32 v = view.variantStart[i]; v < view.variantStart[i + 1] && !any; ++v)
                any = changed(view.variants[v].file);
        if (any)
            Set(out, i);
    }
    return out;
}

} // namespace

void StorageSieve::Run(const StorageList& list, const StorageView& view, const Ask& ask) {
    types_ = ask.types;
    placeholders_ = ask.placeholders;
    shown_.clear();
    below_.clear();
    matches_ = folders_ = 0;
    const usize items = view.ItemCount(list), folderCount = view.folders.size();
    const bool named = ask.filter && !ask.filter->Empty();
    const bool filtered = named || ask.changed;
    if ((!filtered && !ask.counts) || folderCount == 0)
        return;

    if (named) {
        Bits excluded;
        shown_.assign((items + 63) / 64, 0);
        for (const NameFilter::Term& term : ask.filter->Terms()) {
            if (term.exclude && excluded.empty())
                excluded.assign(shown_.size(), 0);
            HitItems(list, view, term, term.exclude ? excluded : shown_);
        }
        if (!ask.filter->HasInclude())
            std::fill(shown_.begin(), shown_.end(), ~0ull);
        for (usize i = 0; i < excluded.size(); ++i)
            shown_[i] &= ~excluded[i];
    }
    if (ask.changed) {
        Bits changed = ChangedItems(list, view, items);
        for (usize i = 0; i < shown_.size(); ++i)
            changed[i] &= shown_[i];
        shown_ = std::move(changed);
    }

    below_.assign(folderCount, 0);
    for (usize f = folderCount; f-- > 0;) {
        const StorageFolder& folder = view.folders[f];
        u32& count = below_[f];
        if (Any(folder.types & types_))
            for (u32 i = folder.firstItem; i < folder.firstItem + folder.itemCount; ++i)
                count += ShowsItem(list, view, i) ? 1 : 0;
        if ((folder.flags & StorageFolder::kPlaceholders) != 0 && !placeholders_)
            count = 0;
        if (f != 0) {
            below_[folder.parent] += count;
            folders_ += filtered && count != 0 ? 1 : 0;
        }
    }
    matches_ = filtered ? below_[0] : 0;
}

} // namespace whiteout::flakes::io
