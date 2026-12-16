#include "features/d4_actor.h"

#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "io/d4/d4_animation.h"
#include "io/d4/d4_model_adapter.h"
#include "renderer/effects/d4_actor_effects.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"

namespace whiteout::flakes {

namespace {

class D4ActorImpl final : public D4Actor {
public:
    D4ActorImpl(renderer::RenderService& service, DocumentManager& documents, PlaybackController& playback)
        : service_(service), documents_(documents), playback_(playback) {}

    std::optional<AnimationRow> Animation() const override {
        const io::D4Animation* anim = Bind();
        if (!anim)
            return std::nullopt;
        AnimationRow row;
        const i32 playing = playback_.ActiveSequence();
        row.variants = anim->VariantCount(playing);
        row.variant = anim->Variant(playing);
        row.travels = anim->Travels();
        return row;
    }

    void SetVariant(i32 variant) override {
        io::D4Animation* anim = Bind();
        renderer::model::Actor* hero = playback_.FocusActor();
        if (!anim || !hero)
            return;
        const i32 playing = playback_.ActiveSequence();
        anim->SetVariant(playing, variant);
        // The clip's length and blend are the new permutation's: the driver
        // re-reads the list, and the clip keeps playing.
        hero->animation.Bind(hero->animation.Source());
        playback_.RefreshSequences(documents_.ActiveState(), hero, /*resetSelection*/ false);
        playback_.SelectSequence(playing);
    }

    void SetTravels(bool travels) override {
        if (io::D4Animation* anim = Bind())
            anim->SetTravels(travels);
    }

    std::string ClipName(i32 sequence) const override {
        const io::D4Animation* anim = Bind();
        return anim ? anim->ClipName(sequence) : std::string{};
    }

    std::vector<i32> MessageKeys() const override {
        std::vector<i32> keys;
        const auto adapter = service_.Loader().D4AdapterOf(documents_.ActiveState().focusActor);
        if (!adapter)
            return keys;
        for (const i32 key : adapter->MessageKeys())
            if (const auto* events = adapter->MessageEvents(key); events && !events->empty())
                keys.push_back(key);
        return keys;
    }

    void PlayMessage(i32 key) override {
        renderer::model::Actor* hero = playback_.FocusActor();
        if (hero && hero->d4Effects)
            hero->d4Effects->PlayMessage(key);
    }

    bool HasRagdoll() const override {
        const auto adapter = service_.Loader().D4AdapterOf(documents_.ActiveState().focusActor);
        return adapter && adapter->HasDeathRagdoll();
    }

    bool Ragdoll() const override {
        return service_.Loader().D4Ragdoll(documents_.ActiveState().focusActor);
    }

    void SetRagdoll(bool on) override {
        service_.Loader().SetD4Ragdoll(documents_.ActiveState().focusActor, on);
    }

private:
    /// The focus actor's animation; null when it is not a Diablo IV actor
    /// with something to play. Owned by the actor.
    io::D4Animation* Bind() const {
        const auto adapter = service_.Loader().D4AdapterOf(documents_.ActiveState().focusActor);
        return adapter ? adapter->Animation() : nullptr;
    }

    renderer::RenderService& service_;
    DocumentManager& documents_;
    PlaybackController& playback_;
};

} // namespace

std::unique_ptr<D4Actor> MakeD4Actor(renderer::RenderService& service, DocumentManager& documents,
                                     PlaybackController& playback) {
    return std::make_unique<D4ActorImpl>(service, documents, playback);
}

} // namespace whiteout::flakes
