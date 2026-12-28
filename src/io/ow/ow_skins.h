#pragma once

// OwSkins — what Overwatch's skins change.
//
// A skin changes nothing of its hero but which files the hero's references stand
// for: the entity, the weapons it carries and the hardpoints they hang on are the
// hero's own, read with other models, looks, clips and textures in the place of
// some. The install's resource graph lists these for every skin.

#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/guid.h>
#include <whiteout/storages/casc/ow_skins.h>

#include <memory>
#include <optional>
#include <vector>

namespace whiteout::flakes::io {

class IContentProvider;

class OwSkins {
public:
    using Guid = models::ow::Guid;
    using Swap = storages::casc::OwSkinSwap;

    struct Skin {
        Guid guid = 0;
        std::vector<Swap> swaps; ///< By source.
    };
    /// What a file is in the place of, and in which skin.
    struct Place {
        const Skin* skin = nullptr;
        Guid source = 0;
    };

    explicit OwSkins(std::vector<Skin> skins);

    /// @brief Read @p provider's install, which takes a fifth of a second; none of
    ///        them when it cannot be.
    static std::unique_ptr<OwSkins> Read(IContentProvider& provider);

    const Skin* Find(Guid skin) const; ///< Null for one there is not.
    /// @brief The place @p file has in @p skin, or without one that brings it in the first
    ///        that does, by GUID.
    std::optional<Place> PlaceOf(Guid file, Guid skin = 0) const;
    /// @brief Every skin that brings @p file, by GUID. The teams of a league share their
    ///        models, and so do the colours of many a skin.
    std::vector<Guid> Bringing(Guid file) const;

    usize Count() const {
        return skins_.size();
    }

private:
    std::vector<Skin> skins_; ///< By GUID.
};

/// @brief What references stand for while a skin is worn: without one, themselves.
///        Has to be outlived by the skin.
class OwWorn {
public:
    using Guid = models::ow::Guid;

    OwWorn() = default;
    explicit OwWorn(const OwSkins::Skin* skin);

    Guid operator()(Guid reference) const;
    Guid Skin() const {
        return skin_ ? skin_->guid : 0;
    }
    /// @brief The skin when it changes what a material is read from, else 0: what
    ///        materials read with it are told apart by.
    Guid Materials() const {
        return materials_;
    }

private:
    const OwSkins::Skin* skin_ = nullptr;
    Guid materials_ = 0;
};

} // namespace whiteout::flakes::io
