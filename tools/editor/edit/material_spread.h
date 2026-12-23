#pragma once

// ============================================================================
// Several materials edited through one's form (EDIT_MODE_REFINEMENT_PLAN.md
// §11.2, 8.4): which values of the shown block the others do not share, and
// what the form changes on it done to every one of them.
//
// The form edits a copy of its material's block and writes that whole, so the
// change is the copy against the block (edit/field_spread.h). A layer goes
// with the layer in its place, and in Warcraft III only with one that shades
// alike: a classic layer's bytes for a Reforged field are read by nothing.
// ============================================================================

#include "edit/field_spread.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/materials/native.h>
#include <whiteout/models/wem/profile.h>

#include <functional>
#include <span>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace whiteout::models::wem {
struct Document;
}

namespace whiteout::flakes::edit {

/// The materials @p profile binds at @p slots whose form is @p material's: of
/// its game, and in StarCraft II of its kind. Itself left out, each once.
std::vector<u32> MaterialsLike(const wem::Document& document, u32 model, wem::ProfileId profile, u32 material,
                               std::span<const u32> slots);

class MaterialSpread {
public:
    /// What a change does to one other block, where the difference would not
    /// say it: a value worked out from the rest of that block's own.
    template <class Block>
    using Verb = std::function<void(Block&)>;

    /// @p material's form, over @p others too: none leaves it the one's. Each
    /// frame before the form.
    void Open(const wem::Document& document, u32 model, wem::ProfileId profile, u32 material,
              std::vector<u32> others);

    bool Several() const {
        return !others_.empty();
    }
    const std::vector<u32>& Others() const {
        return others_;
    }

    /// For the widget drawn next, over @p field of @p block, the form's copy:
    /// which of the field's numbers, a bit each, the materials do not share. A
    /// field that is one value has one. What `After` is given next has that
    /// field for every material, though it hold what it did.
    template <class Block, class T>
    u32 Ask(const Block& block, const T& field) {
        constexpr bool kVector =
            std::is_same_v<T, Vector2f> || std::is_same_v<T, Vector3f> || std::is_same_v<T, Vector4f>;
        return AskAt(block, &field, sizeof(T), kVector ? sizeof(f32) : sizeof(T));
    }
    /// Whether they share @p field at all, for a widget over several of them:
    /// it then says with `Touch` which it wrote.
    template <class Block, class T>
    bool Differs(const Block& block, const T& field) {
        const u32 differ = Ask(block, field);
        Forget();
        return differ != 0;
    }
    template <class T>
    void Touch(const T& field) {
        touched_.push_back({&field, sizeof(T)});
    }
    /// The widgets asked about so far wrote nothing: the next write is of none
    /// of their fields.
    void Forget() {
        asked_ = nullptr;
        wrote_ = bits_ = 0;
    }
    /// The bits of a word they do not share; `Set` says which were pressed.
    template <class Block, class E>
    u32 AskBits(const Block& block, const E& word) {
        static_assert(sizeof(E) <= sizeof(u32));
        return AskBitsAt(block, &word, sizeof(E));
    }
    void Set(u32 bits) {
        bits_ |= bits;
    }
    /// Where the widget says which numbers of the field it wrote, a bit each.
    /// Not said, it wrote the whole of it.
    u32* Wrote() {
        return &wrote_;
    }

    /// Each other material's block, as it is.
    template <class Block, class F>
    void Each(F&& f) const {
        for (const wem::NativeMaterial& held : held_)
            if (const Block* block = std::get_if<Block>(&held))
                f(*block);
    }

    /// The form writes @p now over its block: the other materials the same
    /// change changes, each with its new block. With @p verb, that in place of
    /// the difference.
    template <class Block>
    std::vector<std::pair<u32, Block>> After(const Block& now, const Verb<Block>& verb = {});

private:
    u32 AskAt(const wem::native::MdxMaterial& block, const void* at, usize size, usize part);
    u32 AskAt(const wem::native::M3Material& block, const void* at, usize size, usize part);
    u32 AskBitsAt(const wem::native::MdxMaterial& block, const void* at, usize size);
    u32 AskBitsAt(const wem::native::M3Material& block, const void* at, usize size);
    template <class Block>
    u32 AskOf(const Block& block, const void* at, usize size, usize part, bool word);
    void Read();

    std::vector<u32> others_;
    /// The shown material's block as it was, the others' as they are, and
    /// those with what is not compared made the shown one's.
    wem::NativeMaterial shown_;
    std::vector<wem::NativeMaterial> held_;
    std::vector<wem::NativeMaterial> compared_;
    std::vector<ValueFields> theirs_;
    /// The field last asked about, in the form's copy.
    const void* asked_ = nullptr;
    usize askedSize_ = 0;
    usize askedPart_ = 0;
    bool askedWord_ = false;
    u32 wrote_ = 0;
    u32 bits_ = 0;
    std::vector<FieldTouch> touched_;
};

extern template std::vector<std::pair<u32, wem::native::MdxMaterial>>
MaterialSpread::After(const wem::native::MdxMaterial&, const Verb<wem::native::MdxMaterial>&);
extern template std::vector<std::pair<u32, wem::native::M3Material>>
MaterialSpread::After(const wem::native::M3Material&, const Verb<wem::native::M3Material>&);

} // namespace whiteout::flakes::edit
