#pragma once

// ============================================================================
// The Workshop's Fracture draft (EDIT_MODE_FRACTURE_DESIGN.md §3, §10): the
// break computed on a worker from a copy of the session's document, and shown
// in the viewport in the meshes' place before anything is journalled.
//
// The draft is what Create commits: the targets broken (`BreakModel`), and the
// physics on them (`BuildFracturePhysics`). The display copy beside it draws
// each piece as a mesh of its own, so a piece can be tinted and marked by
// geoset; its nodes are the draft's, so a pose fits both.
// ============================================================================

#include "edit/fracture_edits.h"
#include "edit/fracture_settings.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace whiteout::models::wem {
struct BakeRun;
struct Pose;
} // namespace whiteout::models::wem

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// What the worker made of a document and its settings.
struct FractureDraft {
    u64 generation = 0;
    /// The session's revision it was broken from.
    u32 revision = 0;
    u32 model = 0;
    FractureSettings settings;
    wem::geom::fracture::FractureSpec spec;
    wem::geom::fracture::FractureResult result;
    FracturePhysics physics;
    FracturePhysicsMade made;
    /// The break before the physics: what a change to the physics alone
    /// starts from again, keeping the pieces (§11.2).
    wem::Document broken;
    /// The break made the filling's own material in `broken` (NEXT §5.2).
    bool fillingMade = false;
    /// What Create commits.
    wem::Document document;
    /// The draft with each piece a mesh of its own.
    wem::Document display;
    /// Per display mesh, its piece, or none for a mesh the fracture left alone.
    std::vector<u32> pieceOfMesh;
    /// Per piece, its display meshes.
    std::vector<std::vector<u32>> meshesOfPiece;
    /// Per display mesh, the mesh it is in the document that was broken: a
    /// piece's is its target, so a piece can stand for its mesh in the view.
    /// None for a mesh the break added and hid (a whole mesh).
    std::vector<u32> sourceOfMesh;
    /// Per piece, one of six shades: neighbours never share one (§7.2).
    std::vector<u8> shade;
    std::vector<u8> statics;
    /// The cracks on the outside (§3.3), as point pairs at rest: each cut edge
    /// once for every piece beside it, so each half moves with its piece.
    std::vector<Vector3f> cracks;
    std::vector<u32> crackPiece;
    /// With the skeleton cut, each crack point's skin, so a crack bends with
    /// its piece: the heaviest four, a weight of 0 for none. Else empty.
    std::vector<std::array<wem::geom::Influence, 4>> crackSkin;
    /// Per piece, its lowest point's height at rest: the rules' (§7.2).
    std::vector<f32> pieceLow;
    /// The targets' box and its middle, at rest: what the exploded view and
    /// the blast's defaults read.
    Vector3f low{0, 0, 0};
    Vector3f high{0, 0, 0};
    f32 seconds = 0.0f;
};

/// The blast's defaults for a draft's targets (§8.1): the middle of their box
/// at 30 % of its height, and 1.5 times their bounding radius.
void DefaultBlast(const Vector3f& low, const Vector3f& high, Vector3f& centre, f32& radius);

/// The blast @p settings set, else the default round their targets (§8.1),
/// from @p draft's box when it broke the same targets. False with no target.
bool BlastOf(const wem::Document& document, u32 model, const FractureSettings& settings, const FractureDraft* draft,
             Vector3f& centre, f32& radius);

/// @p settings' targets and the box round them, from @p document's model.
bool TargetBox(const wem::Document& document, u32 model, const FractureSettings& settings, Vector3f& low,
               Vector3f& high);

/// The draft of @p settings on a copy of @p document; empty `result` refusal
/// says why when there is none. @p previous, of the same @p revision and the
/// same break, lends its pieces: only the physics is made again.
std::shared_ptr<FractureDraft> MakeFractureDraft(const wem::Document& document, u32 model,
                                                 const FractureSettings& settings, u64 generation, u32 revision,
                                                 const FractureDraft* previous = nullptr);

/// @p statics, one per piece of @p draft, kept as places (§7.3): each
/// piece's seeds, or its centroid for a Whole one, into @p settings' static
/// or free list.
void KeepStaticPlaces(const FractureDraft& draft, const std::vector<u8>& statics, FractureSettings& settings);

/// A Stays rule on every piece of @p draft from @p statics. `Below` reads
/// @p height (model space), `OutsideBlast` the blast's @p centre and @p radius.
std::vector<u8> ApplyStayRule(const FractureDraft& draft, std::vector<u8> statics, StayRule rule, f32 height,
                              const Vector3f& centre, f32 radius);

/// The readouts of @p run, a recording of @p draft's blast clip (§10), the
/// blast at @p centre reaching @p radius.
FractureReadout ReadFractureRun(const FractureDraft& draft, const wem::BakeRun& run, const Vector3f& centre,
                                f32 radius);

/// @p draft's nodes at @p seconds into @p run, as Simulate plays them.
void PoseFractureRun(const FractureDraft& draft, const wem::BakeRun& run, f32 seconds, wem::Pose& pose);

/// A piece's colour (§7.2): shades of the Physics workspace's Dynamic blue, or
/// of its Static grey.
Vector3f PieceColour(u8 shade, bool fixed);

/// A dynamic piece's colour by when it lets go (NEXT §4.2), @p share 0 for
/// the first and 1 for the last: yellow to deep red, as the push arrows run.
Vector3f ReleaseColour(f32 share, u8 shade);

/// The draft on a worker of its own, one at a time: asking again while one
/// runs keeps the newest wish, which starts when the running one is done.
class FractureWorker {
public:
    FractureWorker() = default;
    ~FractureWorker();
    FractureWorker(const FractureWorker&) = delete;
    FractureWorker& operator=(const FractureWorker&) = delete;

    /// @p settings broken on a copy of @p document, for @p generation.
    void Want(const wem::Document& document, u32 model, const FractureSettings& settings, u64 generation,
              u32 revision);
    /// Collects a finished draft: true when a newer one landed. Host thread.
    bool Poll();
    /// Blocks until the running job is done, leaving it for `Poll`: the shots'.
    void Wait();
    bool Running() const;
    /// The newest finished draft, or null.
    std::shared_ptr<const FractureDraft> Draft() const {
        return draft_;
    }
    void Clear();

private:
    struct Wish {
        wem::Document document;
        u32 model = 0;
        FractureSettings settings;
        u64 generation = 0;
        u32 revision = 0;
        /// The newest draft when the job starts, whose pieces it may keep.
        std::shared_ptr<const FractureDraft> previous;
    };
    void Start(std::unique_ptr<Wish> wish);
    void Join();

    std::thread thread_;
    std::atomic<bool> done_{false};
    bool running_ = false;
    std::shared_ptr<FractureDraft> made_;
    std::unique_ptr<Wish> pending_;
    std::shared_ptr<const FractureDraft> draft_;
};

} // namespace whiteout::flakes::edit
