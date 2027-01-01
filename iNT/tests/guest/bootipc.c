#include "calls.h"

static int same(const char *left, const char *right) {
    while (*left && *left == *right) { ++left; ++right; }
    return *left == *right;
}

static unsigned bootstrap(unsigned task, unsigned reply) {
    unsigned m[32] = {0x1513, 36, task, reply, 0, 3409, 0, 1, 4};
    if (call(-31, (word)m, 3, 36, sizeof m, reply, 0) ||
        m[5] != 3509 || m[6] != 1 || m[9] != (17u << 16)) return ~0u;
    return m[7];
}

static int set_bootstrap(unsigned task, unsigned reply, unsigned port) {
    unsigned m[32] = {0x80001513, 52, task, reply, 0, 3410, 1, port, 0, 19u << 16, 0, 1, 4};
    return !call(-31, (word)m, 3, 52, sizeof m, reply, 0) && m[5] == 3510 && !m[8];
}

static int set_registered(unsigned task, unsigned reply, unsigned port) {
    unsigned m[32] = {0x80001513, 64, task, reply, 0, 3403, 3,
                      port, 0, 19u << 16, 0, 0, 19u << 16, 0, 0, 19u << 16};
    return !call(-31, (word)m, 3, 64, sizeof m, reply, 0) && m[5] == 3503 && !m[8];
}

static unsigned registered(unsigned task, unsigned reply) {
    unsigned m[32] = {0x1513, 24, task, reply, 0, 3404};
    if (call(-31, (word)m, 3, 24, sizeof m, reply, 0) || m[5] != 3504 ||
        m[1] != 64 || m[6] != 3 || m[9] != (17u << 16) || m[10] || m[13]) return ~0u;
    return m[7];
}

enum { audit_trailer = 3u << 24, reader_bytes = 2 * 16384, last_word = reader_bytes / sizeof(unsigned) - 1 };
enum { icon_pass = 4, icon_bytes = 0xc70, reader_passes = icon_pass + 1 };

static volatile unsigned *map_shared(unsigned task, unsigned reply, unsigned entry, unsigned length) {
    unsigned map[32] = {0x80001513,100,task,reply,0,4811,1,entry,0,19u<<16,0,1,
                        0,0,length,0,0x3fff,0,1,0,0,0,3,3,2};
    if (call(-31, (word)map, 3, 100, sizeof map, reply, 0) || map[1] != 44 || map[8]) return 0;
    return (volatile unsigned*)(map[9] | ((word)map[10] << 32));
}

static volatile unsigned *map_queue(unsigned task, unsigned reply, unsigned entry) {
    return map_shared(task, reply, entry, reader_bytes);
}

static int boot_audit(const unsigned *message, unsigned pid, unsigned uid, unsigned gid) {
    if (message[1] != 28) return 0;
    const unsigned *trailer = message + 28 / sizeof(unsigned);
    return trailer[0] == 0 && trailer[1] == 52 &&
           trailer[3] == uid && trailer[4] == gid && trailer[5] == ~0u &&
           trailer[6] == uid && trailer[7] == gid && trailer[8] == uid && trailer[9] == gid &&
           trailer[10] == pid && !trailer[11] && trailer[12];
}

// The test queue uses ordinary words and a dedicated, one-slot callback.
static int queue_message(const unsigned *m, unsigned port, unsigned id, unsigned size,
                         unsigned pid, unsigned version) {
    const unsigned *t = m + size / sizeof(unsigned);
    return m[1] == size && m[3] == port && m[5] == id && !t[0] && t[1] == 52 &&
           t[10] == pid && !t[11] && t[12] == version;
}

static int queue_receive(unsigned m[32], unsigned port, unsigned id, unsigned size,
                         unsigned pid, unsigned version) {
    return !call(-31, (word)m, audit_trailer | 0x102, 0, 32 * sizeof(unsigned), port, 3000) &&
           queue_message(m, port, id, size, pid, version);
}

enum { partial_file_bytes = 16384 + 0xc73 };

static int check_file_reader(const volatile unsigned *pixels, unsigned child, unsigned expected) {
    if (pixels[0] != expected) return 0;
    if (child == 2) return pixels[last_word] == ~expected;
    const volatile unsigned char *bytes = (const volatile unsigned char*)pixels;
    if (bytes[partial_file_bytes - 1] != 'T') return 0;
    for (unsigned i = partial_file_bytes; i < reader_bytes; ++i)
        if (bytes[i]) return 0;
    return 1;
}

// Child 2 exports a prefix of a larger mapping. Child 3 ends partway through
// page two and keeps only the complete first page mapped for writable updates.
static int send_file_reader(unsigned task, unsigned reply, unsigned target, unsigned pid) {
    const word path = (word)(pid == 2 ? "/var/layer-a" : "/var/layer-b");
    const unsigned size = pid == 2 ? 3 * 16384 : partial_file_bytes;
    long writer = call(5, path, 0xa02, 0600, 0, 0, 0);
    if (writer < 0 || call(201, writer, size, 0, 0, 0, 0)) return 172;
    if (pid != 2 && call(154, writer, (word)"T", 1, size - 1, 0, 0) != 1) return 172;
    long reader = call(5, path, 0, 0, 0, 0, 0);
    if (reader < 0) return 173;
    long source = call(197, 0, size, 1, 0x40001, reader, 0);
    long edit = call(197, 0, pid == 2 ? size : 16384, 3, 0x40001, writer, 0);
    if (source <= 0 || source % 16384 || edit <= 0 || call(6, reader, 0, 0, 0, 0, 0) ||
        call(6, writer, 0, 0, 0, 0, 0)) return 174;
    volatile unsigned *pixels = (volatile unsigned*)edit;
    pixels[0] = pid;
    if (pid == 2) pixels[last_word] = ~pid;
    unsigned make[32] = {0x80001513,68,task,reply,0,4817,1,0,0,19u<<16,0,1,
                         pid == 2 ? reader_bytes - 1 : size,0,(unsigned)source,(unsigned)(source >> 32),0x500001};
    if (call(-31, (word)make, 3, 68, sizeof make, reply, 0) || make[1] != 56 || !make[7] ||
        make[12] != reader_bytes || make[13] || call(73, source, size, 0, 0, 0, 0)) return 175;
    unsigned offer[32] = {0x80001513,40,target,reply,0,794,1,make[7],0,19u<<16};
    if (call(-31, (word)offer, 0x103, 40, sizeof offer, reply, 3000) || offer[5] != 795 ||
        call(-18, task, make[7], 0, 0, 0, 0)) return 176;
    pixels[0] = pid + 1;
    if (pid == 2) pixels[last_word] = ~(pid + 1);
    unsigned written[32] = {0x1513,24,target,reply,0,796};
    if (call(-31, (word)written, 0x103, 24, sizeof written, reply, 3000) || written[5] != 797)
        return 177;
    return 0;
}

static int receive_file_reader(unsigned task, unsigned reply, unsigned port, unsigned child,
                               unsigned version, const volatile unsigned **result) {
    unsigned request[32];
    if (!queue_receive(request, port, 794, 40, child, version) || !request[2] ||
        request[6] != 1 || !request[7] || request[9] != (17u<<16)) return 178;
    // The imported right cannot export a second file lease. Failure must
    // leave the send-once reply right available for the acknowledgement.
    unsigned forward[] = {0x80000012,40,request[2],0,0,798,1,request[7],0,19u<<16};
    if (call(-31, (word)forward, 1, sizeof forward, 0, 0, 0) != 0x1000000c) return 179;
    for (unsigned pass = 0; pass < 3; ++pass) {
        unsigned map[32] = {0x80001513,100,task,reply,0,4811,1,request[7],0,19u<<16,0,1,
                            0,0,reader_bytes,0,0,0,0x33100001,0,0,0,1,1,2};
        if (pass == 0) map[23] = 3;
        if (pass == 1) map[14]++; // The third file page is outside the entry.
        if (call(-31, (word)map, 3, 100, sizeof map, reply, 0)) return 180;
        if (pass < 2) {
            if (map[1] != 36 || map[8] != (pass ? 4 : 17)) return 181;
            continue;
        }
        if (map[1] != 44 || map[8]) return 182;
        word address = map[9] | ((word)map[10] << 32);
        if (!address || address % 16384 || call(74, address, reader_bytes, 3, 0, 0, 0) != -13 ||
            call(74, address + 16384, 16384, 3, 0, 0, 0) != -13)
            return 183;
        unsigned char states[2];
        if (call(78, address, reader_bytes, (word)states, 0, 0, 0) ||
            (states[0] & 0x81) != 1 || (states[1] & 0x81) != 1) return 188;
        *result = (const volatile unsigned*)address;
    }
    const volatile unsigned *pixels = *result;
    unsigned ready[] = {18,24,request[2],0,0,795};
    if (call(-18, task, request[7], 0, 0, 0, 0) || !check_file_reader(pixels, child, child) ||
        call(-31, (word)ready, 1, sizeof ready, 0, 0, 0)) return 184;
    if (!queue_receive(request, port, 796, 24, child, version) || !request[2] ||
        !check_file_reader(pixels, child, child + 1)) return 185;
    unsigned done[] = {18,24,request[2],0,0,797};
    return call(-31, (word)done, 1, sizeof done, 0, 0, 0) ? 186 : 0;
}

static int audited_status(unsigned pid, const unsigned token[8], int expected) {
    unsigned status = 0;
    return call(170, pid, 0, (word)&status, sizeof status, (word)token, 0) == expected &&
        status == (expected ? 0 : 0x24000003);
}

enum { dirty_track = 1, dirty_set = 2, dirty_get = 3 };
static long dirty_control(unsigned pid, unsigned operation, unsigned value) {
    return call(336, 8, pid, operation, value, 0, 0);
}

static long memory_status(unsigned pid, unsigned *state) {
    struct { unsigned pid; int priority; word user_data; int limit; unsigned state; } info;
    long result = call(440, 1, pid, 0, (word)&info, sizeof info, 0);
    if (result == sizeof info) {
        if (info.pid != pid) return -22;
        *state = info.state;
    }
    return result;
}

static int check_dirty_lifecycle(unsigned pid, int after_exec) {
    unsigned state;
    unsigned idle = pid == 3 ? 2 : 0;
    if (memory_status(pid, &state) != -1) return 0;
    if (dirty_control(1, dirty_get, 0) != -3) return 0;
    if (after_exec) {
        return dirty_control(pid, dirty_get, 0) == (5 | idle) &&
            !dirty_control(pid, dirty_set, 0) && dirty_control(pid, dirty_set, 0) == -37 &&
            dirty_control(pid, dirty_get, 0) == (1 | idle);
    }
    return !dirty_control(pid, dirty_get, 0) && dirty_control(pid, dirty_set, 1) == -22 &&
        !dirty_control(pid, dirty_track, 0) && dirty_control(pid, dirty_track, 2) == -22 &&
        dirty_control(pid, dirty_track, 5) == -22 && dirty_control(pid, dirty_track, 23) == -22 &&
        dirty_control(pid, dirty_track, 0x80) == -45 &&
        !dirty_control(pid, dirty_get, 0) && !dirty_control(pid, dirty_track, 1) &&
        !dirty_control(pid, dirty_track, 1) && dirty_control(pid, dirty_get, 0) == 1 &&
        (!idle || (!dirty_control(pid, dirty_track, 3) && !dirty_control(pid, dirty_track, 7) &&
                   dirty_control(pid, dirty_get, 0) == 3 && !dirty_control(pid, 4, 4) &&
                   !dirty_control(pid, dirty_track, 19) && dirty_control(pid, dirty_get, 0) == 3)) &&
        !dirty_control(pid, dirty_set, 1) && dirty_control(pid, dirty_set, 1) == -37 &&
        dirty_control(pid, dirty_get, 0) == (5 | idle);
}

enum { child_uid = 501, child_gid = 20, advisory_group = 80 };
struct posix_credentials {
    unsigned flags, uid, gid, count, groups[16], gmuid;
    char login[256];
};
_Static_assert(sizeof(struct posix_credentials) == 340, "Darwin POSIX credentials ABI");

static long spawn_boot_child(unsigned *pid, word *desc, const volatile void *argv) {
    return call(244, (word)pid, (word)"/sbin/boot-ipc-child", (word)desc, (word)argv, 0, 0);
}

static long replace_boot_child(const char *mode, int setexec) {
    const char *volatile argv[] = {"boot-ipc-child", mode, 0};
    if (!setexec)
        return call(59, (word)"/sbin/boot-ipc-child", (word)argv, 0, 0, 0, 0);
    static unsigned attr[64] = {0x40}; // POSIX_SPAWN_SETEXEC
    static word desc[18];
    desc[0] = sizeof attr;
    desc[1] = (word)attr;
    return spawn_boot_child(0, desc, argv);
}

static void prepare_credentials(word *desc, word *attr, struct posix_credentials *cred, word size) {
    desc[0] = size;
    desc[1] = (word)attr;
    desc[12] = sizeof *cred;
    desc[13] = (word)cred;
    attr[size / sizeof(word) - 3] = (word)cred;
}

static int check_child_credentials(unsigned pid) {
    unsigned audit[8], after[8];
    if (!task_audit_token(audit) || audit[0] != ~0u || audit[1] != child_uid || audit[2] != child_gid ||
        audit[3] != child_uid || audit[4] != child_gid || audit[5] != pid || audit[6] || !audit[7]) return 20;
    if (call(24, 0, 0, 0, 0, 0, 0) != child_uid || call(25, 0, 0, 0, 0, 0, 0) != child_uid ||
        call(47, 0, 0, 0, 0, 0, 0) != child_gid || call(43, 0, 0, 0, 0, 0, 0) != child_gid ||
        call(81, 0, 0, 0, 0, 0, 0) != pid || call(310, 0, 0, 0, 0, 0, 0) != pid) return 20;
    unsigned groups[3] = {0, 0, 99};
    if (call(79, 0, 0, 0, 0, 0, 0) != 2 || call(79, 1, (word)groups, 0, 0, 0, 0) != -22 ||
        call(79, 2, 1, 0, 0, 0, 0) != -14 || call(79, 3, (word)groups, 0, 0, 0, 0) != 2 ||
        groups[0] != child_gid || groups[1] != advisory_group || groups[2] != 99) return 21;
    char login[16];
    if (call(49, (word)login, sizeof login, 0, 0, 0, 0) || !same(login, "boot-audit") ||
        call(23, 0, 0, 0, 0, 0, 0) != -1 || call(181, 0, 0, 0, 0, 0, 0) != -1 ||
        call(80, 2, (word)groups, 0, 0, 0, 0) != -1) return 22;
    if (!task_audit_token(after)) return 22;
    for (unsigned i = 0; i < 8; ++i) if (audit[i] != after[i]) return 22;

    static word attr[32], desc[18];
    static struct posix_credentials cred = {.flags = 0x30000};
    prepare_credentials(desc, attr, &cred, sizeof attr);
    unsigned denied = 0;
    char *argv[] = {"boot-ipc-child", 0};
    return spawn_boot_child(&denied, desc, argv) == -1 && !denied ? 0 : 23;
}

enum { persona_id = 7301, persona_type = 2 };
struct persona_info {
    unsigned version, id, type, gid, count, groups[16], gmuid;
    char name[256];
    unsigned uid;
};
struct spawn_persona {
    unsigned id, flags, uid, gid, count, groups[16], gmuid;
};
_Static_assert(sizeof(struct persona_info) == 348, "Darwin kpersona_info v2");
_Static_assert(sizeof(struct spawn_persona) == 88, "Darwin persona spawn extension");

static long persona(unsigned op, struct persona_info *info, unsigned *ids, word *count) {
    return call(494, op, 0, (word)info, (word)ids, (word)count, 0);
}

static int persona_child(unsigned pid) {
    static struct persona_info answer = {.version = 2};
    unsigned id = 0, token[8];
    word count = 1;
    if (persona(4, 0, &id, &count) || id != persona_id ||
        !task_audit_token(token) || token[5] != pid || token[1] != child_uid || token[2] != child_gid ||
        persona(1, &answer, &id, &count) != -1 || persona(9, &answer, &id, &count) != -1) return 110;
    count = 8;
    if (persona(10, &answer, token, &count) || answer.id != persona_id || answer.type != persona_type ||
        answer.uid != child_uid || !same(answer.name, "fixture-mobile")) return 111;
    unsigned groups[2];
    if (call(79, 2, (word)groups, 0, 0, 0, 0) != 2 ||
        groups[0] != child_gid || groups[1] != advisory_group) return 112;
    unsigned char hash[21] = {[20] = 0xa5};
    if (call(170, pid, 5, (word)hash, 19, (word)token, 0) != -22 ||
        call(170, pid, 5, (word)hash, 21, (word)token, 0) != -22 ||
        call(170, pid, 5, (word)hash, 20, (word)token, 0) || hash[20] != 0xa5 ||
        output(1, hash, 20) != 20) return 122;
    ++token[7];
    if (persona(10, &answer, token, &count) != -1 ||
        call(170, pid, 5, (word)hash, 20, (word)token, 0) != -3) return 123;
    return 37;
}

static int persona_parent(const char *mode) {
    static struct persona_info create = {.version = 2, .id = persona_id, .type = persona_type,
                                         .name = "fixture-mobile", .uid = child_uid};
    static struct persona_info filter = {.version = 2, .id = ~0u, .type = persona_type};
    static struct persona_info answer = {.version = 2};
    static struct spawn_persona launch = {persona_id, 0x70000, child_uid, child_gid, 2,
                                           {child_gid, advisory_group}, ~0u - 100u};
    static word attr[32], desc[18];
    const char *volatile argv[3];
    argv[0] = "boot-ipc-child";
    argv[1] = "persona";
    argv[2] = 0;
    desc[0] = sizeof attr;
    desc[1] = (word)attr;
    desc[10] = sizeof launch; // extensions[3], four pointers from the end of the attribute block.
    desc[11] = attr[28] = (word)&launch;
    unsigned child = 0, status, id = 0;
    word count = 1;
    if (same(mode, "BOOT_PERSONA=unverified") || same(mode, "BOOT_PERSONA=no-entitlement"))
        return persona(1, &create, &id, &count) == -1 && persona(9, &filter, &id, &count) == -1 &&
               spawn_boot_child(&child, desc, argv) == -1 && !child && !id ? 0 : 113;
    if (persona(9, &filter, &id, &count) != -3 || count) return 114;
    count = 1;
    if (persona(1, &create, &id, &count) || id != persona_id || create.id != id ||
        persona(1, &create, &id, &count) != -17) return 115;
    count = id = 0;
    if (persona(9, &filter, 0, &count) || count != 1 || persona(9, &filter, &id, &count) ||
        id != persona_id || persona(5, &answer, &id, &count) || answer.id != id ||
        answer.type != persona_type || answer.uid != child_uid || !same(answer.name, "fixture-mobile")) return 116;
    if (same(mode, "BOOT_PERSONA=untrusted-child"))
        return spawn_boot_child(&child, desc, argv) == -13 && !child ? 0 : 117;
    attr[28] = 0;
    if (spawn_boot_child(&child, desc, argv) != -22 || child) return 118;
    attr[28] = (word)&launch;
    ++launch.id;
    if (spawn_boot_child(&child, desc, argv) != -3 || child) return 119;
    launch.id = id;
    if (spawn_boot_child(&child, desc, argv) || !child || call(7, child, (word)&status, 0, 0, 0, 0) != child ||
        status != (37 << 8)) return 120;
    // launchd can supply both extensions. The IDs must agree, while the
    // persona supplies the supplementary group missing from the POSIX block.
    static struct posix_credentials cred = {.flags = 0x30000, .uid = child_uid + 1, .gid = child_gid};
    prepare_credentials(desc, attr, &cred, sizeof attr);
    child = 0;
    if (spawn_boot_child(&child, desc, argv) != -1 || child) return 124;
    cred.uid = child_uid;
    ++cred.gid;
    if (spawn_boot_child(&child, desc, argv) != -1 || child) return 125;
    cred.gid = child_gid;
    if (spawn_boot_child(&child, desc, argv) || !child || call(7, child, (word)&status, 0, 0, 0, 0) != child ||
        status != (37 << 8)) return 126;
    return output(1, "persona OK\n", 11) == 11 ? 0 : 121;
}

enum { darwin_role = 6, ui_focal = 1 };

static int foreground_child(int after_exec) {
    unsigned pid = call(20, 0, 0, 0, 0, 0, 0);
    if (call(100, darwin_role, pid, 0, 0, 0, 0) != ui_focal) return 40;

    word registration[7] = {56, 0, 0, 64, 16};
    const unsigned interactive_qos = 0x20ff;
    if (call(366, (word)foreground_child, (word)foreground_child, 16384,
             (word)registration, sizeof registration, 0) < 0 ||
        registration[2] != interactive_qos) return 41;
    unsigned self = call(-27, 0, 0, 0, 0, 0, 0);
    if (call(478, 0x20, self, 0, 0, 0, 0) != interactive_qos) return 42;
    if (after_exec) return 37;

    char *volatile argv[3];
    argv[0] = "boot-ipc-child";
    argv[1] = "foreground-exec";
    argv[2] = 0;
    return call(59, (word)"/sbin/boot-ipc-child", (word)argv, 0, 0, 0, 0) < 0 ? 43 : 44;
}

static int foreground_parent(const char *mode) {
    static word attr[32] = {0x80, [4] = 0x100ul << 32, [11] = ui_focal}, desc[18];
    desc[0] = sizeof attr;
    desc[1] = (word)attr;
    char *volatile argv[3];
    argv[0] = "boot-ipc-child";
    argv[1] = "foreground";
    argv[2] = 0;
    unsigned child = 0, status;
    if (same(mode, "BOOT_FOREGROUND=unverified"))
        return spawn_boot_child(&child, desc, argv) == -1 && !child ? 0 : 45;
    if (same(mode, "BOOT_FOREGROUND=untrusted-child"))
        return spawn_boot_child(&child, desc, argv) == -13 && !child ? 0 : 46;

    attr[11] = 0x20000000000ul | ui_focal; // Unimplemented thread threshold.
    if (spawn_boot_child(&child, desc, argv) != -45 || child) return 47;
    attr[11] = 0x80; // Unknown role.
    if (spawn_boot_child(&child, desc, argv) != -45 || child) return 48;
    attr[11] = ui_focal;
    attr[8] = 0x8000; // Requires actual Jetsam accounting.
    if (spawn_boot_child(&child, desc, argv) != -45 || child) return 49;
    attr[8] = 0;
    static char conclave[128] = "test";
    attr[31] = (word)conclave;
    desc[16] = sizeof conclave;
    desc[17] = (word)conclave;
    if (spawn_boot_child(&child, desc, argv) != -45 || child) return 50;
    attr[31] = desc[16] = desc[17] = 0;

    for (unsigned expected = 2; expected <= 3; ++expected) {
        if (expected == 3) {
            desc[0] = 248; // Published XNU layout. Let the APP_DEFAULT role default.
            attr[11] = 0;
        }
        if (spawn_boot_child(&child, desc, argv) || child != expected) return 51;
        if (call(100, darwin_role, child, 0, 0, 0, 0) != ui_focal ||
            call(100, darwin_role, 0, 0, 0, 0, 0)) return 52;
        if (call(37, child, 19, 0, 0, 0, 0) ||
            call(7, child, (word)&status, 0, 0, 0, 0) != child) return 53;
        if (status != (37 << 8)) return status >> 8 ? status >> 8 : 54;
        if (call(100, darwin_role, child, 0, 0, 0, 0) != -3) return 55;
    }
    static const char success[] = "foreground policy OK\n";
    return output(1, success, sizeof success - 1) == sizeof success - 1 ? 0 : 56;
}

static int port_limit_child(unsigned task, int limited) {
    unsigned pid = call(20, 0, 0, 0, 0, 0, 0);
    if (dirty_control(pid, dirty_get, 0) ||
        (limited && (dirty_control(pid, dirty_track, 1) || dirty_control(pid, dirty_set, 1)))) return 66;
    unsigned port;
    for (unsigned i = 0; i < 12; ++i) {
        // Failed copyout never adds an entry, and a destroyed receive name
        // frees its space even after the task has allocated many names.
        if (call(-16, task, 1, 1, 0, 0, 0) != 1 ||
            call(-16, task, 1, (word)&port, 0, 0, 0) ||
            call(-25, task, port, 0, 0, 0, 0)) return 66;
    }
    unsigned first = 0;
    for (unsigned i = 0; i <= 4096; ++i) {
        port = ~0u;
        long result = call(-16, task, 1, (word)&port, 0, 0, 0);
        if (limited && (result || i == 16)) return 67; // The hard policy must have killed us.
        if (!result && port != ~0u) {
            if (!i) first = port;
            continue;
        }
        if (result != 6 || i < 32 || port != ~0u ||
            call(-16, task, 1, (word)&port, 0, 0, 0) != 6 || port != ~0u) return 68;
        if (call(-25, task, first, 0, 0, 0, 0) ||
            call(-16, task, 1, (word)&port, 0, 0, 0) || port == ~0u || port == first) return 69;
        return 37;
    }
    return 70;
}

static int port_limit_parent(const char *mode) {
    static unsigned attr[64] = {[0x88 / sizeof(unsigned)] = 6};
    word desc[18] = {sizeof attr, (word)attr};
    char *volatile argv[3];
    argv[0] = "boot-ipc-child";
    argv[1] = "port-limited";
    argv[2] = 0;
    unsigned child = 0, status;
    if (same(mode, "BOOT_PORT_LIMIT=unverified"))
        return spawn_boot_child(&child, desc, argv) == -1 && !child ? 0 : 71;
    if (same(mode, "BOOT_PORT_LIMIT=untrusted-child"))
        return spawn_boot_child(&child, desc, argv) == -13 && !child ? 0 : 72;

    attr[0x84 / sizeof(unsigned)] = 3; // Soft notification is unsupported.
    if (spawn_boot_child(&child, desc, argv) != -45 || child) return 73;
    attr[0x84 / sizeof(unsigned)] = 0;
    if (spawn_boot_child(&child, desc, argv) || child != 2 ||
        call(7, child, (word)&status, 0, 0, 0, 0) != child || status != 9 ||
        dirty_control(child, dirty_get, 0) != -3) return 74;
    argv[1] = "port-default";
    if (spawn_boot_child(&child, 0, argv) || child != 3 ||
        call(7, child, (word)&status, 0, 0, 0, 0) != child || status != (37 << 8)) return 75;
    static const char success[] = "port hard limit OK\n";
    return output(1, success, sizeof success - 1) == sizeof success - 1 ? 0 : 76;
}

int main(int argc, char **args, char **env) {
    const unsigned task = call(-28, 0, 0, 0, 0, 0, 0);
    const unsigned reply = call(-26, 0, 0, 0, 0, 0, 0);
    const unsigned pid = call(20, 0, 0, 0, 0, 0, 0);
    if (pid > 1 && argc == 2) {
        if (same(args[1], "persona")) return persona_child(pid);
        if (same(args[1], "foreground")) return foreground_child(0);
        if (same(args[1], "foreground-exec")) return foreground_child(1);
        if (same(args[1], "port-limited")) return port_limit_child(task, 1);
        if (same(args[1], "port-default")) return port_limit_child(task, 0);
    }
    const char *mode = env[0] ? env[0] : "";
    if (pid == 1 && (same(mode, "BOOT_PERSONA=accepted") || same(mode, "BOOT_PERSONA=unverified") ||
                     same(mode, "BOOT_PERSONA=untrusted-child") || same(mode, "BOOT_PERSONA=no-entitlement")))
        return persona_parent(mode);
    if (pid == 1 && (same(mode, "BOOT_FOREGROUND=accepted") || same(mode, "BOOT_FOREGROUND=unverified") ||
                     same(mode, "BOOT_FOREGROUND=untrusted-child"))) return foreground_parent(mode);
    if (pid == 1 && (same(mode, "BOOT_PORT_LIMIT=accepted") || same(mode, "BOOT_PORT_LIMIT=unverified") ||
                     same(mode, "BOOT_PORT_LIMIT=untrusted-child"))) return port_limit_parent(mode);
    unsigned current = bootstrap(task, reply);
    if (current == ~0u) return 1;
    word key = (word)"/boot-ipc";
    long fd = call(266, key, pid == 1 ? 0xa02 : 0, 0644, 0, 0, 0);
    if (fd < 0 || (pid == 1 && call(201, fd, 4 + 37, 0, 0, 0, 0))) return 28;
    long view = call(197, 0, 16384, pid == 1 ? 3 : 1, 1, fd, 0);
    if (view <= 0 || call(6, fd, 0, 0, 0, 0, 0)) return 30;
    volatile unsigned *shared = (volatile unsigned*)view;
    if (pid > 1 && *shared != pid) return 31;
    char uuid[37];
    word length = sizeof uuid;
    const char keyName[] = "kern.bootsessionuuid";
    if (call(274, (word)keyName, sizeof keyName - 1, (word)uuid, (word)&length, 0, 0) ||
        length != sizeof uuid || uuid[36] || uuid[14] != '4' || uuid[8] != '-' || uuid[23] != '-' ||
        call(274, (word)keyName, sizeof keyName - 1, 0, 0, (word)uuid, sizeof uuid) != -1) return 93;
    volatile char *bootUUID = (volatile char*)(shared + 1);
    for (unsigned i = 0; i < sizeof uuid; ++i) {
        if (pid == 1) bootUUID[i] = uuid[i];
        else if (bootUUID[i] != uuid[i]) return 94;
    }
    if (pid > 1) {
        const char *child_mode = argc == 2 ? args[1] : "";
        if (same(child_mode, "bootstrap-detached")) return !current && !registered(task, reply) ? 37 : 81;
        int after_credentials_exec = same(child_mode, "credentials-exec");
        int after_registered_exec = same(child_mode, "bootstrap-executed-registered");
        int after_bootstrap_exec = after_registered_exec || same(child_mode, "bootstrap-executed");
        int after_exec = after_credentials_exec || after_bootstrap_exec;
        int use_credentials = after_credentials_exec || same(child_mode, "credentials");
        int paired = same(child_mode, "registered-pair");
        unsigned secondary = paired ? current : 0;
        int via_slot = use_credentials || after_registered_exec || paired || same(child_mode, "registered");
        if (use_credentials) {
            int error = check_child_credentials(pid);
            if (error) return error;
            if (!check_dirty_lifecycle(pid, after_exec)) return 77;
            long dir = call(5, (word)"/private/var/owner", 0, 0, 0, 0, 0);
            unsigned info[36];
            word restricted = (word)"/private/var/restricted";
            word shared_name = (word)"/private/var/group-readable";
            char byte;
            long group_file = call(5, shared_name, 0, 0, 0, 0, 0);
            if (group_file < 0 || call(3, group_file, (word)&byte, 1, 0, 0, 0) != 1 || byte != 'x' ||
                call(6, group_file, 0, 0, 0, 0, 0) || call(33, shared_name, 4, 0, 0, 0, 0) ||
                call(33, shared_name, 2, 0, 0, 0, 0) != -13 || call(5, shared_name, 0x401, 0, 0, 0, 0) != -13 ||
                call(216, shared_name, 0x702, 4, 0, 0660, 0) != -13 ||
                call(5, (word)"/var/other-group", 0, 0, 0, 0, 0) != -13) return 126;
            if (call(136, (word)"/Library/Keychains", 0700, 0, 0, 0, 0) != -13 ||
                call(136, (word)"/var/keychains", 0700, 0, 0, 0, 0) != -13 ||
                call(5, (word)"/private/var/KEYCHA~1/test", 0, 0, 0, 0, 0) != -13) return 125;
            if (call(5, restricted, 0, 0, 0, 0, 0) != -13 ||
                call(5, restricted, 0x401, 0, 0, 0, 0) != -13 ||
                call(216, restricted, 0x701, -1, 0, 0600, 0) != -13 ||
                call(33, restricted, 4, 0, 0, 0, 0) != -13 ||
                call(338, restricted, (word)info, 0, 0, 0, 0) ||
                (info[1] & 0777) != 0600 || info[4]) return 122;
            // The creator gets the requested O_RDWR descriptor. Future opens
            // must observe the stored 0200, including after truncation or exec.
            word private_file = (word)"/private/var/write-only";
            if (!after_exec) {
                long file = call(216, private_file, 0x702, 4, 0, 0x4e8080, 0);
                if (file < 0 || call(339, file, (word)info, 0, 0, 0, 0) || (info[1] & 0777) != 0200 ||
                    info[4] != child_uid || call(3, file, (word)info, 1, 0, 0, 0) ||
                    call(6, file, 0, 0, 0, 0, 0)) return 123;
            }
            long writer = call(216, private_file, 0x701, 4, 0, 0644, 0);
            if (writer < 0 || call(339, writer, (word)info, 0, 0, 0, 0) || (info[1] & 0777) != 0200 ||
                call(6, writer, 0, 0, 0, 0, 0) || call(5, private_file, 0, 0, 0, 0, 0) != -13 ||
                call(216, private_file, 0x702, 4, 0, 0600, 0) != -13 ||
                (after_exec && call(10, private_file, 0, 0, 0, 0, 0))) return 124;
            if (dir < 0 || call(16, (word)"/var/owner", 0, -1, 0, 0, 0) != -1 ||
                call(16, (word)"/var/owner", -1, 0, 0, 0, 0) != -1 ||
                call(123, dir, 0, -1, 0, 0, 0) != -1 ||
                call(123, dir, -1, 0, 0, 0, 0) != -1 || call(339, dir, (word)info, 0, 0, 0, 0) ||
                info[4] != child_uid || info[5] != (after_exec ? advisory_group : 501) ||
                call(16, (word)"/var/owner", -1, advisory_group, 0, 0, 0) ||
                call(339, dir, (word)info, 0, 0, 0, 0) ||
                info[4] != child_uid || info[5] != advisory_group ||
                call(123, dir, -1, advisory_group, 0, 0, 0) || call(6, dir, 0, 0, 0, 0, 0)) return 97;
        }
        if (via_slot) {
            if (!!current != paired) return 12;
            current = registered(task, reply);
            if (paired && secondary == current) return 89;
        } else if (registered(task, reply)) return 13;
        unsigned type = 0;
        if (!current || call(-76, task, current, (word)&type, 0, 0, 0) || type != (1u << 16) ||
            call(39, 0, 0, 0, 0, 0, 0) != 1) return 2;
        // A process ID in the Mach body must never select the sender.
        unsigned request[32] = {0x1513, 28, current, reply, 0, after_exec ? 782u : 780u, 1};
        if (call(-31, (word)request, audit_trailer | 0x103, 28, sizeof request, reply, 3000) ||
            request[5] != 781 || request[6] != pid + 80) return 3;
        if (!boot_audit(request, 1, 0, 0)) return 18;
        if (use_credentials && !audited_status(1, request + 12, -3)) return 57;
        if (use_credentials && !after_exec) {
            char *volatile argv[3];
            argv[0] = "boot-ipc-child";
            argv[1] = "credentials-exec";
            argv[2] = 0;
            if (call(59, (word)"/sbin/missing", (word)argv, 0, 0, 0, 0) != -2) return 58;
            call(59, (word)"/sbin/boot-ipc-child", (word)argv, 0, 0, 0, 0);
            return 59;
        }
        if (same(child_mode, "bootstrap-exec")) {
            const char *volatile argv[] = {"boot-ipc-child", "bootstrap-executed", 0};
            if (call(59, (word)"/sbin/missing", (word)argv, 0, 0, 0, 0) != -2 ||
                bootstrap(task, reply) != current) return 82;
            unsigned local = 0;
            if (call(-16, task, 1, (word)&local, 0, 0, 0) ||
                call(-21, task, local, local, 20, 0, 0) || !set_bootstrap(task, reply, local)) return 83;
            if (replace_boot_child("bootstrap-executed", pid == 3) != -45 ||
                bootstrap(task, reply) != local || !set_bootstrap(task, reply, current)) return 84;
            if (pid == 3) {
                const char *next = "bootstrap-executed-registered";
                if (!set_registered(task, reply, current) || replace_boot_child(next, 1) != -45 ||
                    !set_bootstrap(task, reply, 0) || registered(task, reply) != current) return 88;
                replace_boot_child(next, 1);
            } else replace_boot_child("bootstrap-executed", 0);
            return 85;
        }
        if (after_bootstrap_exec) {
            int cleared = after_registered_exec ? set_registered(task, reply, 0) : set_bootstrap(task, reply, 0);
            if (!cleared || bootstrap(task, reply) || registered(task, reply)) return 86;
            // Keep the visible send reference live. The new image must still
            // start with an empty task slot and no inherited connection.
            replace_boot_child("bootstrap-detached", 0);
            return 87;
        }
        if (same(child_mode, "file-reader")) {
            int error = send_file_reader(task, reply, current, pid);
            if (error) return error;
        } else if (!use_credentials) {
            word base = 0;
            if (call(-10, task, (word)&base, reader_bytes, 3, 0, 0)) return 21;
            long data = call(197, 0, 3 * 16384, 3, 0x41002, -1, 0);
            long icon = call(197, 0, 16384, 3, 0x41001, 0x49000000, 0);
            if (data <= 0 || icon <= 0) return 127;
            // Only read-only data-address entries accept a displacement.
            // Writable data-address shares still require an aligned base.
            static const struct { unsigned offset, permission; } invalid[] = {
                {0, 0x400001}, {1, 0x400001}, {1, 0x400041}, {0, 0x400043}, {1, 0x500003},
                {1, 0x500043}
            };
            for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
                word start = data + invalid[i].offset;
                unsigned bad[32] = {0x80001513,68,task,reply,0,4817,1,0,0,19u<<16,0,1,
                                    7,0,(unsigned)start,(unsigned)(start >> 32),invalid[i].permission};
                if (call(-31, (word)bad, 3, 68, sizeof bad, reply, 0) || bad[1] != 36 || bad[8] != 4)
                    return 128;
            }
            // Drop the first entry right before registering the same pages again.
            // With both slots populated, both entries use the bootstrap port.
            for (unsigned pass = 0; pass < reader_passes; ++pass) {
                word start = pass < 2 ? base : (word)data;
                unsigned length = pass < 2 ? reader_bytes : 7;
                unsigned permission = pass < 2 ? 0x400001 : (pid == 2 ? 0x500001 : 0x500041);
                if (pass == icon_pass) {
                    start = (word)icon;
                    length = icon_bytes;
                    permission = 0x400041;
                }
                unsigned make[32] = {0x80001513,68,task,reply,0,4817,1,0,0,19u<<16,0,1,
                                     length,0,(unsigned)start,(unsigned)(start >> 32),permission};
                if (call(-31, (word)make, 3, 68, sizeof make, reply, 0) || make[1] != 56 ||
                    make[12] != (pass < 2 ? reader_bytes : 16384) || make[13]) return 22;
                unsigned send[32] = {0x80001513,40,paired ? secondary : current,reply,0,784,1,make[7],0,19u<<16};
                if (call(-31, (word)send, 0x103, 40, sizeof send, reply, 3000) || send[5] != 783 ||
                    call(-18, task, make[7], 0, 0, 0, 0)) return 23;
                // Both mappings must observe writes after the second acknowledgement.
                ((volatile unsigned*)start)[0] = pid + pass;
                if (pass < 2) ((volatile unsigned*)base)[last_word] = ~(pid + pass);
                else if (pass == icon_pass) {
                    ((volatile unsigned char*)icon)[icon_bytes - 1] = pid;
                    ((volatile unsigned char*)icon)[16383] = pid + 1;
                } else ((volatile unsigned char*)data)[6] = pid + pass;
            }
            // Neither half may borrow the transport address of the full region.
            for (unsigned half = 0; half < 2; ++half) {
                word start = base + half * (reader_bytes / 2);
                unsigned part[32] = {0x80001513,68,task,reply,0,4817,1,0,0,19u<<16,0,1,
                                     reader_bytes / 2,0,(unsigned)start,(unsigned)(start >> 32),0x400001};
                if (call(-31, (word)part, 3, 68, sizeof part, reply, 0) || part[1] != 56) return 95;
                unsigned send[] = {0x80000013,40,paired ? secondary : current,0,0,785,1,part[7],0,19u<<16};
                if (call(-31, (word)send, 1, sizeof send, 0, 0, 0) != 0x1000000c ||
                    call(-18, task, part[7], 0, 0, 0, 0)) return 96;
            }
            // QuartzCore shares an aligned, non-page-sized data range. The
            // rounded tail must also be writable before any page is promoted.
            word pixels = data + 16384;
            // The second child uses QuartzCore's anonymous purgeable allocation.
            if (pid == 3) {
                pixels = 0;
                if (call(-10, task, (word)&pixels, reader_bytes, 0x33000003, 0, 0)) return 157;
            }
            if (call(-14, task, pixels + 16384, 16384, 0, 1, 0)) return 148;
            for (unsigned pass = 0; pass < 3; ++pass) {
                unsigned make[32] = {0x80001513,68,task,reply,0,4817,1,0,0,19u<<16,0,1,
                                     16388,0,(unsigned)pixels,(unsigned)(pixels >> 32),pass == 2 ? 0x500043 : 0x500003};
                if (call(-31, (word)make, 3, 68, sizeof make, reply, 0)) return 149;
                if (!pass) {
                    if (make[1] != 36 || make[8] != 2 ||
                        call(-14, task, pixels + 16384, 16384, 0, 3, 0)) return 150;
                    continue;
                }
                if (make[1] != 56 || make[12] != reader_bytes || make[13]) return 151;
                unsigned send[32] = {0x80001513,40,paired ? secondary : current,reply,0,789,1,make[7],0,19u<<16};
                if (call(-31, (word)send, 0x103, 40, sizeof send, reply, 3000) || send[5] != 790 ||
                    call(-18, task, make[7], 0, 0, 0, 0) ||
                    ((volatile unsigned*)pixels)[4096] != pid + pass) return 152;
                ((volatile unsigned*)pixels)[0] = pid + pass;
                if (pid == 3 && pass == 1) {
                    unsigned mode = 2;
                    if (call(-11, task, pixels, 0, (word)&mode, 0, 0) || mode ||
                        call(-11, task, pixels, 0, (word)&mode, 0, 0) || mode != 2) return 158;
                }
            }
            // libxpc uses a VM_MEMORY_XPC page, audiomxd uses a 64 KiB
            // MAP_SHARED range. Both must stay coherent on re-export.
            unsigned length = pid == 2 ? 16384 : 65536;
            word audio = 0;
            if (pid == 2) {
                if (call(-10, task, (word)&audio, length, 0x5e000001, 0, 0)) return 188;
            } else {
                long addr = call(197, 0, length, 3, 0x41001, -1, 0);
                if (addr <= 0) return 188;
                audio = addr;
            }
            volatile unsigned *samples = (volatile unsigned *)audio;
            for (unsigned pass = 0; pass < 2; ++pass) {
                samples[0] = pid + pass;
                unsigned make[32] = {0x80001513,68,task,reply,0,4817,1,0,0,19u<<16,0,1,
                                     length,0,(unsigned)audio,(unsigned)(audio >> 32),0x400043};
                if (call(-31, (word)make, 3, 68, sizeof make, reply, 0) ||
                    make[1] != 56 || make[12] != length || make[13]) return 189;
                unsigned send[32] = {0x80001513,40,paired ? secondary : current,reply,0,801,1,make[7],0,19u<<16};
                if (call(-31, (word)send, 0x103, 40, sizeof send, reply, 3000) || send[5] != 802 ||
                    call(-18, task, make[7], 0, 0, 0, 0) || samples[length / 4 - 1] != ~(pid + pass)) return 190;
            }
            // Retain the data address across re-export, including a range
            // which crosses the page boundary only because of the offset.
            word buffer = 0;
            unsigned displacement = pid == 2 ? 32 : 1;
            if (call(-10, task, (word)&buffer, reader_bytes, 1, 0, 0)) return 159;
            volatile unsigned char *bytes = (volatile unsigned char*)buffer;
            bytes[0] = 42;
            bytes[displacement] = pid;
            bytes[displacement + 16383] = pid + 1;
            for (unsigned pass = 0; pass < 2; ++pass) {
                word start = buffer + displacement;
                unsigned make[32] = {0x80001513,68,task,reply,0,4817,1,0,0,19u<<16,0,1,
                                     16384,0,(unsigned)start,(unsigned)(start >> 32),0x500001};
                if (call(-31, (word)make, 3, 68, sizeof make, reply, 0) || make[1] != 56 ||
                    make[12] != reader_bytes - displacement || make[13]) return 160;
                unsigned send[32] = {0x80001513,40,paired ? secondary : current,reply,0,791,1,make[7],0,19u<<16};
                if (call(-31, (word)send, 0x103, 40, sizeof send, reply, 3000) || send[5] != 792 ||
                    call(-18, task, make[7], 0, 0, 0, 0)) return 161;
                bytes[displacement] += 1;
            }
            // Reusing an outgoing section must not reuse its old data offset.
            word shifted = buffer + displacement + 1;
            unsigned different[32] = {0x80001513,68,task,reply,0,4817,1,0,0,19u<<16,0,1,
                                      16384,0,(unsigned)shifted,(unsigned)(shifted >> 32),0x500001};
            if (call(-31, (word)different, 3, 68, sizeof different, reply, 0) ||
                different[1] != 56 || different[12] != reader_bytes - displacement - 1) return 170;
            unsigned mismatch[] = {0x80000013,40,paired ? secondary : current,0,0,793,1,different[7],0,19u<<16};
            if (call(-31, (word)mismatch, 1, sizeof mismatch, 0, 0, 0) != 0x1000000c ||
                call(-18, task, different[7], 0, 0, 0, 0)) return 171;
            // IOHIDEventQueue's producer and consumer both update cursors.
            unsigned queue[32] = {0x80001513,68,task,reply,0,4817,1,0,0,19u<<16,0,1,
                                  reader_bytes,0,0,0,0x60003};
            if (call(-31, (word)queue, 3, 68, sizeof queue, reply, 0) || queue[1] != 56 ||
                queue[12] != reader_bytes || queue[13]) return 131;
            volatile unsigned *ring = map_queue(task, reply, queue[7]);
            if (!ring || ring[0] || ring[last_word]) return 132;
            ring[0] = 16384;
            ring[last_word] = pid;
            // Offer the producer's control port. The consumer supplies its own
            // notification right in a 70015-shaped request for the memory entry.
            unsigned control = call(-26, 0, 0, 0, 0, 0, 0), target = paired ? secondary : current;
            unsigned offer[] = {0x80000013,40,target,0,0,786,1,control,0,20u<<16};
            unsigned parent_version = request[19]; // Initial 781 audit trailer.
            if (!control || call(-31, (word)offer, 1, sizeof offer, 0, 0, 0) ||
                !queue_receive(request, control, 70015, 52, 1, parent_version) || !request[2] ||
                request[6] != 1 || !request[7] || request[9] != (17u<<16) ||
                request[10] || request[11] != 1 || request[12]) return 138;
            unsigned ping[] = {19,24,request[7],0,0,0};
            unsigned entry[] = {0x80000012,40,request[2],0,0,70115,1,queue[7],0,19u<<16};
            unsigned mode = 0;
            if (call(-31, (word)entry, 1, sizeof entry, 0, 0, 0) ||
                !queue_receive(request, control, 70016, 24, 1, parent_version) ||
                call(-11, task, (word)ring, 1, (word)&mode, 0, 0) || mode != 1 ||
                call(-18, task, queue[7], 0, 0, 0, 0)) return 133;
            for (unsigned i = 0; i < 2; ++i) {
                ring[3 + 2 * i] = 4;
                ring[4 + 2 * i] = pid + i;
                ring[2] = 8 * (i + 1);
                // Send the barrier only after both zero-timeout attempts. The
                // consumer cannot drain the callback between the two sends.
                unsigned barrier[32] = {0x1513,24,target,reply,0,788};
                if (call(-31, (word)ping, 0x11, sizeof ping, 0, 0, 0) ||
                    call(-31, (word)ping, 0x11, sizeof ping, 0, 0, 0) != 0x10000004 ||
                    call(-31, (word)barrier, audit_trailer | 0x103, 24, sizeof barrier, reply, 3000) ||
                    !queue_message(barrier, reply, 787, 24, 1, parent_version) ||
                    ring[1] != 8 * (i + 1)) return 139;
            }
            if (call(-31, (word)ping, 0x11, sizeof ping, 0, 0, 0) != 0x10000003 ||
                call(-18, task, ping[2], 0, 0, 0, 0) || call(-25, task, control, 0, 0, 0, 0)) return 140;
            ring[7] = 4;
            ring[8] = pid + 2;
            ring[2] = 24;
        }
        if (paired && (call(-18, task, secondary, 0, 0, 0, 0) ||
            !set_bootstrap(task, reply, 0) || bootstrap(task, reply))) return 90;
        if (call(-18, task, current, 0, 0, 0, 0)) return 4;
        if (via_slot) {
            if (!set_registered(task, reply, 0) || registered(task, reply)) return 14;
        } else if (!set_bootstrap(task, reply, 0) || bootstrap(task, reply)) return 4;
        return 37;
    }

    int use_credentials = same(mode, "BOOT_CREDENTIALS=accepted");
    int use_bootstrap_exec = same(mode, "BOOT_BOOTSTRAP_EXEC=1");
    int use_file = same(mode, "BOOT_FILE_READER=1");
    int deny_parent = same(mode, "BOOT_CREDENTIALS=unverified");
    int deny_child = same(mode, "BOOT_CREDENTIALS=untrusted-child");
    int use_registered = use_credentials || same(mode, "BOOT_REGISTERED=1");
    static word attr[32] = {0x400}, desc[18]; // POSIX_SPAWN_SETSID
    static struct posix_credentials cred = {0xf0000, child_uid, child_gid, 2,
                                     {child_gid, advisory_group}, ~0u - 100u, "boot-audit"};
    prepare_credentials(desc, attr, &cred, sizeof attr);
    char *argv[] = {"boot-ipc-child", use_credentials ? "credentials" : use_registered ? "registered" :
                                    use_bootstrap_exec ? "bootstrap-exec" : use_file ? "file-reader" : 0, 0};
    if (deny_parent || deny_child) {
        unsigned child = 0;
        long expected = deny_parent ? -1 : -13;
        return spawn_boot_child(&child, desc, argv) == expected && !child ? 0 : 24;
    }
    if (use_credentials) {
        unsigned denied = 0;
        attr[29] = 0;
        if (spawn_boot_child(&denied, desc, argv) != -22 || denied) return 25;
        attr[29] = (word)&cred;
        desc[12]--;
        if (spawn_boot_child(&denied, desc, argv) != -34 || denied) return 26;
        desc[12]++;
        cred.uid = 0;
        if (spawn_boot_child(&denied, desc, argv) != -1 || denied) return 27;
        cred.uid = child_uid;
        cred.gmuid = ~0u;
        if (spawn_boot_child(&denied, desc, argv) != -45 || denied) return 33;
        cred.gmuid = child_uid;
        if (spawn_boot_child(&denied, desc, argv) != -45 || denied) return 34;
        cred.gmuid = ~0u - 100u;
        cred.groups[1] = 0;
        if (spawn_boot_child(&denied, desc, argv) != -22 || denied) return 28;
        cred.groups[1] = advisory_group;
        cred.flags |= 1;
        if (spawn_boot_child(&denied, desc, argv) != -45 || denied) return 29;
        cred.flags &= ~1u;
        attr[8] = 0x8000; // Resource flags remain unsupported.
        if (spawn_boot_child(&denied, desc, argv) != -45 || denied) return 30;
        attr[8] = 0;
        static char conclave[128] = "test";
        attr[31] = (word)conclave;
        desc[16] = sizeof conclave;
        desc[17] = (word)conclave;
        if (spawn_boot_child(&denied, desc, argv) != -45 || denied) return 31;
        attr[31] = desc[16] = desc[17] = 0;
    }

    unsigned receive;
    if (current || registered(task, reply)) return 5;
    if (use_registered) {
        // Guarded, strict, immovable receive right. Only the send right crosses tasks.
        unsigned opts[4] = {0xb3, 128, 0, 0};
        if (call(-24, task, (word)opts, 42, (word)&receive, 0, 0) ||
            !set_registered(task, reply, receive)) return 15;
    } else if (call(-16, task, 1, (word)&receive, 0, 0, 0) ||
               call(-21, task, receive, receive, 20, 0, 0) || !set_bootstrap(task, reply, receive)) return 5;
    if (call(-18, task, receive, 0, 0, 0, 0)) return 5;
    for (unsigned expected = 2; expected < 4; ++expected) {
        *shared = expected;
        unsigned child = 0, status;
        if (use_credentials && expected == 3) {
            attr[29] = 0;
            prepare_credentials(desc, attr, &cred, 248); // Published XNU layout.
        }
        unsigned secondary = 0;
        if (expected == 3 && use_registered && !use_credentials) {
            if (call(-16, task, 1, (word)&secondary, 0, 0, 0) ||
                call(-21, task, secondary, secondary, 20, 0, 0) || !set_bootstrap(task, reply, secondary) ||
                call(-18, task, secondary, 0, 0, 0, 0)) return 91;
            argv[1] = "registered-pair";
        }
        if (use_credentials) {
            if (expected == 2 && call(136, (word)"/var/owner", 0755, 0, 0, 0, 0)) return 98;
            word restricted = (word)"/var/restricted";
            if (expected == 2) {
                for (unsigned i = 0; i < 2; ++i) {
                    word path = (word)(i ? "/var/other-group" : "/var/group-readable");
                    unsigned stat[36];
                    long writer = call(216, path, 0xa02, 4, 0, 0660, 0);
                    if (writer < 0 || call(339, writer, (word)stat, 0, 0, 0, 0) || (stat[1] & 0777) != 0640 ||
                        call(123, writer, -1, i ? 777 : advisory_group, 0, 0, 0) ||
                        output(writer, "x", 1) != 1 || call(6, writer, 0, 0, 0, 0, 0)) return 127;
                }
                long file = call(216, (word)"/var/staging", 0x701, 0xffffffffu, 0, 0600, 0);
                if (file < 0 || output(file, "ok", 2) != 2 || call(6, file, 0, 0, 0, 0, 0) ||
                    call(128, (word)"/var/staging", restricted, 0, 0, 0, 0)) return 123;
            } else {
                char buf[2];
                long file = call(5, restricted, 0x201, 0644, 0, 0, 0);
                if (file < 0 || call(6, file, 0, 0, 0, 0, 0)) return 124;
                file = call(5, restricted, 0, 0, 0, 0, 0);
                if (file < 0 || call(3, file, (word)buf, 2, 0, 0, 0) != 2 || buf[0] != 'o' ||
                    buf[1] != 'k' || call(6, file, 0, 0, 0, 0, 0)) return 125;
            }
            long dir = call(5, (word)"/var/owner", 0, 0, 0, 0, 0);
            if (dir < 0 || call(123, dir, child_uid, 501, 0, 0, 0) || call(6, dir, 0, 0, 0, 0, 0)) return 99;
        }
        if (spawn_boot_child(&child, use_credentials ? desc : 0, argv) || child != expected) return 6;
        if (use_credentials && (call(24, 0, 0, 0, 0, 0, 0) || call(47, 0, 0, 0, 0, 0, 0))) return 32;
        unsigned request[32] = {0};
        if (call(-31, (word)request, audit_trailer | 0x102, 0, sizeof request, receive, 3000) ||
            request[2] == 0 || request[3] != receive || request[5] != 780 || request[6] != 1) return 7;
        if (!boot_audit(request, child, use_credentials ? child_uid : 0,
                        use_credentials ? child_gid : 0)) return 19;
        unsigned old_version = request[19];
        unsigned old_token[8];
        if (use_credentials) {
            for (unsigned i = 0; i < 8; ++i) old_token[i] = request[12 + i];
            if (!audited_status(child, old_token, 0)) return 60;
            unsigned state;
            unsigned idle = child == 3 ? 2 : 0;
            if (memory_status(child, &state) != 24 || state != (8 | 0x20 | 0x80 | (idle ? 0x10 : 0))) return 87;
            if (dirty_control(child, dirty_get, 0) != (5 | idle) || dirty_control(child, dirty_set, 0) != -45 ||
                dirty_control(child, dirty_get, 0) != (5 | idle)) return 78;
            char identity[128], ordinary[128];
            if (call(170, child, 11, (word)identity, sizeof identity, (word)old_token, 0) ||
                call(169, child, 11, (word)ordinary, sizeof ordinary, 0, 0) ||
                !identity[8] || !same(identity + 8, ordinary + 8)) return 61;
        }
        unsigned response[] = {18, 28, request[2], 0, 0, 781, child + 80};
        if (call(-31, (word)response, 1, 28, 0, 0, 0) ||
            !call(-31, (word)response, 1, 28, 0, 0, 0)) return 8;
        if (use_credentials || use_bootstrap_exec) {
            if (call(-31, (word)request, audit_trailer | 0x102, 0, sizeof request, receive, 3000) ||
                request[2] == 0 || request[3] != receive || request[5] != 782 || request[6] != 1 ||
                !boot_audit(request, child, use_credentials ? child_uid : 0,
                            use_credentials ? child_gid : 0) || request[19] <= old_version) return 62;
            if (use_credentials && (!audited_status(child, old_token, -3) ||
                !audited_status(child, request + 12, 0))) return 63;
            if (use_credentials) {
                unsigned state;
                if (dirty_control(child, dirty_get, 0) != (child == 3 ? 3 : 1) ||
                    memory_status(child, &state) != 24 || state != (child == 3 ? 0x18u : 8u))
                    return 79;
            }
            response[2] = request[2];
            if (call(-31, (word)response, 1, 28, 0, 0, 0)) return 64;
        }
        const volatile unsigned *alias[reader_passes] = {0};
        volatile unsigned *pixels[2] = {0};
        const volatile unsigned char *displaced[2] = {0};
        volatile unsigned *consumer = 0;
        const volatile unsigned *file_view = 0;
        if (use_file) {
            int error = receive_file_reader(task, reply, receive, child, old_version, &file_view);
            if (error) return error;
        } else if (!use_credentials && !use_bootstrap_exec) {
            unsigned target = secondary ? secondary : receive;
            for (unsigned pass = 0; pass < reader_passes; ++pass) {
                if (call(-31, (word)request, audit_trailer | 0x102, 0, sizeof request, target, 3000) ||
                    request[3] != target || request[5] != 784 || request[1] != 40 ||
                    request[20] != child || request[22] != old_version) return 24;
                unsigned map[32] = {0x80001513,100,task,reply,0,4811,1,request[7],0,19u<<16,0,1,
                                    0,0,reader_bytes,0,0,0,1,0,0,0,1,1,1};
                if (pass >= 2) {
                    map[14] = pass == icon_pass ? icon_bytes : 7;
                    if (pass != icon_pass) map[18] = 0x33100001;
                    map[24] = 2;
                    unsigned denied[32];
                    for (unsigned i = 0; i < 25; ++i) denied[i] = map[i];
                    denied[23] = 3;
                    if (call(-31, (word)denied, 3, 100, sizeof denied, reply, 0) ||
                        denied[1] != 36 || denied[8] != 17) return 129;
                    if (pass == icon_pass) {
                        for (unsigned i = 0; i < 25; ++i) denied[i] = map[i];
                        denied[14] = 16385;
                        if (call(-31, (word)denied, 3, 100, sizeof denied, reply, 0) ||
                            denied[1] != 36 || denied[8] != 4) return 146;
                    }
                }
                if (call(-31, (word)map, 3, 100, sizeof map, reply, 0) || map[1] != 44 || map[8] ||
                    call(-18, task, request[7], 0, 0, 0, 0)) return 25;
                alias[pass] = (const volatile unsigned*)(map[9] | ((word)map[10] << 32));
                unsigned ready[] = {18,24,request[2],0,0,783};
                if (!alias[pass] || alias[pass][0] != (pass & 1 ? child + pass - 1 : 0) ||
                    (pass < 2 && alias[pass][last_word] != (pass ? ~child : 0)) ||
                    call(-31, (word)ready, 1, 24, 0, 0, 0)) return 26;
            }
            for (unsigned i = 0; i < 2; ++i) {
                if (!queue_receive(request, target, 789, 40, child, old_version) ||
                    request[6] != 1 || !request[7] || request[9] != (17u<<16)) return 153;
                pixels[i] = map_queue(task, reply, request[7]);
                unsigned expected = i && child != 3 ? child + 1 : 0;
                unsigned mode = 0;
                if (!pixels[i] || pixels[i][0] != expected || pixels[i][4096] != expected ||
                    (i && (pixels[0][0] != expected || pixels[0][4096] != expected)) ||
                    call(-11, task, (word)pixels[i], 1, (word)&mode, 0, 0) != 4 ||
                    call(-18, task, request[7], 0, 0, 0, 0)) return 154;
                pixels[i][4096] = child + i + 1;
                unsigned ready[] = {18,24,request[2],0,0,790};
                if (call(-31, (word)ready, 1, 24, 0, 0, 0)) return 155;
            }
            volatile unsigned *first_audio = 0;
            for (unsigned pass = 0; pass < 2; ++pass) {
                if (!queue_receive(request, target, 801, 40, child, old_version) ||
                    request[6] != 1 || !request[7] || request[9] != (17u<<16)) return 191;
                unsigned length = child == 2 ? 16384 : 65536;
                volatile unsigned *audio = map_shared(task, reply, request[7], length);
                if (!audio || audio[0] != child + pass || (pass && first_audio[0] != audio[0]) ||
                    call(-18, task, request[7], 0, 0, 0, 0)) return 192;
                if (!pass) first_audio = audio;
                audio[length / 4 - 1] = ~(child + pass);
                unsigned ready[] = {18,24,request[2],0,0,802};
                if (call(-31, (word)ready, 1, 24, 0, 0, 0)) return 193;
            }
            unsigned displacement = child == 2 ? 32 : 1;
            for (unsigned i = 0; i < 2; ++i) {
                if (!queue_receive(request, target, 791, 40, child, old_version) ||
                    request[6] != 1 || !request[7] || request[9] != (17u<<16)) return 162;
                for (unsigned pass = 0; pass < 4; ++pass) {
                    unsigned map[32] = {0x80001513,100,task,reply,0,4811,1,request[7],0,19u<<16,0,1,
                                        0,0,16384,0,0,0,0x33100001,0,0,0,1,1,2};
                    if (pass == 0) map[23] = 3;
                    if (pass == 1) map[14] = reader_bytes - displacement + 1;
                    if (pass == 2) map[18] = 1;
                    if (call(-31, (word)map, 3, 100, sizeof map, reply, 0)) return 163;
                    if (pass < 2) {
                        if (map[1] != 36 || map[8] != (pass ? 4 : 17)) return 164;
                        continue;
                    }
                    if (map[1] != 44 || map[8]) return 165;
                    word addr = map[9] | ((word)map[10] << 32);
                    const volatile unsigned char *view = (const volatile unsigned char*)addr;
                    if (pass == 2) {
                        if (addr % 16384 || view[0] != 42 || view[displacement] != child + i) return 166;
                    } else {
                        if (addr % 16384 != displacement || view[0] != child + i || view[16383] != child + 1)
                            return 167;
                        displaced[i] = view;
                    }
                }
                unsigned ready[] = {18,24,request[2],0,0,792};
                if (call(-18, task, request[7], 0, 0, 0, 0) ||
                    call(-31, (word)ready, 1, 24, 0, 0, 0)) return 168;
            }
            if (!queue_receive(request, target, 786, 40, child, old_version) ||
                request[6] != 1 || !request[7] || request[9] != (17u<<16)) return 134;
            unsigned control = request[7], wake, opts[4] = {2, 1};
            if (call(-24, task, (word)opts, 0, (word)&wake, 0, 0)) return 141;
            unsigned bind[32] = {0x80001513,52,control,reply,0,70015,1,wake,0,20u<<16,0,1,0};
            if (call(-31, (word)bind, audit_trailer | 0x103, 52, sizeof bind, reply, 3000) ||
                !queue_message(bind, reply, 70115, 40, child, old_version) ||
                bind[6] != 1 || !bind[7] || bind[9] != (17u<<16)) return 142;
            consumer = map_queue(task, reply, bind[7]);
            if (!consumer || consumer[0] != 16384 || consumer[1] || consumer[2] ||
                consumer[last_word] != child || call(-18, task, bind[7], 0, 0, 0, 0)) return 135;
            unsigned ready[] = {19,24,control,0,0,70016}, mode = 1;
            if (call(-11, task, (word)consumer, 0, (word)&mode, 0, 0) || mode ||
                call(-31, (word)ready, 1, sizeof ready, 0, 0, 0) ||
                call(-18, task, control, 0, 0, 0, 0)) return 136;
            for (unsigned i = 0; i < 2; ++i) {
                if (!queue_receive(request, target, 788, 24, child, old_version) || !request[2]) return 143;
                unsigned ack[] = {18,24,request[2],0,0,787};
                if (!queue_receive(request, wake, 0, 24, child, old_version) ||
                    request[0] != (17u << 8) || request[2] || request[4] ||
                    call(-31, (word)request, 0x102, 0, sizeof request, wake, 0) != 0x10004003 ||
                    consumer[1] != 8 * i || consumer[2] != 8 * (i + 1) ||
                    consumer[3 + 2 * i] != 4 || consumer[4 + 2 * i] != child + i) return 144;
                consumer[1] = 8 * (i + 1);
                if ((i && call(-25, task, wake, 0, 0, 0, 0)) ||
                    call(-31, (word)ack, 1, sizeof ack, 0, 0, 0)) return 145;
            }
        }
        if (call(7, child, (word)&status, 0, 0, 0, 0) != child ||
            status != (37 << 8) || call(7, child, (word)&status, 1, 0, 0, 0) != -10) return 9;
        if (file_view && (!check_file_reader(file_view, child, child + 1) ||
            call(73, (word)file_view, reader_bytes, 0, 0, 0, 0))) return 187;
        if (consumer) {
            unsigned mode = 2;
            if (consumer[1] != 16 || consumer[2] != 24 || consumer[8] != child + 2 ||
                call(-11, task, (word)consumer, 0, (word)&mode, 0, 0) || mode != 1 ||
                consumer[0] || consumer[1] || consumer[2] || consumer[8] || consumer[last_word]) return 137;
        }
        for (unsigned i = 0; i < 2; ++i)
            if (alias[i] && (alias[i][0] != child + 1 || alias[i][last_word] != ~(child + 1))) return 27;
        for (unsigned i = 2; i < 4; ++i)
            if (alias[i] && (alias[i][0] != child + 3 || ((const volatile unsigned char*)alias[i])[6] != child + 3))
                return 130;
        for (unsigned i = 0; i < 2; ++i)
            if (pixels[i] && (pixels[i][0] != child + 2 || pixels[i][4096] != child + 2)) return 156;
        for (unsigned i = 0; i < 2; ++i)
            if (displaced[i] && displaced[i][0] != child + 2) return 169;
        const volatile unsigned char *icon = (const volatile unsigned char*)alias[icon_pass];
        if (icon && (alias[icon_pass][0] != child + icon_pass || icon[icon_bytes - 1] != child ||
                     icon[16383] != child + 1)) return 147;
        if (secondary && (!set_bootstrap(task, reply, 0) || bootstrap(task, reply))) return 92;
        unsigned info[36];
        if (use_credentials && (call(338, (word)"/var/owner", (word)info, 0, 0, 0, 0) ||
            info[4] != child_uid || info[5] != advisory_group)) return 100;
        if (use_credentials && (!audited_status(child, request + 12, -3) ||
            dirty_control(child, dirty_get, 0) != -3)) return 65;
    }
    if (call(267, key, 0, 0, 0, 0, 0) || call(266, key, 0, 0, 0, 0, 0) != -2 || *shared != 3)
        return 32;
    if (use_registered) {
        if (!set_registered(task, reply, 0) || registered(task, reply) || bootstrap(task, reply) ||
            call(-42, task, receive, 42, 0, 0, 0)) return 16;
        return output(1, "registered IPC OK\n", 18) == 18 ? 0 : 17;
    }
    if (!set_bootstrap(task, reply, 0) || bootstrap(task, reply)) return 10;
    if (use_file) return output(1, "file IPC OK\n", 12) == 12 ? 0 : 11;
    return output(1, "boot IPC OK\n", 12) == 12 ? 0 : 11;
}
