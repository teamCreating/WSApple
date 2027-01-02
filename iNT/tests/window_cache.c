// SPDX-License-Identifier: GPL-3.0-or-later
#undef NDEBUG
#include <assert.h>
#include "../third_party/ioswine/window_cache.h"

int main(void) {
    const ModelStamp page = {1, 2, 3, 4, 0, 0, 390, 844, 1};
    ModelStamp sheet = {5, 6, 7, 8, 0, 240, 390, 604, 1};
    ModelStamp next = sheet;
    assert(sameWindow(page, page) && !sameWindow(page, sheet));
    ++next.commit;
    assert(sameSurface(sheet, next) && !sameWindow(sheet, next));
    uint64_t matching = sameWindow(page, page) | (sameWindow(sheet, next) << 1);
    assert(reusableWindows(matching, 2, 0, 0, 1, 0) == 1);
    assert(reusableWindows(matching, 2, 1, 0, 1, 0) == 1);
    assert(!reusableWindows(matching, 2, 2, 0, 1, 0));
    assert(!reusableWindows(matching, 2, 0, 0, 0, 0));
    assert(!reusableWindows(3, 2, 0, 0, 1, 0));
    assert(reusableWindows(3, 2, 0, 1, 0, 0) == 3);
    assert(reusableWindows(3, 2, 0, 0, 1, 1) == 3);
    assert(windowMask(64) == UINT64_MAX && windowMask(1) == 1);
    next = sheet;
    next.y++;
    assert(!sameWindow(sheet, next));
    next = sheet;
    next.alpha = .5;
    assert(!sameWindow(sheet, next));
    next = sheet;
    next.context++;
    assert(!sameWindow(sheet, next));
    next = sheet;
    next.layer++;
    assert(!sameWindow(sheet, next));
    sheet.commit = 0;
    assert(!sameWindow(sheet, sheet));
    return 0;
}
