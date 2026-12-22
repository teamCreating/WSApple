#include "calls.h"

enum { page = 16384 };

// Mach VM flags from XNU vm_statistics.h. Keep the address in/out parameter
// off the mapping itself. A fixed request must never relocate it.
static long permanent(word task, word address, word size) {
    enum { vm_flags_permanent = 0x80, vm_flags_overwrite = 0x4000 };
    word target = address;
    long kr = call(-15, task, (word)&target, size, page - 1, vm_flags_permanent | vm_flags_overwrite, 3);
    return target == address ? kr : -1;
}

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)
// mach_vm_region (4816), VM_REGION_BASIC_INFO_64. A null object name
// still occupies a descriptor; the success reply has no RetCode word.
static unsigned reply_port, msg[29]; // 24C69 requests a 116-byte receive buffer.
static int region(word task, word query, unsigned flavor, unsigned count, unsigned ndr) {
    msg[0] = 0x1513; msg[1] = 48; msg[2] = (unsigned)task; msg[3] = reply_port;
    msg[4] = 0; msg[5] = 4816; msg[6] = 0; msg[7] = ndr;
    msg[8] = (unsigned)query; msg[9] = (unsigned)(query >> 32); msg[10] = flavor; msg[11] = count;
    if (call(-31, (word)msg, 3, 48, sizeof msg, reply_port, 0) ||
        msg[2] || msg[3] != reply_port || msg[4] || msg[5] != 4916) return -1;
    if (msg[0] == 0x1200 && msg[1] == 36 && !msg[6] && msg[7] == 1 && msg[8]) return (int)msg[8];
    if (msg[0] != 0x80001200u || msg[1] != 104 || msg[6] != 1 || msg[7] || msg[8] ||
        msg[9] != (17u << 16) || msg[10] || msg[11] != 1 || msg[16] != 9 ||
        msg[19] != 1 || msg[20] || msg[21] || msg[24] || msg[25]) return -1;
    return 0;
}

static word pair64(unsigned i) { return msg[i] | ((word)msg[i + 1] << 32); }

static int area(word task, word query, word base, word size, unsigned prot, unsigned max, word offset) {
    return !region(task, query, 9, 9, 1) && pair64(12) == base && pair64(14) == size &&
           msg[17] == prot && msg[18] == max && pair64(22) == offset;
}

static int vm_copy(word task, word src, word len, word dst, unsigned ndr) {
    unsigned request[] = {0x1513, 56, (unsigned)task, reply_port, 0, 4807, 0, ndr,
                          (unsigned)src, (unsigned)(src >> 32), (unsigned)len, (unsigned)(len >> 32),
                          (unsigned)dst, (unsigned)(dst >> 32)};
    if (call(-31, (word)request, 3, sizeof request, sizeof request, reply_port, 0) ||
        request[1] != 36 || request[5] != 4907) return -1;
    return (int)request[8];
}

static int test_region(word task) {
    word start = 0;
    CHECK(!call(-10, task, (word)&start, 4 * page, 1, 0, 0));
    word middle = start + page;
    volatile unsigned char *p = (volatile unsigned char *)start;
    p[0] = 7; p[1] = 11; p[2] = 13;
    CHECK(!vm_copy(task, start, 3, start + 1, 1));
    CHECK(p[1] == 7 && p[2] == 11 && p[3] == 13);
    CHECK(vm_copy(task, start, 1, start, 0) == -304);
    CHECK(vm_copy(task, ~(word)0, 2, start, 1) == 1);
    CHECK(vm_copy(task, start, (word)1 << 32, start, 1) == 6);
    CHECK(!vm_copy(task, 0, 0, 0, 1));
    CHECK(area(task, middle + 1, start, 4 * page, 3, 3, 0));
    CHECK(!region(task, start, 9, 10, 1));
    CHECK(region(task, start, 9, 8, 1) == 4 && region(task, start, 9, 11, 1) == 4);
    CHECK(region(task, start, 10, 9, 1) == 4 && region(task, start, 9, 9, 0) == -304);
    CHECK(region(task, ~(word)0, 9, 9, 1) == 1);
    CHECK(region(call(-29, 0, 0, 0, 0, 0, 0), start, 9, 9, 1) == -303);
    CHECK(!call(-14, task, middle, page, 0, 1, 0));
    CHECK(vm_copy(task, start, 2, middle - 1, 1) == 2 && !p[page - 1]);
    CHECK(area(task, middle, middle, page, 1, 3, page));
    CHECK(!call(-14, task, middle, page, 1, 1, 0));
    CHECK(area(task, middle, middle, page, 1, 1, page));
    CHECK(!call(-12, task, middle, page, 0, 0, 0));
    CHECK(area(task, middle + 7, middle + page, 2 * page, 3, 3, 2 * page));
    CHECK(!call(-10, task, (word)&middle, page, 0, 0, 0));
    CHECK(area(task, middle, middle, page, 3, 3, 0));
    CHECK(!call(-12, task, start, 4 * page, 0, 0, 0));
    return 0;
}

static int test_permanent(word task, word base) {
    // The synthetic cache contains an R header, two RW pages, one RX
    // page and two more RW pages followed by a hole.
    word data = base + page, code = data + 2 * page, tail = code + page;
    volatile unsigned char *marker = (volatile unsigned char *)tail;
    CHECK(marker[0] == 'a');
    marker[0] = 'A';
    CHECK(permanent(task, tail, 3 * page) > 0);
    CHECK(marker[0] == 'A' && marker[page] == 'b');
    marker[page] = 'B';
    CHECK(permanent(task, base, page) == 2);
    CHECK(permanent(task, code, page) == 2);
    CHECK(*(volatile char *)base == 'd' && *(volatile char *)code == 'x');

    // Replace a dirty resident page and an untouched non-zero page.
    volatile word *words = (volatile word *)data;
    CHECK(words[0] != 0);
    words[0] = 17;
    CHECK(permanent(task, data, 2 * page) == 0);
    CHECK(area(task, data + page, data, 2 * page, 3, 3, 0));
    for (word i = 0; i < 2 * page / sizeof(word); ++i) CHECK(words[i] == 0);
    words[0] = 31;
    words[page / sizeof(word)] = 47;
    CHECK(permanent(task, data, page) == 2);
    CHECK(permanent(task, data + page, page) == 2);
    CHECK(words[0] == 31 && words[page / sizeof(word)] == 47);

    // Lowering max protection also revokes current write access. Neither
    // VM_PROT_COPY nor an explicit max change can restore that access.
    CHECK(call(-14, task, data, page, 1, 1, 0) == 0);
    CHECK(call(294, data, 0, 0, 0, 0, 0) == -14);
    CHECK(call(-14, task, data, page, 0, 0x13, 0) == 2);
    CHECK(call(-14, task, data, page, 1, 3, 0) == 2);
    CHECK(words[0] == 31);
    words[page / sizeof(word)] = 61;
    CHECK(words[page / sizeof(word)] == 61);

    // XNU keeps permanent ranges reserved even when deallocation revokes
    // all access. Check the reservation without reading the revoked page.
    if (!call(-12, task, data + page, page, 0, 0, 0)) {
        CHECK(call(294, data + page, 0, 0, 0, 0, 0) == -14);
        CHECK(call(-14, task, data + page, page, 0, 1, 0) == 2);
    }
    CHECK(permanent(task, data + page, page) == 2);
    CHECK(words[0] == 31 && marker[0] == 'A' && marker[page] == 'B');
    return 0;
}

int main(int argc, char **argv) {
    const word copyRW = 0x13;
    word base = 0;
    if (call(294, (word)&base, 0, 0, 0, 0, 0) || !base) return 1;
    word task = call(-28, 0, 0, 0, 0, 0, 0);
    reply_port = call(-26, 0, 0, 0, 0, 0, 0);
    CHECK(reply_port);
    int error = test_region(task);
    if (error) return error;
    if (argc > 1 && argv[1][0] == 'p') return test_permanent(task, base);
    word first = base + page, end = base + *(volatile word *)(base + 0xe8);
    volatile word *resident = (volatile word *)first;
    volatile char *last = (volatile char *)(end - page);
    // Mix a resident page with a much larger range of pages yet to fault in.
    if (end - first <= (256ul << 20) || *resident) return 2;
    // The sparse segment starts at a 64-bit file offset. Its cold pages
    // must participate in the query without consuming the residency budget.
    const word offset = 1ul << 32;
    CHECK(area(task, end - 1, first, end - first, 1, 3, offset));
    if (call(-14, task, first, end - first, 0, copyRW, 0)) return 3;
    *resident = 42;
    if (*last != 'l') return 4;
    *last = 'L';
    if (*resident != 42 || *last != 'L') return 5;

    // Map adjacent virtual pages in reverse order, with a third slot
    // between them. A syscall copyout must respect both pages after
    // repeated and mixed permission changes.
    word boundary = base + 256 * page;
    volatile unsigned *pair = (volatile unsigned *)boundary;
    pair[0] = 17;
    *(volatile word *)(boundary + page) = 23;
    pair[-1] = 19;
    CHECK(call(-14, task, boundary, page, 0, 1, 0) == 0);
    CHECK(call(-14, task, boundary, page, 0, 1, 0) == 0);
    CHECK(call(294, boundary - 4, 0, 0, 0, 0, 0) == -14);
    CHECK(pair[-1] == 19 && pair[0] == 17);
    // The first page already has write access. The second must regain it.
    CHECK(call(-14, task, boundary - page, 2 * page, 0, copyRW, 0) == 0);
    CHECK(call(294, boundary - 4, 0, 0, 0, 0, 0) == 0);
    CHECK(pair[-1] == (unsigned)base && pair[0] == (unsigned)(base >> 32));
    CHECK(*(volatile word *)(boundary + page) == 23 && *resident == 42);

    // Regranting write access must fail both before and after the read.
    // shared_region_check_np also tries a real copyout, returning EFAULT.
    word limited = end - 3 * page;
    CHECK(call(-14, task, limited, page, 0, 1, 0) == 0);
    // Unchanged current rights must not mask a lower maximum.
    if (call(-14, task, limited, page, 1, 1, 0)) return 6;
    CHECK(call(-14, task, limited, page, 1, 1, 0) == 0);
    CHECK(area(task, limited, limited, page, 1, 1, offset + limited - first));
    CHECK(area(task, end - 1, limited + page, 2 * page, 3, 3, offset + limited + page - first));
    for (int pass = 0; pass < 2; ++pass) {
        if (call(-14, task, limited, page, 0, copyRW, 0) != 2) return 7;
        if (call(294, limited, 0, 0, 0, 0, 0) != -14) return 8;
        if (*(volatile word *)limited) return 9;
    }

    // A trailing hole must leave both a cold page and a resident page writable.
    word cold = end - 2 * page;
    if (call(-14, task, cold, 3 * page, 0, 1, 0) != 1) return 10;
    *(volatile word *)cold = 73;
    *last = '!';
    if (*(volatile word *)cold != 73 || *last != '!') return 11;
    return 0;
}
