#include "edit/field_spread.h"

namespace whiteout::flakes::edit {

namespace {

/// @p path in @p fields, first where it stands in a table of the same shape.
const ValueField* Find(const ValueFields& fields, u64 path, usize guess) {
    if (guess < fields.size() && fields[guess].path == path)
        return &fields[guess];
    for (const ValueField& field : fields)
        if (field.path == path)
            return &field;
    return nullptr;
}

bool Overlap(const ValueField& field, const void* at, usize size) {
    const u8* begin = static_cast<const u8*>(at);
    // A list is asked about as one, never as part of what holds it.
    if (field.List())
        return field.at == begin && field.size == size;
    return field.at < begin + size && begin < field.at + field.size;
}

/// Whether @p a and @p b differ in the bytes of @p a that are in [at, at+size).
bool Differs(const ValueField& a, const ValueField& b, const void* at, usize size) {
    if (a.ops)
        return !a.ops->same(a.at, b.at);
    const u8* begin = static_cast<const u8*>(at);
    const usize from = begin > a.at ? static_cast<usize>(begin - a.at) : 0;
    const usize to = std::min<usize>(a.size, static_cast<usize>(begin + size - a.at));
    return std::memcmp(a.at + from, b.at + from, to - from) != 0;
}

u32 Word(const void* at, usize size) {
    u32 word = 0;
    std::memcpy(&word, at, std::min(size, sizeof(word)));
    return word;
}

/// Whether what @p field is an entry of, however deep, is one of @p lists.
bool Inside(const ValueFields& fields, u32 field, const std::vector<u32>& lists) {
    for (u32 in = fields[field].in; in != ~0u; in = fields[in].in)
        if (std::binary_search(lists.begin(), lists.end(), in))
            return true;
    return false;
}

/// @p now's lists of another count than in @p was, ascending, those in one of
/// them left out: they went or came with it.
std::vector<u32> Recounted(const ValueFields& was, const ValueFields& now) {
    std::vector<u32> lists;
    for (u32 i = 0; i < now.size(); ++i) {
        if (!now[i].List() || Inside(now, i, lists))
            continue;
        const ValueField* before = Find(was, now[i].path, i);
        if (before && !now[i].ops->same(now[i].at, before->at))
            lists.push_back(i);
    }
    return lists;
}

} // namespace

bool FieldDiffers(const ValueFields& shown, const ValueFields& other, const void* at, usize size) {
    for (usize i = 0; i < shown.size(); ++i)
        if (Overlap(shown[i], at, size))
            if (const ValueField* theirs = Find(other, shown[i].path, i); theirs && Differs(shown[i], *theirs, at, size))
                return true;
    return false;
}

u32 BitsThatDiffer(const ValueFields& shown, const ValueFields& other, const void* at, usize size) {
    const void* theirs = SameFieldOf(shown, other, at);
    return theirs ? Word(at, size) ^ Word(theirs, size) : 0u;
}

const void* SameFieldOf(const ValueFields& shown, const ValueFields& other, const void* at) {
    for (usize i = 0; i < shown.size(); ++i)
        if (shown[i].at == at && !shown[i].List())
            if (const ValueField* theirs = Find(other, shown[i].path, i))
                return theirs->at;
    return nullptr;
}

bool SpreadLists(const ValueFields& was, const ValueFields& now, const ValueFields& to) {
    bool changed = false;
    for (const u32 i : Recounted(was, now)) {
        const ValueField& list = now[i];
        const ValueField* before = Find(was, list.path, i);
        const ValueField* theirs = Find(to, list.path, i);
        if (!before || !theirs)
            continue;
        const FieldOps& ops = *list.ops;
        const usize n = ops.count(before->at), m = ops.count(list.at), held = ops.count(theirs->at);
        const usize least = std::min(n, m);
        usize head = 0, tail = 0;
        while (head < least && ops.sameEntry(before->at, head, list.at, head))
            ++head;
        while (tail < least - head && ops.sameEntry(before->at, n - 1 - tail, list.at, m - 1 - tail))
            ++tail;
        if (head + tail < least) {
            ops.copy(theirs->at, list.at);
            changed = true;
        } else if (m > n) {
            // One put last goes last there too, however many it has.
            ops.insert(theirs->at, head == n ? held : std::min(head, held), list.at, head, m - n);
            changed = true;
        } else if (head < held) {
            ops.erase(theirs->at, head, std::min(n - m, held - head));
            changed = true;
        }
    }
    return changed;
}

bool SpreadValues(const ValueFields& was, const ValueFields& now, const ValueFields& to,
                  std::span<const FieldTouch> touched) {
    const std::vector<u32> recounted = Recounted(was, now);
    bool changed = false;
    for (u32 i = 0; i < now.size(); ++i) {
        const ValueField& field = now[i];
        if (field.List() || Inside(now, i, recounted))
            continue;
        const ValueField* before = Find(was, field.path, i);
        const ValueField* theirs = Find(to, field.path, i);
        if (!before || !theirs)
            continue;
        const auto set = [&](usize from, usize size) {
            for (const FieldTouch& touch : touched) {
                const u8* at = static_cast<const u8*>(touch.at);
                if (touch.bits == 0 && field.at + from < at + touch.size && at < field.at + from + size)
                    return true;
            }
            return false;
        };
        if (field.ops) {
            if ((!field.ops->same(before->at, field.at) || set(0, field.size)) &&
                !field.ops->same(theirs->at, field.at)) {
                field.ops->copy(theirs->at, field.at);
                changed = true;
            }
            continue;
        }
        if (field.word && !set(0, field.size)) {
            const u32 word = Word(field.at, field.size);
            u32 bits = word ^ Word(before->at, field.size);
            for (const FieldTouch& touch : touched)
                if (touch.at == field.at)
                    bits |= touch.bits;
            const u32 held = Word(theirs->at, field.size);
            const u32 next = (held & ~bits) | (word & bits);
            if (next != held) {
                std::memcpy(theirs->at, &next, field.size);
                changed = true;
            }
            continue;
        }
        for (u32 at = 0; at < field.size; at += field.part)
            if ((std::memcmp(before->at + at, field.at + at, field.part) != 0 || set(at, field.part)) &&
                std::memcmp(theirs->at + at, field.at + at, field.part) != 0) {
                std::memcpy(theirs->at + at, field.at + at, field.part);
                changed = true;
            }
    }
    return changed;
}

} // namespace whiteout::flakes::edit
