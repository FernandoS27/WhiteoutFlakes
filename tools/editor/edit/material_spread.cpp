#include "edit/material_spread.h"

#include "edit/material_edits.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>

namespace whiteout::flakes::edit {

namespace {

namespace native = wem::native;

/// The form is read from a value it never writes: a table names its bytes.
template <class Block>
ValueFields FieldsIn(const Block& block) {
    return FieldsOf(const_cast<Block&>(block));
}

ValueFields FieldsIn(const wem::NativeMaterial& block) {
    if (const auto* mdx = std::get_if<native::MdxMaterial>(&block))
        return FieldsIn(*mdx);
    if (const auto* m3 = std::get_if<native::M3Material>(&block))
        return FieldsIn(*m3);
    return {};
}

bool SameForm(const wem::NativeMaterial& a, const wem::NativeMaterial& b) {
    if (std::holds_alternative<native::MdxMaterial>(a))
        return std::holds_alternative<native::MdxMaterial>(b);
    const auto* one = std::get_if<native::M3Material>(&a);
    const auto* other = std::get_if<native::M3Material>(&b);
    return one && other && one->body.index() == other->body.index();
}

/// Whether two layers in one place take the same fields.
bool ShadeAlike(const native::MdxLayer& a, const native::MdxLayer& b) {
    return a.isHd == b.isHd && ShadesAsHd(a.shaderType) == ShadesAsHd(b.shaderType);
}

/// @p to's layers that do not shade as @p shown's in their place, as @p from
/// has them.
void KeepUnlike(native::MdxMaterial& to, const native::MdxMaterial& from, const native::MdxMaterial& shown,
                const native::MdxMaterial& held) {
    for (usize i = 0; i < std::min({to.layers.size(), shown.layers.size(), held.layers.size(), from.layers.size()}); ++i)
        if (!ShadeAlike(held.layers[i], shown.layers[i]))
            to.layers[i] = from.layers[i];
}

} // namespace

std::vector<u32> MaterialsLike(const wem::Document& document, u32 model, wem::ProfileId profile, u32 material,
                               std::span<const u32> slots) {
    std::vector<u32> others;
    const wem::ProfileMaterialSet* set = document.models[model].setFor(profile);
    if (!set || material >= set->materials.size())
        return others;
    const wem::NativeMaterial& shown = set->materials[material].Native();
    // The shown one has to be among them: a form can be of a slot not picked.
    bool among = false;
    for (const u32 slot : slots) {
        if (slot >= set->slotBindings.size() || set->slotBindings[slot].byLook.empty())
            continue;
        const u32 bound = set->slotBindings[slot].byLook[0];
        among = among || bound == material;
        if (bound != material && bound < set->materials.size() && SameForm(shown, set->materials[bound].Native()) &&
            std::find(others.begin(), others.end(), bound) == others.end())
            others.push_back(bound);
    }
    if (!among)
        others.clear();
    return others;
}

void MaterialSpread::Open(const wem::Document& document, u32 model, wem::ProfileId profile, u32 material,
                          std::vector<u32> others) {
    others_ = std::move(others);
    held_.clear();
    touched_.clear();
    Forget();
    const wem::ProfileMaterialSet* set = document.models[model].setFor(profile);
    if (!set || material >= set->materials.size())
        others_.clear();
    if (Several()) {
        shown_ = set->materials[material].Native();
        held_.reserve(others_.size());
        for (const u32 other : others_)
            held_.push_back(set->materials[other].Native());
    } else {
        shown_ = {};
    }
    Read();
}

void MaterialSpread::Read() {
    compared_ = held_;
    if (const auto* shown = std::get_if<native::MdxMaterial>(&shown_))
        for (wem::NativeMaterial& other : compared_)
            if (auto* block = std::get_if<native::MdxMaterial>(&other)) {
                const native::MdxMaterial held = *block;
                KeepUnlike(*block, *shown, *shown, held);
            }
    theirs_.clear();
    for (const wem::NativeMaterial& other : compared_)
        theirs_.push_back(FieldsIn(other));
}

template <class Block>
u32 MaterialSpread::AskOf(const Block& block, const void* at, usize size, usize part, bool word) {
    Forget();
    if (!Several())
        return 0;
    const ValueFields fields = FieldsIn(block);
    u32 differ = 0;
    for (const ValueFields& other : theirs_) {
        if (word) {
            differ |= BitsThatDiffer(fields, other, at, size);
            continue;
        }
        for (u32 i = 0; i * part < size; ++i)
            if (FieldDiffers(fields, other, static_cast<const u8*>(at) + i * part, part))
                differ |= 1u << i;
    }
    asked_ = at;
    askedSize_ = size;
    askedPart_ = part;
    askedWord_ = word;
    return differ;
}

u32 MaterialSpread::AskAt(const native::MdxMaterial& block, const void* at, usize size, usize part) {
    return AskOf(block, at, size, part, false);
}
u32 MaterialSpread::AskAt(const native::M3Material& block, const void* at, usize size, usize part) {
    return AskOf(block, at, size, part, false);
}
u32 MaterialSpread::AskBitsAt(const native::MdxMaterial& block, const void* at, usize size) {
    return AskOf(block, at, size, size, true);
}
u32 MaterialSpread::AskBitsAt(const native::M3Material& block, const void* at, usize size) {
    return AskOf(block, at, size, size, true);
}

template <class Block>
std::vector<std::pair<u32, Block>> MaterialSpread::After(const Block& now, const Verb<Block>& verb) {
    std::vector<std::pair<u32, Block>> written;
    const Block* was = std::get_if<Block>(&shown_);
    if (!Several() || !was) {
        touched_.clear();
        return written;
    }
    const ValueFields before = FieldsIn(*was), after = FieldsIn(now);
    std::vector<FieldTouch> touched = std::exchange(touched_, {});
    if (asked_ && askedWord_) {
        if (bits_ != 0)
            touched.push_back({asked_, askedSize_, bits_});
    } else if (asked_ && wrote_ != 0 && askedPart_ < askedSize_) {
        for (u32 i = 0; i * askedPart_ < askedSize_; ++i)
            if ((wrote_ >> i & 1u) != 0)
                touched.push_back({static_cast<const u8*>(asked_) + i * askedPart_, askedPart_});
    } else if (asked_) {
        touched.push_back({asked_, askedSize_});
    }
    for (usize i = 0; i < others_.size(); ++i) {
        const Block* held = std::get_if<Block>(&held_[i]);
        if (!held)
            continue;
        Block next = *held;
        if (verb)
            verb(next);
        else
            SpreadChange(before, after, [&] { return FieldsOf(next); }, touched);
        if constexpr (std::is_same_v<Block, native::MdxMaterial>)
            KeepUnlike(next, *held, *was, *held);
        if (wem::SameReflected(next, *held))
            continue;
        held_[i] = next;
        written.emplace_back(others_[i], std::move(next));
    }
    shown_ = now;
    Forget();
    Read();
    return written;
}

template std::vector<std::pair<u32, native::MdxMaterial>>
MaterialSpread::After(const native::MdxMaterial&, const Verb<native::MdxMaterial>&);
template std::vector<std::pair<u32, native::M3Material>>
MaterialSpread::After(const native::M3Material&, const Verb<native::M3Material>&);

} // namespace whiteout::flakes::edit
