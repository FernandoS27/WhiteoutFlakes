#pragma once

// The words that say what a spell's effect looks like, and the reading of glued
// words with those of the game's own names.

#include "io/smart/wow/word_cutter.h"

#include <algorithm>
#include <bit>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io::wow::smart {

/// What an effect is made of. In this order the first of several is it; from
/// `Wind` on, the one with the most words.
enum class Element : u32 {
    None,
    Fel,
    Sha,
    Void,
    Blood,
    Poison,
    Lightning,
    Frost,
    Fire,
    Holy,
    Arcane,
    Nature,
    Water,
    Shadow,
    Death,
    Wind,
    Earth,
    ChiAndJade,
    Machine,
    Strikes,
    Smoke,
    Food,
    Parties,
    Count,
};
/// @brief Its folder, `Fire`.
std::string_view ElementName(Element element);
/// @brief Of a spell's schools, as the client masks them.
Element ElementOfSchools(u32 schools);
/// @brief What small @p words speak of.
Element ElementOfWords(std::span<const std::string> words);

/// Words that share a value, parted by spaces.
struct WordRow {
    u32 value;
    std::string_view words;
};
/// The value of each word of the rows. A word in two of them has the first.
class WordTable {
public:
    explicit WordTable(std::span<const WordRow> rows);
    /// @brief Null for a word it has not.
    const u32* Find(std::string_view word) const {
        const auto it = values_.find(word);
        return it == values_.end() ? nullptr : &it->second;
    }

private:
    std::unordered_map<std::string_view, u32> values_;
};

/// The numbers of texts that its owner keeps. For the hundreds of thousands of names,
/// where a map with a node for each takes twice the time.
class TextIndex {
public:
    /// @brief Room for @p texts, before the first is added.
    void Reserve(usize texts) {
        slots_.assign(std::bit_ceil(texts * 2 + 16), Slot());
    }
    /// @brief The number of @p text, or 0. @p textOf gives the text of a number.
    template <typename TextOf>
    u32 Find(std::string_view text, TextOf&& textOf) const {
        return slots_.empty() ? 0 : slots_[SlotOf(text, HashOf(text), textOf)].number;
    }
    /// @brief The same, but a text it has not is given @p number.
    template <typename TextOf>
    u32 FindOrAdd(std::string_view text, u32 number, TextOf&& textOf) {
        if ((count_ + 1) * 2 > slots_.size())
            Grow();
        const u32 hash = HashOf(text);
        Slot& slot = slots_[SlotOf(text, hash, textOf)];
        if (slot.number == 0) {
            slot = {hash, number};
            ++count_;
        }
        return slot.number;
    }

private:
    struct Slot {
        u32 hash = 0, number = 0;
    };
    static u32 HashOf(std::string_view text) {
        const u64 hash = std::hash<std::string_view>()(text);
        return static_cast<u32>(hash ^ hash >> 32);
    }
    template <typename TextOf>
    usize SlotOf(std::string_view text, u32 hash, TextOf&& textOf) const {
        usize at = hash & (slots_.size() - 1);
        while (slots_[at].number != 0 && (slots_[at].hash != hash || textOf(slots_[at].number) != text))
            at = (at + 1) & (slots_.size() - 1);
        return at;
    }
    void Grow() {
        std::vector<Slot> old(std::max<usize>(slots_.size() * 2, 1024));
        old.swap(slots_);
        for (const Slot& slot : old)
            if (slot.number != 0) {
                usize at = slot.hash & (slots_.size() - 1);
                while (slots_[at].number != 0)
                    at = (at + 1) & (slots_.size() - 1);
                slots_[at] = slot;
            }
    }

    std::vector<Slot> slots_;
    usize count_ = 0;
};

/// Every word of the game's names and how many names have it.
class Vocabulary {
public:
    Vocabulary();
    Vocabulary(const Vocabulary&) = delete;
    Vocabulary& operator=(const Vocabulary&) = delete;

    void Learn(std::string_view name);
    /// @brief To be called when all are learnt.
    void Close();
    /// @brief 0 for what is no word, or in one name alone.
    u32 CountOf(std::string_view word) const;
    /// @brief `radiantspearthrow` as `radiant`, `spear`, `throw`. What it does not
    ///        know stays in one piece.
    std::vector<std::string> Cut(std::string_view run) const;

private:
    struct Word {
        std::string text;
        u32 count = 0;
        double cost = 0.0; ///< Of cutting by it; what is common costs less.
    };
    Word& At(std::string_view word);
    const Word& Find(std::string_view word) const {
        return words_[index_.Find(word, [&](u32 number) { return std::string_view(words_[number].text); })];
    }
    double CostOf(std::string_view word) const;

    std::vector<Word> words_{Word()}; ///< The first is for what is no word.
    TextIndex index_;
    WordCutter cutter_;
};

/// @brief `radiant spear of the sun` as `Radiant Spear of the Sun`.
std::string Titled(std::span<const std::string> words);
/// @brief A file name's parts as they are, `6or_title_garrison` as `6or Title Garrison`.
std::string TitledStem(std::string_view stem);
/// @brief The pieces of @p text between the characters of @p marks, without the empty ones.
std::vector<std::string_view> PartsOf(std::string_view text, std::string_view marks);

} // namespace whiteout::flakes::io::wow::smart
