#pragma once

// ============================================================================
// One reference to an AssetManager slot, let go with its owner.
//
// `AssetManager::Acquire` hands one out and there is no other way to hold a
// slot, so nothing has to remember to release. The slot's NUMBER, which draws
// and lookups pass around, is no reference: it is good while the claim stands.
//
// Move-only. Safe past its manager: a device going down takes the manager and
// every slot with it, and a claim dropped after that lets go of nothing.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <memory>
#include <utility>

namespace whiteout::flakes::renderer::assets {

class AssetManager;
namespace detail {
struct AssetManagerLink;
}

class AssetClaim {
public:
    AssetClaim() = default;
    ~AssetClaim() {
        Drop();
    }

    AssetClaim(AssetClaim&& other) noexcept
        : link_(std::move(other.link_)), slot_(std::exchange(other.slot_, 0u)) {}
    AssetClaim& operator=(AssetClaim&& other) noexcept {
        if (this != &other) {
            Drop();
            link_ = std::move(other.link_);
            slot_ = std::exchange(other.slot_, 0u);
        }
        return *this;
    }
    AssetClaim(const AssetClaim&) = delete;
    AssetClaim& operator=(const AssetClaim&) = delete;

    /// The slot's number, `AssetManager::kInvalidSlot` for none.
    u32 Slot() const noexcept {
        return slot_;
    }
    explicit operator bool() const noexcept {
        return slot_ != 0;
    }

    /// Lets go now instead of at destruction.
    void Drop();

private:
    friend class AssetManager;
    AssetClaim(std::shared_ptr<detail::AssetManagerLink> link, u32 slot)
        : link_(std::move(link)), slot_(slot) {}

    std::shared_ptr<detail::AssetManagerLink> link_;
    u32 slot_ = 0;
};

} // namespace whiteout::flakes::renderer::assets
