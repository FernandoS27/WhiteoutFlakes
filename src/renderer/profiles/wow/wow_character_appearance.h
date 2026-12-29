#pragma once

// ============================================================================
// WowCharacterAppearance — the spawn-time half of character support.
//
// WowReplaceableTextures answers "what texture does this creature wear". This
// answers the two questions a *character* model asks instead, both of which the
// client answers from CCharacterComponent and neither of which a file can
// answer alone:
//
//   which of its 113 submeshes draw   → M2ModelAdapter::SetVisibleGeosets
//   what its blank texture slots hold → M2ModelAdapter::SetComposedTextures
//
// and a third that is no part of the file at all: the models of what it wears.
//
// The databases are read once per install, lazily, off the first character
// model spawned — a session that only ever opens creatures never touches them,
// and one that dresses nobody never reads the items'.
//
// What a character looks like is a CharacterDress, a host's to keep. The one
// given for a model here is what the next spawn of that model starts in; an
// actor on screen changes in place, ModelLoader::PrepareWowRestyle.
// ============================================================================

#include "io/install_ref.h"
#include "io/m2/m2_model_adapter.h"
#include "io/wow/character_equipment.h"
#include "io/wow/chr_customization_table.h"
#include "io/wow/helmet_anim_scaling_table.h"
#include "io/wow/particle_color_table.h"
#include "renderer/profiles/wow/install_shelf.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/m2/m2.h>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
class ProgressMonitor;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::renderer::profiles::wow {

/// Who a character is and what they have on: everything a host decides.
struct CharacterDress {
    /// ChrCustomizationChoice ids. An option none of them is of, or whose the
    /// game does not allow here, shows what the character creator opens on
    /// (io::wow::ShownChoices).
    std::vector<u32> choices;
    /// The ChrModel, for a file two races share; 0 for the file's first.
    u32 body = 0;
    /// ChrClasses, 0 for any: it has choices of its own, and files of some
    /// armour.
    u32 classId = 0;
    i32 raceBit = -1; ///< io::wow::RosterRace::bit; -1 for any.
    /// The model is a creature a druid has turned into, and this is its
    /// display; what is worn does not show. 0 for a character's own body.
    u32 creature = 0;
    io::wow::CharacterOutfit outfit;

    bool operator==(const CharacterDress&) const = default;
};

/// What a dress comes to on one model, ready to put on its adapter.
struct CharacterLook {
    std::vector<u16> geosets;
    std::vector<io::M2ComposedTexture> composed;
    std::string cape; ///< The key of the character's texture type 2.
    /// A creature's textures by type, and what recolours its emitters.
    std::vector<std::string> skin;
    std::optional<M2ParticleColorOverride> colours;
    std::vector<f32> modificators;
    /// The second models: the body's own (a Dracthyr's horns are geosets of a
    /// *different* `.m2`) and those of what is worn.
    std::vector<io::wow::WornModel> models;
    std::vector<io::wow::WornSlot> missing; ///< Worn, and the install has not got it.
    std::array<bool, 2> closedHands{};      ///< The right and the left, on what they hold.
};

/// How 12.1 puts a collections piece on its character: `CCharacterComponent`
/// attaches it at id -2, which no attachment table holds, so the piece takes
/// the character's world matrix; then `CM2Model_ApplyParentSkeletonBinding`
/// (0x1418D76F0) binds it to the character's skeleton when the piece sets
/// global 0x4000. M2_FLAGS_RE.md §3.11.
struct CollectionsBinding {
    /// Global 0x4000: the piece's bones are the character's, it plays no
    /// sequence of its own, and `parentBone` names the character bone driving
    /// each of its bones. Clear, the piece keeps its own skeleton and default
    /// sequence at the character's origin, and `parentBone` is empty.
    bool skeletonBound = false;
    std::vector<i32> parentBone;
};

/// `BindToParentSkeleton` (0x1418D7800): every piece bone takes the first
/// character bone with the same `boneNameCRC`, else the character's bone 0,
/// through an 8-bit map. Key-bone ids are never consulted.
CollectionsBinding BindCollectionsPiece(const ::whiteout::m2::Model& character,
                                        const ::whiteout::m2::Model& piece);

class WowCharacterAppearance {
public:
    /// The tables belong to the install they were read from; those of the last few
    /// are kept (InstallShelf), so going back and forth reads nothing.
    void SetContentProvider(io::IContentProvider* provider);

    /// What @p dress comes to on @p model, which was parsed from @p modelRef.
    /// Null when it is no character model. One whose databases are out of reach
    /// still gets its geosets culled down to one per group.
    ///
    /// Reads the item tables the first time something is worn, about a second;
    /// a host that has them already hands them over (@ref AdoptEquipment).
    std::optional<CharacterLook> Resolve(const io::M2ModelAdapter& adapter, const ContentRef& modelRef,
                                         const CharacterDress& dress);
    /// Put all of @p look but its models on @p adapter: before Build(), or on a
    /// live one whose textures are staged again after it.
    static void Put(io::M2ModelAdapter& adapter, CharacterLook& look);

    /// Both at once, with the dress @p modelRef was given last: a spawn's pass.
    /// Returns the look's models, which the caller is the one that can spawn.
    std::vector<io::wow::WornModel> Apply(io::M2ModelAdapter& adapter, const ContentRef& modelRef);

    /// What the next spawn of @p modelRef starts in.
    void SetDress(const ContentRef& modelRef, CharacterDress dress);
    CharacterDress Dress(const ContentRef& modelRef) const;

    /// The fileDataID naming @p ref — the key every table joins on. Zero when
    /// nothing can say, which is a loose extraction with no listfile behind it.
    /// A model's `_sdr` copy, which no table names, is the model here.
    u32 ModelFileId(const ContentRef& ref) const;

    /// The body @p modelRef is, or null: no character, or no tables.
    const io::wow::ChrModelInfo* BodyOf(const ContentRef& modelRef) const;

    /// Read the client tables now, off the thread that draws.
    ///
    /// They are per-install and read once, but they are read from inside a
    /// model load — so the first World of Warcraft model of a session used to
    /// pay for fourteen CASC reads and a third of a million rows on the render
    /// thread, with the window already up. Running this as a background task
    /// instead means a model that arrives first simply shows its default look;
    /// re-applying it afterwards is what ModelLoader::RestyleWowModel is for.
    ///
    /// Loads into this object, so it runs on the thread that spawns models; a
    /// task thread reads through @ref Read instead. Returns whether the tables
    /// ended up loaded.
    bool Prewarm(io::ProgressMonitor* progress = nullptr);

    /// Prewarm split for a task thread, as Sc2ModelCatalog::Prepared: @ref Read
    /// fills tables of its own on any thread that keeps the provider pumped,
    /// and @ref Adopt (host thread) takes them, for the install they were read
    /// from, unless a spawn has loaded its own meanwhile.
    struct Prepared {
        io::InstallRef from;
        io::wow::ChrCustomizationTable tables;
    };
    Prepared Prepare() const {
        return {install_, {}};
    }
    static bool Read(Prepared& prepared, io::ProgressMonitor* progress = nullptr);
    void Adopt(Prepared&& prepared);

    /// The item tables, read by the host for the provider @p from.
    void AdoptEquipment(const io::IContentProvider* from,
                        std::shared_ptr<const io::wow::EquipmentTables> tables);

    const io::wow::ChrCustomizationTable& Tables() const noexcept {
        return of_.tables;
    }
    /// Null until something was worn or a host gave them.
    const std::shared_ptr<const io::wow::EquipmentTables>& Equipment() const noexcept {
        return of_.equipment;
    }
    const io::wow::HelmetAnimScalingTable& HelmetScaling() const noexcept {
        return of_.helmet;
    }

private:
    /// One decoded sheet. A change of belt composes the whole body again, from
    /// a dozen sheets of which one is new.
    struct Sheet {
        std::vector<u8> rgba; ///< Empty for one that cannot be read.
        u32 width = 0, height = 0;
        bool oneBitAlpha = false;
        u64 used = 0;
    };

    /// What was read of one install.
    struct Install {
        io::wow::ChrCustomizationTable tables;
        std::shared_ptr<const io::wow::EquipmentTables> equipment;
        bool equipmentFailed = false;
        io::wow::HelmetAnimScalingTable helmet;
        io::wow::ParticleColorTable particleColors;
        std::unordered_map<u32, Sheet> sheets;

        bool Empty() const {
            return !tables.Loaded() && !equipment && !helmet.Loaded() && !particleColors.Loaded() && sheets.empty();
        }
    };

    /// The look of a creature, on the model it was parsed from.
    std::optional<CharacterLook> ResolveCreature(const io::M2ModelAdapter& adapter, const ContentRef& modelRef,
                                                 u32 display);
    bool ReadEquipment();
    const Sheet& SheetOf(u32 fileId);
    /// Forget the sheets longest unused, down to what is worth its memory.
    void TrimSheets();

    io::IContentProvider* provider_ = nullptr;
    io::InstallRef install_; ///< What the tables were read from.
    Install of_;             ///< Of `install_`.
    InstallShelf<Install> others_;
    u64 sheetClock_ = 0;
    // Keyed by ContentRef::Describe, like WowReplaceableTextures::byModel_, so
    // a host with several documents open can ask about any of them.
    std::unordered_map<std::string, CharacterDress> byModel_;
};

} // namespace whiteout::flakes::renderer::profiles::wow
