#pragma once

#include "types.h"
#include "whiteout/flakes/model_types.h"
#include "whiteout/flakes/types.h"

#include <optional>
#include <vector>

namespace whiteout::flakes::renderer {
class ISoundEmitter;
}
namespace whiteout::flakes::renderer::model {
struct Actor;
}

namespace whiteout::flakes::renderer::effects {

class Sc2EventPlayer;
class SpnSpawner;
class SplatService;

class EventEmitterPool {
public:
    void Reset(std::vector<model::EventObjectConfig> configs, std::vector<u32> globalSequences);

    void Tick(const model::Actor& actor, const std::vector<Matrix44f>& boneWorldMatrices,
              i32 activeSeqIdx, i32 localTimeMs, i32 globalTimeMs, i32 seqStartMs, i32 seqEndMs,
              SplatService* splats, SpnSpawner* spn, ISoundEmitter* sounds,
              Sc2EventPlayer* sc2 = nullptr);

    bool Empty() const {
        return entries_.empty();
    }

    /// The clock jumped: the next tick puts every cursor where the clock is
    /// and fires nothing it skipped.
    void Seek() {
        seek_ = true;
        playFrom_.reset();
    }

    /// A play starts at @p localTimeMs of the sequence's clock. A jump as Seek
    /// is, except that the keys from there on are the play's own, the one
    /// sitting on that time included.
    void PlayFrom(i32 localTimeMs) {
        seek_ = true;
        playFrom_ = localTimeMs;
    }

private:
    struct Entry {
        model::EventObjectConfig cfg;
        i32 lastFrame = -1;
        bool resolutionFailed = false;
    };
    std::vector<Entry> entries_;
    std::vector<u32> globalSequences_;
    i32 prevSeqIdx_ = -1;
    bool seek_ = false;
    std::optional<i32> playFrom_;
};

} // namespace whiteout::flakes::renderer::effects
