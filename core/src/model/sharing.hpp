// sharing.hpp — bytes that several files have in common are counted once.
#pragma once

#include "wtng/file_store.hpp"

#include <vector>

namespace wtng::detail {

// Decides which file of each group counts the common bytes: the one that appeared first; of those
// that appeared together, the first by path. So the answer depends on the files alone, not on the
// order in which a scan found them. Sets `allocated` and the flag CountedElsewhere of every file in
// `shared`, sorts it by node and drops what only might have shared but has no partner.
void settle_sharing(NodeColumns&, const NameArena&, std::vector<SharedFile>& shared);

} // namespace wtng::detail
