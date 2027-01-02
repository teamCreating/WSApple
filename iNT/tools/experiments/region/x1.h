/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef IUWP_X1_H
#define IUWP_X1_H
#include <stdint.h>
#include <stdbool.h>

/* The inline code contains only relative branches and CPU field offsets.
 * Page addresses, PAC keys, process pointers and TCG link sites stay local. */
enum { X1_CAPACITY = 512, X1_WORDS = 9 };
typedef struct {
    uint32_t words[X1_WORDS]; /* head, tail, optional dispatch */
    uint32_t profile, flags, regs, nf, zf, cf, vf, stop, budget;
} X1Key;

enum X1Count {
    X1_SITES, X1_TAKEN, X1_FUSED, X1_DISPATCH, X1_EMPTY, X1_SLOW,
    X1_GENERATED, X1_REUSED, X1_LOADED, X1_SAVED, X1_REJECTED, X1_REFUND,
    X1_COUNT
};

enum X1Exit {
    X1_NEXT, X1_HIT, X1_RETRY, X1_WRAP, X1_MISS, X1_BRANCH
};

typedef struct {
    X1Key key;
    uint32_t length;
    uint8_t bytes[X1_CAPACITY];
} X1Block;

typedef struct {
    uint64_t counts[X1_COUNT];
    X1Block entries[16];
    const X1Block *current;
    unsigned next;
    bool profile;
} X1Context;

/* The reader accepts only a complete local record with an identical key. */
unsigned x1_read(const X1Key *, uint8_t *, uint64_t *);
void x1_write(const X1Key *, const uint8_t *, unsigned, uint64_t *);
#endif
