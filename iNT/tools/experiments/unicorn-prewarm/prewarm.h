// SPDX-License-Identifier: GPL-3.0-only
// For a quiescent x64 iOS engine, after installing the CPU model, hooks and
// budget. Only pass an ordinary, eagerly backed, read-only executable page.
// This opt-in probe retains frequencies, never pointers or translated bytes.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <unicorn/unicorn.h>

enum { PageBytes = 16384, Instructions = PageBytes / 4 };
typedef struct {
    uint8_t digest[32];
    uint32_t hits[Instructions];
} History;

typedef struct {
    uint64_t base;
    History history;
} Recorder;

static bool page_identity(uc_engine *uc, uint64_t base, uint8_t digest[32]) {
    uint32_t count = 0, page = 0;
    uc_mem_region *regions = NULL;
    if ((base & (PageBytes - 1)) || base > UINT64_MAX - PageBytes ||
        uc_ctl_get_page_size(uc, &page) || page != PageBytes ||
        uc_mem_regions(uc, &regions, &count)) return false;
    bool rx = false;
    for (uint32_t i = 0; i < count; ++i) {
        if (regions[i].begin <= base && regions[i].end >= base + PageBytes - 1 &&
            regions[i].perms == (UC_PROT_READ | UC_PROT_EXEC)) rx = true;
    }
    uc_free(regions);
    uint8_t bytes[PageBytes];
    if (!rx || uc_mem_read(uc, base, bytes, sizeof bytes)) return false;
    BCRYPT_ALG_HANDLE alg;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0)) return false;
    NTSTATUS status = BCryptHash(alg, NULL, 0, bytes, sizeof bytes, digest, 32);
    BCryptCloseAlgorithmProvider(alg, 0);
    return !status;
}

static void record_entry(uc_engine *uc, uint64_t pc, uint32_t size, void *context) {
    (void)uc;
    (void)size;
    Recorder *record = context;
    uint64_t offset = pc - record->base;
    if (offset < PageBytes && !(offset & 3)) {
        uint32_t *hits = &record->history.hits[offset / 4];
        if (*hits != UINT32_MAX) ++*hits;
    }
}

typedef struct { uint32_t offset, hits; } Candidate;
static int hotter_first(const void *left, const void *right) {
    const Candidate *a = left, *b = right;
    if (a->hits != b->hits) return a->hits > b->hits ? -1 : 1;
    return (int)a->offset - (int)b->offset;
}

// Missing or stale hints do not affect normal translation. Fixed-size page
// slots bound both the data read and the set of addresses we can request.
static unsigned prewarm(uc_engine *uc, uint64_t base, const char *path, unsigned limit) {
    if (!limit) return 0;
    FILE *in = fopen(path, "rb");
    if (!in) return 0;
    History h;
    bool complete = fread(&h, sizeof h, 1, in) == 1 && fgetc(in) == EOF && !ferror(in);
    fclose(in);
    uint8_t digest[32];
    if (!complete || !page_identity(uc, base, digest) || memcmp(digest, h.digest, 32)) return 0;
    Candidate list[Instructions];
    unsigned count = 0;
    for (unsigned i = 0; i < Instructions; ++i) {
        if (h.hits[i] > 1) list[count++] = (Candidate){i * 4, h.hits[i]};
    }
    qsort(list, count, sizeof *list, hotter_first);
    unsigned ready = 0;
    for (; ready < count && ready < limit; ++ready) {
        uint64_t pc = base + list[ready].offset;
        uc_tb tb = {0};
        if (uc_ctl_request_cache(uc, pc, &tb) || tb.pc != pc || !tb.size ||
            tb.size > PageBytes - list[ready].offset) break;
    }
    return ready;
}
