// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// The snapshot holds pixels and identity values only. No UIKit object is
// retained, dereferenced later or sent to the host.
typedef struct {
    uintptr_t window, layer, context;
    unsigned commit;
    double x, y, width, height, alpha;
} ModelStamp;

static inline _Bool sameSurface(ModelStamp a, ModelStamp b) {
    return a.window == b.window && a.layer == b.layer && a.context == b.context &&
           a.x == b.x && a.y == b.y &&
           a.width == b.width && a.height == b.height && a.alpha == b.alpha;
}

static inline _Bool sameWindow(ModelStamp a, ModelStamp b) {
    return a.commit && a.commit == b.commit && sameSurface(a, b);
}

static inline uint64_t windowMask(unsigned count) {
    return count == 64 ? UINT64_MAX : (UINT64_C(1) << count) - 1;
}

// Limit reuse even if a sibling is updated on every turn. In-place
// changes to a backing surface need not increment a CA context's commit.
static inline uint64_t reusableWindows(uint64_t matching, unsigned count, unsigned uses,
                                       _Bool followup, _Bool partial, _Bool missingEdges) {
    if (uses >= 2) return 0;
    if (followup || (partial && (missingEdges || matching != windowMask(count))))
        return matching;
    return 0; // A scheduled full refresh must still repaint every layer.
}
