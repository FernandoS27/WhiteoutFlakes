#pragma once

// ============================================================================
// One form over several records (EDIT_MODE_REFINEMENT_PLAN.md §11.2, 8.3): the
// fields of a WEM value by where they are and by what they are called, from
// the value's own `reflect()`. A form draws one record and asks here which of
// its fields the others do not share; what it then changes is given to them.
//
// A change is taken as a difference, so a form's own widgets need not know of
// it: a number, a name, one flag of a word, an entry put into a list or taken
// out of it. `node_spread.h` is the nodes' use of it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// How a field that is no plain run of bytes is compared and copied. A list,
/// or an optional as a list of at most one, is also counted, and has entries
/// put in and taken out.
struct FieldOps {
    bool (*same)(const void* a, const void* b) = nullptr;
    void (*copy)(void* to, const void* from) = nullptr;
    usize (*count)(const void* list) = nullptr;
    bool (*sameEntry)(const void* a, usize i, const void* b, usize k) = nullptr;
    void (*insert)(void* to, usize at, const void* from, usize first, usize n) = nullptr;
    void (*erase)(void* list, usize first, usize n) = nullptr;
};

/// One field of a value.
struct ValueField {
    u64 path = 0;
    u8* at = nullptr;
    u32 size = 0;
    /// The bytes that change on their own: one number of a vector, else all.
    u32 part = 0;
    /// The list it is an entry of, an index of the same table; ~0u for none.
    u32 in = ~0u;
    /// A flag word, whose bits change one by one.
    bool word = false;
    /// Null for plain bytes.
    const FieldOps* ops = nullptr;

    bool List() const {
        return ops && ops->count;
    }
};
using ValueFields = std::vector<ValueField>;

namespace field_ops {

template <class T>
inline constexpr FieldOps kWhole{
    [](const void* a, const void* b) { return *static_cast<const T*>(a) == *static_cast<const T*>(b); },
    [](void* to, const void* from) { *static_cast<T*>(to) = *static_cast<const T*>(from); }};

template <class T>
inline constexpr FieldOps kList{
    [](const void* a, const void* b) {
        return static_cast<const std::vector<T>*>(a)->size() == static_cast<const std::vector<T>*>(b)->size();
    },
    [](void* to, const void* from) { *static_cast<std::vector<T>*>(to) = *static_cast<const std::vector<T>*>(from); },
    [](const void* list) { return static_cast<const std::vector<T>*>(list)->size(); },
    [](const void* a, usize i, const void* b, usize k) {
        return wem::SameReflected((*static_cast<const std::vector<T>*>(a))[i],
                                  (*static_cast<const std::vector<T>*>(b))[k]);
    },
    [](void* to, usize at, const void* from, usize first, usize n) {
        std::vector<T>& list = *static_cast<std::vector<T>*>(to);
        const std::vector<T>& source = *static_cast<const std::vector<T>*>(from);
        const auto begin = source.begin() + static_cast<std::ptrdiff_t>(first);
        list.insert(list.begin() + static_cast<std::ptrdiff_t>(at), begin, begin + static_cast<std::ptrdiff_t>(n));
    },
    [](void* list, usize first, usize n) {
        std::vector<T>& entries = *static_cast<std::vector<T>*>(list);
        const auto begin = entries.begin() + static_cast<std::ptrdiff_t>(first);
        entries.erase(begin, begin + static_cast<std::ptrdiff_t>(n));
    }};

template <class T>
inline constexpr FieldOps kOptional{
    [](const void* a, const void* b) {
        return static_cast<const std::optional<T>*>(a)->has_value() ==
               static_cast<const std::optional<T>*>(b)->has_value();
    },
    [](void* to, const void* from) {
        *static_cast<std::optional<T>*>(to) = *static_cast<const std::optional<T>*>(from);
    },
    [](const void* held) { return static_cast<usize>(static_cast<const std::optional<T>*>(held)->has_value()); },
    [](const void* a, usize, const void* b, usize) {
        return wem::SameReflected(**static_cast<const std::optional<T>*>(a), **static_cast<const std::optional<T>*>(b));
    },
    [](void* to, usize, const void* from, usize, usize) {
        std::optional<T>& held = *static_cast<std::optional<T>*>(to);
        if (!held)
            held = *static_cast<const std::optional<T>*>(from);
    },
    [](void* held, usize, usize) { static_cast<std::optional<T>*>(held)->reset(); }};

} // namespace field_ops

/// The visitor `reflect()` is given, putting each field in a table.
class FieldTable {
public:
    static constexpr bool kReading = false;

    explicit FieldTable(ValueFields& out) : out_(out) {}

    template <class T>
    void field(const char* name, T& value) {
        const u64 was = Enter(name);
        Visit(value, name);
        path_ = was;
    }
    template <class T>
    void optional(const char* name, std::optional<T>& value) {
        const u64 was = Enter(name);
        const u32 outer = in_;
        in_ = Add(&value, sizeof(value), &field_ops::kOptional<T>);
        if (value)
            Visit(*value, "");
        in_ = outer;
        path_ = was;
    }
    template <class T>
    void inlineList(const char* name, std::vector<T>& value) {
        field(name, value);
    }
    template <class C>
    void count(const char*, const C&) {}
    template <class T>
    void chunk(const char* name, T& value) {
        const u64 was = Enter(name);
        value.reflect(*this);
        path_ = was;
    }
    template <class Alt, class Variant>
    void chunkAlternative(const char* name, Variant& value, u32&) {
        if (!std::holds_alternative<Alt>(value))
            return;
        const u64 was = Enter(name);
        path_ = Mixed(path_, value.index() + 1);
        std::get<Alt>(value).reflect(*this);
        path_ = was;
    }
    FieldTable& since(u32) {
        return *this;
    }
    template <class T, class F>
    void fieldOr(const char* name, T& value, F&&) {
        field(name, value);
    }

private:
    static u64 Mixed(u64 path, u64 with) {
        return (path ^ (with + 0x9E3779B97F4A7C15ull + (path << 6) + (path >> 2))) * 0x100000001B3ull;
    }
    u64 Enter(const char* name) {
        const u64 was = path_;
        u64 hash = 0xCBF29CE484222325ull;
        for (const char* c = name; *c; ++c)
            hash = (hash ^ static_cast<u8>(*c)) * 0x100000001B3ull;
        path_ = Mixed(path_, hash);
        return was;
    }
    u32 Add(void* at, usize size, const FieldOps* ops) {
        ValueField field;
        field.path = path_;
        field.at = static_cast<u8*>(at);
        field.size = field.part = static_cast<u32>(size);
        field.in = in_;
        field.ops = ops;
        out_.push_back(field);
        return static_cast<u32>(out_.size() - 1);
    }
    /// A word of flags or of channels, by what WEM calls one.
    static bool IsWord(std::string_view name) {
        return name.ends_with("lags") || name.ends_with("orces") || name.ends_with("hannels");
    }
    template <class T>
    void Visit(T& value, std::string_view name) {
        constexpr wem::FieldKind kind = wem::ClassifyField<T>();
        if constexpr (kind == wem::FieldKind::String) {
            Add(&value, sizeof(value), &field_ops::kWhole<std::string>);
        } else if constexpr (kind == wem::FieldKind::Vector) {
            using Entry = typename T::value_type;
            const u32 outer = in_;
            in_ = Add(&value, sizeof(value), &field_ops::kList<Entry>);
            // A form edits short lists; a long run of numbers is no form's.
            if (value.size() <= kLongestList)
                for (usize i = 0; i < value.size(); ++i) {
                    const u64 was = path_;
                    path_ = Mixed(path_, i + 1);
                    Visit(value[i], "");
                    path_ = was;
                }
            in_ = outer;
        } else if constexpr (kind == wem::FieldKind::Reflected) {
            value.reflect(*this);
        } else {
            const u32 at = Add(&value, sizeof(value), nullptr);
            if constexpr (std::is_same_v<T, Vector2f> || std::is_same_v<T, Vector3f> || std::is_same_v<T, Vector4f>)
                out_[at].part = sizeof(f32);
            else if constexpr ((std::is_enum_v<T> || std::is_unsigned_v<T>) && sizeof(T) <= 4 &&
                               !std::is_same_v<T, bool>)
                out_[at].word = IsWord(name);
        }
    }

    static constexpr usize kLongestList = 1024;

    ValueFields& out_;
    u64 path_ = 0;
    u32 in_ = ~0u;
};

/// Every field @p value's `reflect()` names.
template <class T>
ValueFields FieldsOf(T& value) {
    ValueFields fields;
    FieldTable table(fields);
    table.field("", value);
    return fields;
}

/// Something of the shown record that was set, though it may hold what it did:
/// typed over a mark, it goes to the others all the same. With @p bits, those
/// bits of a word alone.
struct FieldTouch {
    const void* at = nullptr;
    usize size = 0;
    u32 bits = 0;
};

/// Whether @p other holds another value anywhere in the @p size bytes at @p at
/// of the record @p shown lists. A field @p other has none of -- an entry past
/// the end of its list -- counts for nothing.
bool FieldDiffers(const ValueFields& shown, const ValueFields& other, const void* at, usize size);
/// The bits of the word at @p at that @p other does not share.
u32 BitsThatDiffer(const ValueFields& shown, const ValueFields& other, const void* at, usize size);
/// The field of @p other that is the one at @p at in @p shown, or null.
const void* SameFieldOf(const ValueFields& shown, const ValueFields& other, const void* at);

/// The lists @p now has another count of than @p was: what went in goes into
/// @p to's at the same place, and what came out comes out, one that changed
/// otherwise is copied whole. True when @p to changed, and its table with it.
bool SpreadLists(const ValueFields& was, const ValueFields& now, const ValueFields& to);
/// Every other field that is not what it was, or was @p touched, given to
/// @p to: a vector's numbers and a word's bits one by one.
bool SpreadValues(const ValueFields& was, const ValueFields& now, const ValueFields& to,
                  std::span<const FieldTouch> touched);

/// Both, over a record @p list tables afresh each time it is asked.
template <class List>
bool SpreadChange(const ValueFields& was, const ValueFields& now, List&& list, std::span<const FieldTouch> touched) {
    const bool lists = SpreadLists(was, now, list());
    return SpreadValues(was, now, list(), touched) || lists;
}

} // namespace whiteout::flakes::edit
