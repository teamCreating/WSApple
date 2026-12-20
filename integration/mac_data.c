// Freestanding Darwin arm64 application. No dyld or libSystem startup is required.
#include "../iNT/tests/guest/calls.h"

// The kernel starts LC_UNIXTHREAD with argc on top of the stack.
__asm__(".text\n"
        ".global _start\n"
        "_start:\n"
        "ldr x0, [sp]\n"
        "add x1, sp, #8\n"
        "bl probe\n"
        "mov x16, #1\n" // exit
        "svc #0x80\n");

enum { SYS_READ = 3, SYS_OPEN = 5, SYS_CLOSE = 6, SYS_SHARED_REGION_CHECK = 294 };
enum { O_RDONLY = 0, O_WRONLY = 1, O_CREAT = 0x200, O_EXCL = 0x800 };
enum { ENOENT = 2, EROFS = 30 };

static long open_file(const char *path, word flags) {
    return call(SYS_OPEN, (word)path, flags, 0600, 0, 0, 0);
}

static long close_file(long fd) {
    return call(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

int probe(int argc, const char **argv) {
    if (argc != 4) return 1;
    const char *cache = 0;
    if (call(SYS_SHARED_REGION_CHECK, (word)&cache, 0, 0, 0, 0, 0) || !cache) return 2;
    for (unsigned i = 0; i < sizeof("dyld_v1") - 1; ++i)
        if (cache[i] != "dyld_v1"[i]) return 3;

    const char *loader = "/usr/lib/dyld";
    long fd = open_file(loader, O_RDONLY);
    unsigned magic;
    if (fd < 0 || call(SYS_READ, fd, (word)&magic, sizeof magic, 0, 0, 0) != sizeof magic ||
        close_file(fd)) return 4;
    // A thin Mach-O or a big-endian universal binary as read on arm64.
    if (magic != 0xfeedfacf && magic != 0xbebafeca && magic != 0xbfbafeca) return 5;
    if (open_file(loader, O_WRONLY) != -EROFS) return 6;

    const char *path = argv[1], *marker = argv[3];
    if (argv[2][0] == 'w') {
        fd = open_file(path, O_WRONLY | O_CREAT | O_EXCL);
        if (fd < 0 || output(fd, marker, 1) != 1 || close_file(fd)) return 7;
    }
    // Reopen even on the initial write, before the temporary volume disappears.
    fd = open_file(path, O_RDONLY);
    if (!marker[0]) return fd == -ENOENT ? 0 : 8;
    char buffer[2];
    if (fd < 0 || call(SYS_READ, fd, (word)buffer, sizeof buffer, 0, 0, 0) != 1 ||
        buffer[0] != marker[0] || close_file(fd)) return 9;
    return 0;
}
