#pragma once

// Where a part of an actor is on screen: a box in world units round what its
// geosets draw as it stands now. What a wardrobe turns the camera to
// (features/wardrobe.h, Bounds).

#include "whiteout/flakes/model_source.h"
#include "whiteout/flakes/types.h"

#include <functional>

namespace whiteout::flakes::renderer::model {
struct Actor;
} // namespace whiteout::flakes::renderer::model

namespace whiteout::flakes {

struct WorldBox {
    Vector3f lo{}, hi{};
    bool any = false;

    void Add(const Vector3f& p);
    /// @p box's corners, put in the world by @p world.
    void Add(const ModelBounds& box, const Matrix44f& world);
};

/// Adds the geosets of @p model, @p actor's own, that @p wanted takes, in the
/// pose the actor stands in.
void AddPosed(WorldBox& box, const renderer::model::Actor& actor, renderer::model::IModelSource& model,
              const std::function<bool(i32 geoset)>& wanted);

} // namespace whiteout::flakes
