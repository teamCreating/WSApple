#include "calls.h"

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)
enum {
    page = 16384, words = page / sizeof(word), private_anonymous = 0x1002,
    madv_zero = 11, eperm = 1, efault = 14, einval = 22,
    incore = 1, anonymous = 0x80, resident_anon = incore | anonymous
};

static long advise(word address, word length, int behavior) {
    return call(75, address, length, behavior, 0, 0, 0);
}

static long mincore_call(word address, word length, void *vec) {
    return call(78, address, length, (word)vec, 0, 0, 0);
}

static void fill(volatile word *p, word value) {
    for (word i = 0; i < words; ++i) p[i] = value;
}

static int matches(const volatile word *p, word value) {
    for (word i = 0; i < words; ++i) if (p[i] != value) return 0;
    return 1;
}

int main(void) {
    long mapping = call(197, 0, 4 * page, 3, private_anonymous, -1, 0);
    CHECK(mapping > 0 && !(mapping % page));
    word base = mapping, boundary = base + 2 * page;
    volatile word *data = (volatile word *)base;
    volatile word *left = data + words, *right = left + words;
    const word pattern = 0x123456789abcdef0UL;
    fill(data, pattern);
    fill(left, ~pattern);
    fill(right, pattern);
    fill(right + words, ~pattern);

    // The two-byte range touches two whole Darwin pages, not just the
    // corresponding smaller host pages. Neither neighbouring page changes.
    CHECK(advise(boundary - 1, 2, madv_zero) == 0);
    CHECK(matches(left, 0) && matches(right, 0));
    CHECK(matches(data, pattern) && matches(right + words, ~pattern));

    // Check the entire range before discarding any of it. The first page
    // stays writable and intact if the second is protected or missing.
    fill(left, ~pattern);
    fill(right, pattern);
    CHECK(call(74, boundary, page, 1, 0, 0, 0) == 0);
    CHECK(advise(boundary - 1, 2, madv_zero) == -eperm);
    CHECK(matches(left, ~pattern) && matches(right, pattern));
    CHECK(call(74, boundary, page, 0, 0, 0, 0) == 0);
    CHECK(advise(boundary, page, madv_zero) == -eperm);
    CHECK(call(73, boundary, page, 0, 0, 0, 0) == 0);
    CHECK(advise(boundary - 1, 2, madv_zero) == -einval);
    CHECK(matches(left, ~pattern));
    CHECK(advise(~(word)0 - 1, 4, madv_zero) == -einval);
    CHECK(advise(base, page, -1) == -einval);

    // mincore[78] on mapped + unmapped hole + non-page-aligned start/len (like libsqlite3).
    unsigned char vec[4] = {0xaa, 0xaa, 0xaa, 0xaa};
    CHECK(mincore_call(base, 4 * page, vec) == 0);
    CHECK((vec[0] & resident_anon) == resident_anon);
    CHECK((vec[1] & resident_anon) == resident_anon);
    CHECK(vec[2] == anonymous);
    CHECK((vec[3] & resident_anon) == resident_anon);

    // Unaligned sub-page query inside resident page (mirrors libsqlite3 mincore(ptr, 8, &byte)).
    unsigned char one = 0;
    CHECK(mincore_call(base + 0x900, 8, &one) == 0);
    CHECK((one & resident_anon) == resident_anon);
    CHECK(mincore_call((word)&one, 1, &one) == 0 && (one & resident_anon) == resident_anon);

    // Unaligned 2-byte query spanning mapped page 1 into unmapped page 2.
    vec[0] = vec[1] = 0x55;
    CHECK(mincore_call(boundary - 1, 2, vec) == 0);
    CHECK((vec[0] & incore) && vec[1] == anonymous);

    // High / PAC-tagged unmapped address (mirrors libsqlite3 pointer validation)
    // succeeds with the resident bit clear.
    one = 0xaa;
    CHECK(mincore_call(0xab4f00029442fe24UL, 8, &one) == 0 && one == anonymous);

    // len == 0 succeeds without touching vec (even invalid vec).
    CHECK(mincore_call(base, 0, (void *)0) == 0);
    // Both raw and page-rounded wraparound fail range sanitization.
    CHECK(mincore_call(~(word)0 - 1, 4, vec) == -einval);
    CHECK(mincore_call(~(word)0 - 16, 8, vec) == -einval);
    // Bad vec returns EFAULT (read-only or unmapped).
    CHECK(mincore_call(base, page, (void *)0) == -efault);
    CHECK(call(74, base, page, 1, 0, 0, 0) == 0);
    CHECK(mincore_call(base, page, (void *)base) == -efault);
    CHECK(call(74, base, page, 3, 0, 0, 0) == 0);

    // FREE and FREE_REUSABLE permit discard. Only a fresh write after
    // FREE_REUSE must be visible, regardless of memory pressure.
    static const int hints[] = {0, 1, 2, 3, 4, 5, 7, 8};
    for (word i = 0; i < sizeof hints / sizeof hints[0]; ++i)
        CHECK(advise(base + page, page, hints[i]) == 0);
    fill(left, pattern);
    CHECK(matches(left, pattern) && matches(data, pattern) && matches(right + words, ~pattern));
    CHECK(call(73, base, 2 * page, 0, 0, 0, 0) == 0);
    CHECK(call(73, boundary + page, page, 0, 0, 0, 0) == 0);
    static const char ok[] = "madvise ok\n";
    CHECK(output(1, ok, sizeof ok - 1) == sizeof ok - 1);
    return 0;
}
