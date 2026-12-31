#pragma once

namespace waterfall_contrast_policy {
    // During a contrast-only rebuild (including one combined with a view
    // rebuild), keep streaming rows on the last fully displayed range until
    // the replacement history is complete.
    inline bool useCommittedRange(bool contrastRebuild, bool rebuildPending, bool rebuildActive) {
        return contrastRebuild && (rebuildPending || rebuildActive);
    }
}
