#pragma once

#include <cornflakes/interface/asset/effect_asset_model.hpp>
#include <cornflakes/asset/object_accessors.hpp>
#include <cornflakes/interface/binding/layer_program.hpp>
#include <cornflakes/interface/core/arena.hpp>
#include <cornflakes/interface/core/types.hpp>

#include <string_view>

namespace whiteout::cornflakes {

class IMeshResourceProvider;
class ITextureResourceProvider;
class IVectorFieldProvider;
class IssueBag;

struct BindResources {
    IMeshResourceProvider* meshes = nullptr;
    ITextureResourceProvider* textures = nullptr;
    IVectorFieldProvider* vectorFields = nullptr;
    IssueBag* issues = nullptr;
    bool yUp = false;
};

std::string_view stableCopy(std::string_view src, IArena& arena);

void loadScopePrograms(const EffectAssetModel& model, const AssetObject& layerCache,
                       LayerProgram& lp, IArena& arena);

void loadRenderers(const EffectAssetModel& model, const AssetObject& layerCache, LayerProgram& lp,
                   IArena& arena);

void loadSamplers(const EffectAssetModel& model, const AssetObject& layerCache, LayerProgram& lp,
                  IArena& arena, const BindResources& res);

// The name a layer field (`CLayerCompileCacheField`) is bound by in the layer's
// programs; empty for a runtime built-in.
std::string_view layerFieldName(const AssetObject& fieldObj, IArena& arena);

}
