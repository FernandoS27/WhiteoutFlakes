#include "edit/index_follower.h"

#include "edit/edit_session.h"
#include "edit/handle_table.h"

#include <algorithm>

namespace whiteout::flakes::edit {

namespace {

std::array<u32, static_cast<usize>(HandleKind::Count)> NumberingsOf(const EditSession& session) {
    std::array<u32, static_cast<usize>(HandleKind::Count)> out{};
    out[static_cast<usize>(HandleKind::Node)] = session.Numbering();
    out[static_cast<usize>(HandleKind::Mesh)] = session.MeshNumbering();
    out[static_cast<usize>(HandleKind::Material)] = session.MaterialNumbering();
    out[static_cast<usize>(HandleKind::Texture)] = session.MaterialNumbering();
    out[static_cast<usize>(HandleKind::Clip)] = session.ClipNumbering();
    return out;
}

} // namespace

void IndexFollower::Anchor(const EditSession& session, std::span<const IndexRef> refs) {
    session_ = session.Serial();
    numbering_ = NumberingsOf(session);
    held_.clear();
    if (refs.empty())
        return;
    const HandleTable& handles = session.Handles();
    for (const IndexRef& ref : refs)
        held_.push_back({ref.kind, *ref.index, handles.HandleOf(ref.kind, *ref.index)});
}

std::vector<std::string> IndexFollower::Follow(const EditSession& session, std::span<const IndexRef> refs) {
    std::vector<std::string> gone;
    if (session_ != session.Serial()) {
        Anchor(session, refs);
        return gone;
    }
    const auto same = [](const IndexRef& ref, const Held& held) {
        return ref.kind == held.kind && *ref.index == held.index;
    };
    const bool untouched = std::equal(refs.begin(), refs.end(), held_.begin(), held_.end(), same);
    const auto now = NumberingsOf(session);
    if (now == numbering_) {
        if (!untouched)
            Anchor(session, refs);
        return gone;
    }
    if (refs.empty()) {
        Anchor(session, refs);
        return gone;
    }
    const HandleTable& handles = session.Handles();
    for (const IndexRef& ref : refs) {
        const usize kind = static_cast<usize>(ref.kind);
        if (now[kind] == numbering_[kind] || *ref.index == wem::kInvalidIndex)
            continue;
        const auto held =
            std::find_if(held_.begin(), held_.end(), [&](const Held& h) { return same(ref, h) && !h.handle.empty(); });
        // One the tool set since: it was picked from the model as it is.
        if (held == held_.end())
            continue;
        const HandleTable::Lookup found = handles.Resolve(ref.kind, held->handle);
        *ref.index = found.index;
        if (!found.Found())
            gone.push_back(held->handle);
    }
    Anchor(session, refs);
    return gone;
}

std::vector<std::string> FollowList(IndexFollower& follower, const EditSession& session, HandleKind kind,
                                    std::vector<u32>& list) {
    std::vector<IndexRef> refs;
    refs.reserve(list.size());
    for (u32& index : list)
        refs.push_back({kind, &index});
    std::vector<std::string> gone = follower.Follow(session, refs);
    if (std::erase(list, wem::kInvalidIndex) != 0) {
        refs.clear();
        for (u32& index : list)
            refs.push_back({kind, &index});
        follower.Anchor(session, refs);
    }
    return gone;
}

} // namespace whiteout::flakes::edit
