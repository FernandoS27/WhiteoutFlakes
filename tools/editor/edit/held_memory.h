#pragma once

// ============================================================================
// What one journal entry keeps in memory. An entry shares most of it with its
// neighbours (a mesh, an array no edit between them wrote), so the shared
// pieces are named and the journal counts each of them once.
// ============================================================================

#include "edit/edit_journal.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

/// @p entry's memory. Every kind of edit answers: one added to `EditStep`
/// without a line in held_memory.cpp is a compile error there.
HeldMemory MemoryOf(const JournalEntry& entry);

} // namespace whiteout::flakes::edit
