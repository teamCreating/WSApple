#include "calls.h"

static int equal(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

enum { task_bootstrap = 4, host_launchctl = 16, local_node = -1, copy_send = 19, make_once = 21 };

static int set_special(unsigned dest, unsigned reply, unsigned slot, unsigned name) {
    unsigned id = slot == task_bootstrap ? 3410 : 413;
    unsigned m[32] = {0x80000000u | copy_send | (make_once << 8), 52, dest, reply, 0, id,
                      1, name, 0, copy_send << 16, 0, 1, slot};
    return !call(-31, (word)m, 3, 52, sizeof m, reply, 0) && m[5] == id + 100 && !m[8];
}

static unsigned get_special(unsigned dest, unsigned reply, unsigned slot) {
    unsigned id = slot == task_bootstrap ? 3409 : 412, size = slot == task_bootstrap ? 36 : 40;
    unsigned m[32] = {copy_send | (make_once << 8), size, dest, reply, 0, id, 0, 1,
                      slot == task_bootstrap ? task_bootstrap : local_node, slot};
    if (call(-31, (word)m, 3, size, sizeof m, reply, 0) || m[5] != id + 100 ||
        m[6] != 1 || m[9] != (17 << 16)) return ~0u;
    return m[7];
}

static int drop_send(unsigned task, unsigned name) {
    unsigned type;
    return !call(-18, task, name, 0, 0, 0, 0) &&
           !call(-76, task, name, (word)&type, 0, 0, 0) && type == (1 << 17);
}

static int special_ports(unsigned task, unsigned reply) {
    unsigned host = call(-29, 0, 0, 0, 0, 0, 0), name, previous, notification[32];
    unsigned inbox = call(-26, 0, 0, 0, 0, 0, 0);
    if (call(-16, task, 1, (word)&name, 0, 0, 0) ||
        call(-21, task, name, name, 20, 0, 0) ||
        call8(-77, task, name, 70, 1, inbox, make_once, (word)&previous, 0) || previous) return 14;
    if (!set_special(task, reply, task_bootstrap, name) ||
        get_special(host, reply, host_launchctl)) return 15;
    // Both slots hold independent copies. No extra user references after COPY_SEND.
    if (!set_special(host, reply, host_launchctl, name) || !drop_send(task, name)) return 16;
    if (get_special(task, reply, task_bootstrap) != name || !drop_send(task, name)) return 17;
    if (!set_special(task, reply, task_bootstrap, 0) || get_special(task, reply, task_bootstrap)) return 18;
    if (get_special(host, reply, host_launchctl) != name || !drop_send(task, name)) return 19;
    // MACH_NOTIFY_NO_SENDERS fires only after clearing the last kernel reference.
    if (call(-31, (word)notification, 0x102, 0, sizeof notification, inbox, 0) != 0x10004003) return 20;
    if (!set_special(host, reply, host_launchctl, 0) || get_special(host, reply, host_launchctl)) return 21;
    if (call(-31, (word)notification, 0x102, 0, sizeof notification, inbox, 0) ||
        notification[5] != 70 || notification[8] != 1) return 22;
    return 0;
}

static unsigned register_ports(unsigned task, unsigned reply, unsigned a, unsigned b, unsigned c) {
    unsigned m[32] = {0x80000000u | copy_send | (make_once << 8), 64, task, reply, 0, 3403,
                      3, a, 0, copy_send << 16, b, 0, copy_send << 16, c, 0, copy_send << 16};
    if (call(-31, (word)m, 3, 64, sizeof m, reply, 0) || m[5] != 3503) return ~0u;
    return m[8];
}

static int lookup_ports(unsigned task, unsigned reply, unsigned a, unsigned b, unsigned c) {
    unsigned m[32] = {copy_send | (make_once << 8), 24, task, reply, 0, 3404};
    return !call(-31, (word)m, 3, 24, sizeof m, reply, 0) && m[5] == 3504 && m[1] == 64 &&
           m[6] == 3 && m[7] == a && m[10] == b && m[13] == c &&
           m[9] == (17 << 16) && m[12] == (17 << 16) && m[15] == (17 << 16);
}

static int registered_ports(unsigned task, unsigned reply) {
    unsigned name;
    if (!lookup_ports(task, reply, 0, 0, 0) || call(-16, task, 1, (word)&name, 0, 0, 0) ||
        call(-21, task, name, name, 20, 0, 0)) return 23;
    if (register_ports(task, reply, name, 0, name) || !drop_send(task, name)) return 24;
    // A receive-only name in the last slot must leave the entire tuple intact.
    if (register_ports(task, reply, 0, 0, name) != 17 ||
        !lookup_ports(task, reply, name, 0, name)) return 25;
    // Duplicate slots each deliver a user reference.
    if (call(-18, task, name, 0, 0, 0, 0) || !drop_send(task, name)) return 26;
    if (register_ports(task, reply, 0, 0, 0) || !lookup_ports(task, reply, 0, 0, 0)) return 27;
    return 0;
}

static int session(long pid) {
    char login[16];
    if (call(50, (word)"root", 0, 0, 0, 0, 0) != (pid == 1 ? 0 : -1) ||
        call(49, (word)login, sizeof login, 0, 0, 0, 0) || !equal(login, pid == 1 ? "root" : "")) return 28;
    if (call(147, 0, 0, 0, 0, 0, 0) != pid || call(147, 0, 0, 0, 0, 0, 0) != -1 ||
        call(310, pid, 0, 0, 0, 0, 0) != pid || call(151, 0, 0, 0, 0, 0, 0) != pid ||
        call(81, 0, 0, 0, 0, 0, 0) != pid || call(310, pid + 1, 0, 0, 0, 0, 0) != -3) return 29;
    if (call(446, -1, 1, 0, 0, 0, 0) || call(446, pid, ~0u, 0, 0, 0, 0) != -45) return 30;
    return 0;
}

static int boot_owners(void) {
    word name = (word)"/var/owner", moved = (word)"/private/var/renamed";
    unsigned info[36], attr[] = {5, 0x18000, 0, 0, 0, 0}, ids[3];
    if (call(136, name, 0755, 0, 0, 0, 0)) return 99;
    long fd = call(5, name, 0x1100100, 0, 0, 0, 0);
    if (fd < 0 || call(16, (word)"/private/var/owner", 501, 501, 0, 0, 0) ||
        call(339, fd, (word)info, 0, 0, 0, 0) || info[4] != 501 || info[5] != 501 ||
        call(16, moved, 501, 501, 0, 0, 0) != -2 ||
        call(16, (word)"/sbin/launchd", 501, 501, 0, 0, 0) != -30 ||
        call(15, name, 01777, 0, 0, 0, 0) != -45 ||
        call(216, name, 0, 0, 1, 0, 0) != -45) return 137;
    // logd_helper sets the data directory mode before handing it to _logd.
    long parent = call(5, (word)"/private/var", 0x100000, 0, 0, 0, 0);
    if (parent < 0 || call(467, parent, (word)"owner", 0751, 0x20, 0, 0) ||
        call(468, -2, name, 272, 272, 0x20, 0) ||
        call(339, fd, (word)info, 0, 0, 0, 0) || info[4] != 272 || info[5] != 272 ||
        (info[1] & 0777) != 0751 ||
        call(468, parent, (word)"owner", -1, 20, 0, 0) ||
        call(468, parent, (word)"owner", 0, 0, 1, 0) != -22 ||
        call(468, parent, (word)"missing", 0, 0, 0, 0) != -2 ||
        call(468, -2, (word)"/sbin/launchd", 0, 0, 0x20, 0) != -30 ||
        call(339, fd, (word)info, 0, 0, 0, 0) || info[4] != 272 || info[5] != 20 ||
        call(6, parent, 0, 0, 0, 0, 0)) return 138;
    if (call(123, fd, 501, 501, 0, 0, 0) ||
        call(123, fd, -1, 20, 0, 0, 0) || call(123, fd, 502, -1, 0, 0, 0) ||
        call(123, fd, -1, -1, 0, 0, 0) || call(339, fd, (word)info, 0, 0, 0, 0) ||
        info[4] != 502 || info[5] != 20 || call(6, fd, 0, 0, 0, 0, 0) ||
        call(123, fd, 0, 0, 0, 0, 0) != -9) return 100;
    if (call(128, name, moved, 0, 0, 0, 0) || call(136, name, 0755, 0, 0, 0, 0) ||
        call(338, name, (word)info, 0, 0, 0, 0) || info[4] || info[5] ||
        call(338, moved, (word)info, 0, 0, 0, 0) || info[4] != 502 || info[5] != 20 ||
        call(220, moved, (word)attr, (word)ids, sizeof ids, 0, 0) ||
        ids[0] != sizeof ids || ids[1] != 502 || ids[2] != 20) return 101;
    return 0;
}

static int boot_creation_modes(void) {
    unsigned info[36];
    word folder = (word)"/var/mask-test", name = (word)"item";
    if (call(60, 010027, 0, 0, 0, 0, 0) != 0022 || call(136, folder, 0777, 0, 0, 0, 0) ||
        call(338, folder, (word)info, 0, 0, 0, 0) || (info[1] & 0777) != 0750) return 144;
    long dir = call(5, folder, 0, 0, 0, 0, 0);
    long fd = call(463, dir, name, 0xa02, 0666, 0, 0);
    if (dir < 0 || fd < 0 || call(339, fd, (word)info, 0, 0, 0, 0) || (info[1] & 0777) != 0640 ||
        call(6, fd, 0, 0, 0, 0, 0) || call(60, 0777, 0, 0, 0, 0, 0) != 0027) return 145;
    // Reject malformed or unsupported ACLs without applying a partial chmod.
    unsigned security[17] = {0};
    const unsigned none = 0xffffff9b;
    if (call(282, folder, none, none, 0700, (word)security, 0) != -22) return 148;
    security[0] = 0x012cc16d;
    security[9] = 129;
    if (call(283, dir, none, none, 0700, (word)security, 0) != -22) return 148;
    security[9] = 1;
    if (call(282, folder, none, none, 0700, (word)security, 0) != -45 ||
        call(339, dir, (word)info, 0, 0, 0, 0) || (info[1] & 0777) != 0750 ||
        call(283, dir, none, none, 0700, 0, 0) ||
        call(339, dir, (word)info, 0, 0, 0, 0) || (info[1] & 0777) != 0700) return 149;
    // O_CREAT on a preexisting file must not change its permissions.
    unsigned permit[23] = {0x012cc16d, [9] = 2, [11] = 0xabefcdab, 0xcdabefcd, 0xefcdabef, 0x2b010000,
                           0x161, 0x3ffe, 0xabefcdab, 0xcdabefcd, 0xefcdabef, 0x2b010000, 1, 0x624};
    unsigned observed[23] = {0};
    word size = sizeof observed;
    if (call(282, folder, none, none, ~0u, (word)permit, 0) ||
        call(343, dir, (word)info, (word)observed, (word)&size, 0, 0) || size != sizeof permit) return 150;
    for (unsigned i = 0; i < 23; ++i) if (observed[i] != permit[i]) return 150;
    fd = call(5, (word)"/var/mask-test/item", 0x202, 0, 0, 0, 0);
    if (fd < 0 || call(339, fd, (word)info, 0, 0, 0, 0) || (info[1] & 0777) != 0640 ||
        call(6, fd, 0, 0, 0, 0, 0) || call(6, dir, 0, 0, 0, 0, 0)) return 146;
    fd = call(216, (word)"/var/mask-test/zero", 0xa02, 4, 0, 0666, 0);
    if (fd < 0 || call(339, fd, (word)info, 0, 0, 0, 0) || (info[1] & 0777) ||
        call(6, fd, 0, 0, 0, 0, 0) || call(60, 0022, 0, 0, 0, 0, 0) != 0777) return 147;
    return 0;
}

static int boot_flock(void) {
    long a = call(5, (word)"/var/probe", 0, 0, 0, 0, 0);
    long b = call(5, (word)"/private/var/probe", 0, 0, 0, 0, 0);
    long copy = call(41, a, 0, 0, 0, 0, 0);
    if (a < 0 || b < 0 || copy < 0 ||
        call(131, -1, 1, 0, 0, 0, 0) != -9 || call(131, a, 4, 0, 0, 0, 0) != -22 ||
        call(131, a, 1, 0, 0, 0, 0) || call(131, b, 5, 0, 0, 0, 0) ||
        call(131, copy, 6, 0, 0, 0, 0) != -35 || call(131, b, 8, 0, 0, 0, 0) ||
        call(131, a, 2, 0, 0, 0, 0) || call(6, a, 0, 0, 0, 0, 0) ||
        call(131, b, 5, 0, 0, 0, 0) != -35 || call(6, copy, 0, 0, 0, 0, 0) ||
        call(131, b, 6, 0, 0, 0, 0) || call(6, b, 0, 0, 0, 0, 0)) return 143;
    return 0;
}

static int boot_swap(long writer) {
    const char *a = "/private/var/probe", *b = "/private/var/class-d";
    long reader = call(5, (word)b, 0, 0, 0, 0, 0);
    long duplicate = call(41, writer, 0, 0, 0, 0, 0);
    word before[18], after[18];
    if (reader < 0 || duplicate < 0 || call(95, writer, 0, 0, 0, 0, 0) ||
        call(339, writer, (word)before, 0, 0, 0, 0)) return 107;
    long result = call(488, -2, (word)a, -2, (word)b, 2, 0);
    if ((result != -16 && result != -45) || call(6, duplicate, 0, 0, 0, 0, 0) ||
        call(199, writer, 3, 0, 0, 0, 0) != 3) return 108;
    result = call(488, -2, (word)a, -2, (word)b, 2, 0);
    if (result && result != -45) return 109;
    // Without TxF both names must remain intact. With TxF both follow their IDs.
    char path[1024], bytes[3] = {0};
    if (call(92, writer, 50, (word)path, 0, 0, 0) || !equal(path, result ? a : b) ||
        call(92, reader, 50, (word)path, 0, 0, 0) || !equal(path, result ? b : a) ||
        call(338, (word)(result ? a : b), (word)after, 0, 0, 0, 0) || before[1] != after[1] ||
        before[10] != after[10] || before[11] != after[11] ||
        call(3, reader, (word)bytes, 2, 0, 0, 0) != 2 || !equal(bytes, "ok") ||
        call(199, writer, 0, 1, 0, 0, 0) != 3 || output(writer, "a", 1) != 1 ||
        call(6, writer, 0, 0, 0, 0, 0) || call(6, reader, 0, 0, 0, 0, 0)) return 110;
    if (!result && call(488, -2, (word)b, -2, (word)a, 2, 0)) return 111;
    return 0;
}

static int class_c_temp(void) {
    const word temp = (word)"/var/protected.tmp", saved = (word)"/var/protected.saved";
    enum { class_c = 3, class_d = 4, get_class = 63, set_class = 64 };
    if (call(216, temp, 0xa02, class_c, 1, 0600, 0) != -45) return 151;
    long fd = call(216, temp, 0xa02, class_c, 0, 0600, 0);
    if (fd < 0 || call(92, fd, get_class, 0, 0, 0, 0) != class_c ||
        call(92, fd, set_class, class_c, 0, 0, 0) ||
        call(92, fd, set_class, class_d, 0, 0, 0) != -45 ||
        call(6, fd, 0, 0, 0, 0, 0) || call(128, temp, saved, 0, 0, 0, 0)) return 152;
    // A different creation class cannot change the object when reopened.
    fd = call(216, saved, 0x202, class_d, 0, 0644, 0);
    unsigned attrs[] = {5, 0x40000000, 0, 0, 0, 0}, result[2];
    if (fd < 0 || call(92, fd, get_class, 0, 0, 0, 0) != class_c ||
        call(220, saved, (word)attrs, (word)result, sizeof result, 0, 0) ||
        result[0] != sizeof result || result[1] != class_c ||
        call(6, fd, 0, 0, 0, 0, 0) || call(10, saved, 0, 0, 0, 0, 0)) return 153;
    return 0;
}

static int relative_class_d(void) {
    const word name = (word)"layout.writing", path = (word)"/private/var/owner/layout.writing";
    long dir = call(5, (word)"/var/owner/", 0x40100000, 0, 0, 0, 0);
    if (dir < 0 || call8(218, -1, name, 0xa02, 4, 0, 0666, ~0u, 0) != -9 ||
        call8(218, dir, name, 0xa02, 1, 0, 0666, ~0u, 0) != -45 ||
        call8(218, dir, name, 0xa02, 4, 1, 0666, ~0u, 0) != -45 ||
        call8(218, dir, name, 0xa02, 4, 0, 0666, 0, 0) != -45 ||
        call8(218, dir, (word)"../layout.writing", 0xa02, 4, 0, 0666, ~0u, 0) != -13 ||
        call8(218, dir, (word)"/sbin/layout", 0xa02, 4, 0, 0666, ~0u, 0) != -30) return 124;
    // Foundation creates a temporary file relative to a directory opened
    // with O_DIRECTORY, writes its data, then renames the finished file.
    long file = call8(218, dir, name, 0xa02, 4, 0, 0666, ~0u, 0);
    unsigned info[36];
    if (file < 0 || call(92, file, 63, 0, 0, 0, 0) != 4 ||
        call8(218, dir, name, 0xa02, 4, 0, 0600, -1, 0) != -17 ||
        call8(218, file, name, 0xa02, 4, 0, 0600, ~0u, 0) != -20 ||
        output(file, "saved", 5) != 5 || call(6, file, 0, 0, 0, 0, 0) ||
        call(338, path, (word)info, 0, 0, 0, 0) || (info[1] & 0777) != 0644 ||
        call(128, path, (word)"/var/layout", 0, 0, 0, 0)) return 125;
    file = call8(218, dir, name, 0xa02, 4, 0, 0600, ~0u, 0);
    if (file < 0 || call(339, file, (word)info, 0, 0, 0, 0) || (info[1] & 0777) != 0600 ||
        call(6, file, 0, 0, 0, 0, 0) || call(10, path, 0, 0, 0, 0, 0) ||
        call(6, dir, 0, 0, 0, 0, 0)) return 126;
    return 0;
}

static int boot_snapshots(void) {
    static const char scene[] = "sceneID:com.apple.purplebuddy-default";
    if (call(136, (word)"/var/Snapshots", 0700, 0, 0, 0, 0)) return 127;
    long dir = call(5, (word)"/private/var/Snapshots", 0x100000, 0, 0, 0, 0);
    if (dir < 0 || call(475, dir, (word)scene, 0700, 0, 0, 0)) return 128;
    // The host spelling and any DOS alias must not open the existing scene.
    long alias = call(463, dir, (word)"SCENEI~1.PUR", 0, 0, 0, 0);
    if ((alias != -2 && alias != -13) ||
        call(463, dir, (word)"sceneID\uF03Acom.apple.purplebuddy-default", 0, 0, 0, 0) != -13 ||
        call(475, dir, (word)"other:com.apple.purplebuddy-default", 0700, 0, 0, 0) != -13 ||
        call(475, dir, (word)"sceneID:com.apple.purplebuddy-default:$DATA", 0700, 0, 0, 0) != -13) return 129;
    // Exercise both rename endpoints, then keep using the directory descriptor.
    if (call(488, dir, (word)scene, dir, (word)"pending", 4, 0) ||
        call(488, dir, (word)"pending", dir, (word)scene, 4, 0) ||
        call(128, (word)"/var/Snapshots", (word)"/private/var/moved", 0, 0, 0, 0)) return 130;
    word buffer[64];
    long bytes = call(344, dir, (word)buffer, sizeof buffer, 0, 0, 0);
    if (bytes <= 0 || (word)bytes > sizeof buffer) return 131;
    unsigned found = 0;
    for (long pos = 0; pos < bytes;) {
        struct Entry { word ino, next; unsigned short size, length; unsigned char type; char name[]; };
        const struct Entry *e = (const void *)((const char *)buffer + pos);
        if (bytes - pos < 24 || e->size > bytes - pos || (e->size & 7) ||
            e->size < 22 + e->length || e->name[e->length]) return 131;
        if (!equal(e->name, ".") && !equal(e->name, "..")) {
            if (e->type != 4 || e->length != sizeof scene - 1 || !equal(e->name, scene)) return 131;
            ++found;
        }
        pos += e->size;
    }
    // getattrlistbulk reopens the enumerated leaf relative to the renamed parent.
    unsigned attrs[] = {5, 0x80000009u, 0, 0, 0, 0};
    if (found != 1 || call(199, dir, 0, 0, 0, 0, 0) ||
        call(461, dir, (word)attrs, (word)buffer, sizeof buffer, 0x20, 0) != 1 ||
        !equal((const char *)buffer + 36, scene)) return 132;
    // SpringBoard's wallpaper cache enumeration uses FSOPT_PACK_INVAL.
    // File attributes reserve seven words even for a directory.
    unsigned cache_attrs[] = {5, 0x82079e0bu, 0, 0, 0x22d, 0};
    unsigned record[128];
    if (call(199, dir, 0, 0, 0, 0, 0) ||
        call(461, dir, (word)cache_attrs, (word)record, sizeof record, 8, 0) != 1 ||
        record[1] != cache_attrs[1] || record[4] || record[6] != 132 ||
        !equal((const char *)&record[39], scene)) return 141;
    for (unsigned i = 32; i < 39; ++i) if (record[i]) return 141;
    long file = call(463, dir, (word)"sceneID:com.apple.purplebuddy-default/snapshot", 0xa02, 0600, 0, 0);
    char path[1024];
    if (file < 0 || output(file, "scene", 5) != 5 || call(92, file, 50, (word)path, 0, 0, 0) ||
        !equal(path, "/private/var/moved/sceneID:com.apple.purplebuddy-default/snapshot") ||
        call(6, file, 0, 0, 0, 0, 0) || call(6, dir, 0, 0, 0, 0, 0)) return 133;
    long nested = call(5, (word)"/private/var/moved/sceneID:com.apple.purplebuddy-default", 0, 0, 0, 0, 0);
    unsigned status[36];
    if (nested < 0 || call(338, (word)path, (word)status, 0, 0, 0, 0) ||
        call(461, nested, (word)cache_attrs, (word)record, sizeof record, 8, 0) != 1 ||
        record[0] != 168 || record[4] != cache_attrs[4] || record[6] != 132 ||
        record[32] != 1 || record[33] != status[26] * 512 || record[34] ||
        record[35] != status[28] || record[36] != status[6] || record[37] != 5 || record[38] ||
        !equal((const char *)&record[39], "snapshot") || call(6, nested, 0, 0, 0, 0, 0)) return 142;
    return 0;
}

static int fast_volume_attributes(void) {
    // SpringBoard asks for XNU's fast statfs attributes with RETURN_REALDEV.
    const unsigned attrs[] = {5, 0x80000004, 0x8078d001, 0, 0, 0};
    const struct { const char *path, *mount; unsigned options; } cases[] = {
        {"/", "/", 0x201}, {"/sbin/launchd", "/", 0x201},
        {"/private/var", "/private/var", 0x201}, {"/var", "/", 0x201},
        {"/var", "/private/var", 0x200}, {"/var/", "/private/var", 0x201},
        {"/var/owner", "/private/var", 0x201}, {"/Library/Keychains", "/", 0x201}
    };
    unsigned fs[542], out[30];
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        unsigned bytes = cases[i].mount[1] ? 13 : 2;
        unsigned options = cases[i].options;
        unsigned padded = (bytes + 3) & ~3u;
        unsigned size = 76 + 2 * padded + 8;
        for (unsigned j = 0; j < 30; ++j) out[j] = ~0u;
        if (call(345, (word)cases[i].mount, (word)fs, 0, 0, 0, 0) ||
            call(220, (word)cases[i].path, (word)attrs, (word)out, sizeof out, options, 0) ||
            out[0] != size || out[size / 4] != ~0u ||
            out[1] != attrs[1] || out[2] != 0x78d001 || out[3] || out[4] || out[5] ||
            out[6] != fs[12] || out[7] != fs[13] || out[8] != fs[15] ||
            out[9] != 40 || out[10] != bytes || out[11] != fs[16] ||
            out[12] != 28 + padded || out[13] != bytes || out[14] != fs[534] ||
            out[15] != 16 + 2 * padded || out[16] != 5 || out[17] != fs[17] || out[18] != fs[14] ||
            !equal((char *)&out[19], (char *)&fs[22]) ||
            !equal((char *)&out[19] + padded, (char *)&fs[278]) ||
            !equal((char *)&out[19] + 2 * padded, (char *)&fs[18])) return 134;
        out[0] = out[1] = ~0u;
        if (call(220, (word)cases[i].path, (word)attrs, (word)out, 4, options | 4, 0) ||
            out[0] != size || out[1] != ~0u ||
            call(220, (word)cases[i].path, (word)attrs, (word)out, 4, options, 0) ||
            out[0] != 4 || out[1] != ~0u) return 135;
    }
    // Mixing the fast mask with PACK_INVAL must move every reference past
    // the optional fixed fields and keep the unavailable volume name empty.
    const unsigned mixed[] = {5, 0x80000204, 0xc07ef001, 0, 0, 0};
    unsigned packed[59];
    for (unsigned j = 0; j < 59; ++j) packed[j] = ~0u;
    if (call(220, (word)"/private/var", (word)mixed, (word)packed, sizeof packed, 0x209, 0) ||
        packed[0] != 232 || packed[58] != ~0u ||
        packed[1] != 0x80000004 || packed[2] != 0x407ad001 ||
        packed[13] != 136 || packed[14] != 13 || packed[15] != 144 || packed[16] != 1 ||
        packed[18] != 136 || packed[19] != 13 || packed[21] != 2 || packed[25] != 2 ||
        packed[34] != packed[2] || packed[43] != 52 || packed[44] != 5 ||
        !equal((char *)&packed[47], "/private/var") || packed[51] ||
        !equal((char *)&packed[52], "/private/var") || !equal((char *)&packed[56], "apfs"))
        return 136;
    return 0;
}

static int boot_volume_attributes(void) {
    int fast = fast_volume_attributes();
    if (fast) return fast;
    unsigned attrs[] = {5, 0x80000200, 0xc0062000, 0, 0, 0};
    unsigned out[36];
    // RETURNED_ATTRS, volume creation time, name reference, capabilities,
    // UUID, valid/native attributes and one padded NUL for the missing name.
    // Both system mounts advertise FinderInfo in validattr. The field
    // remains a VFS projection and is absent from nativeattr.
    enum { finder_info = 0x4000 };
    const unsigned expected[35] = {
        [0] = 140, [1] = 0x80000000, [2] = 0x40020000, [10] = 96, [11] = 1,
        [13] = 2, [17] = 2, [24] = 0xca279e2f | finder_info, [25] = 0x407ad001, [26] = 5, [27] = 0x62f
    };
    const char *paths[] = {"/", "/private/var", "/sbin/launchd"};
    for (unsigned i = 0; i < 3; ++i) {
        for (unsigned j = 0; j < 36; ++j) out[j] = ~0u;
        if (call(220, (word)paths[i], (word)attrs, (word)out, sizeof out, 9, 0) ||
            out[35] != ~0u) return 81;
        for (unsigned j = 0; j < 35; ++j) if (out[j] != expected[j]) return 81;
    }
    word path = (word)"/var";
    // Without PACK_INVAL, unsupported attributes consume no bytes.
    if (call(220, path, (word)attrs, (word)out, sizeof out, 0, 0) ||
        out[0] != 96 || out[1] != 0x80000000 || out[2] != 0x40020000 ||
        out[7] != 2 || out[11] != 2 || out[14] != expected[24] || out[15] != expected[25])
        return 82;
    attrs[1] = 0x80000000;
    attrs[2] = 0x80020000;
    if (call(220, path, (word)attrs, (word)out, sizeof out, 0, 0) ||
        out[0] != 56 || out[1] != attrs[1] || out[2] != 0x20000 || out[7] != 2 || out[11] != 2)
        return 83;
    attrs[1] = 0;
    if (call(220, path, (word)attrs, (word)out, 36, 0, 0) || out[0] != 36 ||
        out[1] || out[2] != 2 || out[3] || out[4] || out[5] || out[6] != 2 || out[7] || out[8] ||
        call(220, path, (word)attrs, (word)out, 4, 0, 0) || out[0] != 4 ||
        call(220, path, (word)attrs, (word)out, 4, 4, 0) || out[0] != 36 ||
        call(220, path, (word)attrs, (word)out, sizeof out, 8, 0) != -22 ||
        call(220, path, (word)attrs, 1, sizeof out, 0, 0) != -14 ||
        call(220, (word)"/var/nonexistent", (word)attrs, (word)out, sizeof out, 0, 0) != -2)
        return 84;
    attrs[2] = 0xc0000000;
    if (call(220, path, (word)attrs, (word)out, sizeof out, 0x20, 0) ||
        out[0] != 44 || out[1] != expected[24] || out[2] != expected[25]) return 85;
    attrs[2] = 0x80040000; // no UUID to return without a validity mask
    if (call(220, path, (word)attrs, (word)out, sizeof out, 0, 0) != -22) return 85;
    attrs[1] = 0x80040000; // Flags match stat64 even when the host has NT-specific attributes.
    attrs[2] = 0;
    unsigned status[36];
    if (call(220, path, (word)attrs, (word)out, sizeof out, 0x200, 0) != -45 ||
        call(338, path, (word)status, 0, 0, 0, 0) ||
        call(220, path, (word)attrs, (word)out, sizeof out, 0, 0) ||
        out[0] != 28 || out[1] != attrs[1] || out[6] != status[29]) return 85;
    return 0;
}

static int mount_status(const char *path, unsigned type, unsigned mounted) {
    // URL resource lookup requests directory and file attributes together.
    const unsigned mask[] = {5, 0x80000008u, 0, 5, 1, 0};
    unsigned out[10];
    for (unsigned options = 0; options <= 8; options += 8) {
        if (call(220, (word)path, (word)mask, (word)out, sizeof out, options, 0) ||
            out[0] != (options ? 40 : type == 2 ? 36 : 32) ||
            out[1] != mask[1] || out[2] || out[3] != (type == 2 ? 5 : 0) ||
            out[4] != (type == 1) || out[5] || out[6] != type) return 0;
        if (type == 2) {
            if (!out[7] || out[8] != mounted || (options && out[9])) return 0;
        } else if (options ? (out[7] || out[8] || !out[9]) : !out[7]) return 0;
    }
    return 1;
}

static int boot_volumes(long executable) {
    // Darwin statfs64 fields from the two returned mount records.
    char volume[2][2168];
    long count = call(347, 0, 0, 2, 0, 0, 0);
    if ((count != 1 && count != 2) ||
        call(347, (word)volume, sizeof volume[0] - 1, 2, 0, 0, 0) ||
        call(347, (word)volume, sizeof volume[0], 2, 0, 0, 0) != 1 ||
        call(347, (word)volume, sizeof volume, 2, 0, 0, 0) != count ||
        !equal(volume[0] + 72, "apfs") || !equal(volume[0] + 88, "/") || !(volume[0][64] & 1) ||
        call(347, 1, sizeof volume, 2, 0, 0, 0) != -14) return 64;
    struct {
        unsigned short count, reserved;
        unsigned common, volume, directory, file, fork;
    } attr = {5, 0, 4, 0, 0, 0, 0}; // ATTR_CMN_FSID
    unsigned identity[3];
    if (call(220, (word)"/", (word)&attr, (word)identity, sizeof identity, 0, 0) ||
        identity[0] != sizeof identity || identity[2] != 0x1a) return 72;
    if (!mount_status("/", 2, 1) || !mount_status("/sbin", 2, 0) ||
        !mount_status("/sbin/launchd", 1, 0)) return 122;
    enum { get_class = 63, set_class = 64, class_d = 4 };
    if (count == 1) {
        if (call(92, executable, get_class, 0, 0, 0, 0) != -22 ||
            call(92, executable, set_class, class_d, 0, 0, 0) != -22) return 103;
        return 0;
    }
    if (call(92, executable, get_class, 0, 0, 0, 0) != -45 ||
        call(92, executable, set_class, class_d, 0, 0, 0) != -30 ||
        call(92, 1, set_class, class_d, 0, 0, 0) != -45 ||
        call(92, -1, get_class, 0, 0, 0, 0) != -9) return 104;
    int ownership = boot_owners();
    if (ownership) return ownership;
    int attributes = boot_volume_attributes();
    if (attributes) return attributes;
    int tempClass = class_c_temp();
    if (tempClass) return tempClass;
    int save = relative_class_d();
    if (save) return save;
    int snapshots = boot_snapshots();
    if (snapshots) return snapshots;
    // 24C69 system symlinks select the data volume without following
    // Windows links or making the rest of /Library writable.
    {
        const char* aliases[] = {"/Library/Keychains", "/Library/Preferences", "/tmp"};
        const char* targets[] = {"/private/var/Keychains", "/var/preferences", "/var/tmp"};
        unsigned status[36];
        for (unsigned i = 0; i < 3; ++i) {
            if (call(136, (word)aliases[i], 0700, 0, 0, 0, 0) ||
                call(338, (word)targets[i], (word)status, 0, 0, 0, 0) ||
                call(137, (word)targets[i], 0, 0, 0, 0, 0) ||
                call(338, (word)aliases[i], (word)status, 0, 0, 0, 0) != -2) return 118;
        }
        if (call(136, (word)"/Library/KeychainsOther", 0700, 0, 0, 0, 0) != -30) return 119;
        char target[40] = {0};
        const char link[] = "../private/var/Keychains";
        if (call(58, (word)aliases[0], (word)target, sizeof target, 0, 0, 0) != sizeof link - 1 ||
            !equal(target, link) || call(58, (word)"/sbin/launchd", (word)target, 40, 0, 0, 0) != -22 ||
            call(58, (word)"/var/nonexistent", (word)target, 40, 0, 0, 0) != -2 ||
            call(58, (word)"/var", 0, 3, 0, 0, 0) != -14) return 120;
        long root = call(5, (word)"/", 0, 0, 0, 0, 0);
        target[3] = 'X';
        if (root < 0 || call(473, root, (word)"var", (word)target, 3, 0, 0) != 3 ||
            target[0] != 'p' || target[1] != 'r' || target[2] != 'i' || target[3] != 'X' ||
            call(473, -1, (word)"var", (word)target, 40, 0, 0) != -9 ||
            call(6, root, 0, 0, 0, 0, 0)) return 121;
    }
    if (call(220, (word)"/var", (word)&attr, (word)identity, sizeof identity, 0, 0) ||
        identity[0] != sizeof identity || identity[1] != 2 || identity[2] != 0x1a) return 73;
    if (!mount_status("/var", 2, 1) || !mount_status("/private/var/owner", 2, 0)) return 123;
    if (!equal(volume[1] + 72, "apfs") || !equal(volume[1] + 88, "/private/var") ||
        (volume[1][64] & 1)) return 65;
    word temp = (word)"/var/class-d.writing";
    if (call(216, temp, 0xe01, 1, 0, 0644, 0) != -45 ||
        call(216, temp, 0xe01, 4, 1, 0644, 0) != -45 ||
        call(216, (word)"/sbin/launchd", 0xe01, 4, 0, 0644, 0) != -30) return 96;
    long created = call(216, temp, 0xe01, 4, 0, 0644, 0);
    if (created < 0 || call(92, created, get_class, 0, 0, 0, 0) != class_d ||
        call(406, created, set_class, class_d, 0, 0, 0)) return 105;
    if (output(created, "ok", 2) != 2 ||
        call(6, created, 0, 0, 0, 0, 0) || call(216, temp, 0xe01, 4, 0, 0644, 0) != -17 ||
        call(488, -2, temp, -2, (word)"/var/class-d", 2, 0) != -2 ||
        call(488, -2, temp, -2, (word)"/var/class-d", 6, 0) != -22 ||
        call(488, -2, temp, -2, (word)"/var/class-d", 4, 0)) return 97;
    // The MobileBackup exclusion is a 22-byte value without a trailing NUL.
    // boot_owners created /var/owner. Exercise both data-volume aliases and
    // verify that the attribute follows the object through a rename.
    {
        const word key = (word)"com.apple.metadata:com_apple_backup_excludeItem";
        static const char marker[] = "com.apple.MobileBackup";
        enum { len = sizeof marker - 1, nofollow = 1, create = 2, replace = 4 };
        const word value = (word)marker, directory = (word)"/var/owner", alias = (word)"/private/var/owner";
        const word moved = (word)"/private/var/backup-moved", file = (word)"/var/class-d";
        const word sealed = (word)"/sbin/launchd";
        char result[len + 1];
        result[len] = 0x5a;
        if (call(234, directory, key, 0, 0, 0, nofollow) != -93 ||
            call(236, directory, key, value, len, 0, replace) != -93 ||
            call(236, directory, key, value, len, 1, 0) != -22 ||
            call(236, directory, key, value, len, 0, create | replace) != -22 ||
            call(236, directory, key, value, len, 0, nofollow | create)) return 112;
        if (call(236, alias, key, value, len, 0, create) != -17 ||
            call(236, alias, key, value, len, 0, nofollow | replace) ||
            call(234, alias, key, 0, 0, 0, 0) != len ||
            call(234, directory, key, (word)result, len, 1, 0) != -22 ||
            call(234, directory, key, (word)result, len - 1, 0, nofollow) != -34) return 113;
        if (call(128, directory, moved, 0, 0, 0, 0) ||
            call(234, alias, key, 0, 0, 0, 0) != -2 ||
            call(234, moved, key, (word)result, sizeof result, 0, nofollow) != len ||
            result[len] != 0x5a) return 114;
        for (unsigned i = 0; i < len; ++i) if (result[i] != marker[i]) return 115;
        if (call(234, file, key, 0, 0, 0, 0) != -93 || call(236, file, key, value, len, 0, 0) ||
            call(238, moved, key, nofollow, 0, 0, 0) || call(238, moved, key, 0, 0, 0, 0) != -93 ||
            call(128, moved, directory, 0, 0, 0, 0) || call(234, directory, key, 0, 0, 0, 0) != -93 ||
            call(234, file, key, (word)result, len, 0, 0) != len) return 116;
        {
            long fd_f = call(5, file, 0, 0, 0, 0, 0);
            long fd_s = call(5, sealed, 0, 0, 0, 0, 0);
            long kq = call(362, 0, 0, 0, 0, 0, 0);
            const word root_installed = (word)"com.apple.root.installed";
            if (fd_f < 0 || fd_s < 0 || kq < 0) return 118;
            if (call(235, fd_f, key, (word)result, len, 0, 0) != len ||
                call(235, fd_f, key, 0, 0, 1, 0) != -22 ||
                call(235, fd_f, key, 0, 0, 0, nofollow) != -22 ||
                call(235, fd_f, root_installed, 0, 0, 0, 0) != -93 ||
                call(235, fd_s, root_installed, 0, 0, 0, 0) != -93 ||
                call(235, fd_s, root_installed, 0, 0, 0, 0x20) != -93 ||
                call(235, fd_s, (word)"", 0, 0, 0, 0) != -22 ||
                call(235, 999, root_installed, 0, 0, 0, 0) != -9 ||
                call(235, kq, root_installed, 0, 0, 0, 0) != -22) return 119;
            const word identity = (word)"com.apple.containermanager.identity";
            long dirfd = call(5, directory, 0, 0, 0, 0, 0);
            if (dirfd < 0 || call(237, dirfd, identity, value, len, 0, 0) != -13 ||
                call(237, fd_f, key, value, len, 0, create) != -17 ||
                call(237, fd_f, key, value, len, 0, create | replace) != -22 ||
                call(237, fd_f, key, value, len, 0, nofollow) != -22 ||
                call(237, fd_f, key, value, len, 1, 0) != -22 ||
                call(237, fd_s, key, value, len, 0, 0) != -30 ||
                call(237, 999, key, value, len, 0, 0) != -9 ||
                call(237, fd_f, root_installed, value, len, 0, 0) != -45 ||
                call(237, fd_f, key, value, len - 1, 0, replace) ||
                call(234, file, key, 0, 0, 0, 0) != len - 1) return 121;
            if (call(237, dirfd, key, value, len, 0, create) ||
                call(128, directory, moved, 0, 0, 0, 0) ||
                call(234, moved, key, 0, 0, 0, 0) != len ||
                call(239, dirfd, key, nofollow, 0, 0, 0) != -22 ||
                call(239, dirfd, key, 0, 0, 0, 0) ||
                call(239, dirfd, key, 0, 0, 0, 0) != -93 ||
                call(234, moved, key, 0, 0, 0, 0) != -93 ||
                call(128, moved, directory, 0, 0, 0, 0)) return 122;
            call(6, dirfd, 0, 0, 0, 0, 0);
            call(6, kq, 0, 0, 0, 0, 0);
            call(6, fd_s, 0, 0, 0, 0, 0);
            call(6, fd_f, 0, 0, 0, 0, 0);
        }
        if (call(238, file, key, 0, 0, 0, 0) ||
            call(234, file, key, 0, 0, 0, 0) != -93) return 116;
        if (call(236, sealed, key, value, len, 0, 0) != -30 ||
            call(238, sealed, key, nofollow, 0, 0, 0) != -30) return 117;
        // Absent non-backup xattrs via path getxattr report ENOATTR (-93),
        // matching APFS and fgetxattr; missing paths still report ENOENT (-2).
        const word placeholder = (word)"com.apple.installd.placeholder";
        if (call(234, sealed, placeholder, 0, 0, 0, 0) != -93 ||
            call(234, file, placeholder, 0, 0, 0, 0) != -93 ||
            call(234, sealed, placeholder, 0, 0, 0, 0x20) != -93 ||
            call(234, (word)"/var/no-such-file", placeholder, 0, 0, 0, 0) != -2 ||
            call(234, sealed, (word)"", 0, 0, 0, 0) != -22) return 120;
        // ATTR_CMN_USERACCESS (0x00200000) + DATA_PROTECT_FLAGS (0x40000000).
        const unsigned access_attrs[] = {5, 0xc0200000, 0, 0, 0, 0};
        unsigned access_out[8] = {0};
        if (call(220, directory, (word)access_attrs, (word)access_out, sizeof access_out, 0, 0) ||
            access_out[0] != 32 || access_out[1] != 0xc0200000 ||
            access_out[6] != 7 || access_out[7] != 4) return 121;
        if (call(220, file, (word)access_attrs, (word)access_out, sizeof access_out, 0, 0) ||
            access_out[0] != 32 || access_out[1] != 0xc0200000 ||
            access_out[6] != 6 || access_out[7] != 4) return 122;
        if (call(220, sealed, (word)access_attrs, (word)access_out, sizeof access_out, 0, 0) ||
            access_out[0] != 32 || access_out[1] != 0xc0200000 ||
            access_out[6] != 5 || access_out[7] != 4) return 123;
    }
    // Write through the short alias and read back through the mount point.
    long fd = call(5, (word)"/var/probe", 0x201, 0600, 0, 0, 0);
    if (fd < 0 || output(fd, "data", 4) != 4) return 66;
    int modes = boot_creation_modes();
    if (modes) return modes;
    int locked = boot_flock();
    if (locked) return locked;
    int exchange = boot_swap(fd);
    if (exchange) return exchange;
    if (call(10, (word)"/var/class-d", 0, 0, 0, 0, 0)) return 98;
    char bytes[5] = {0};
    fd = call(5, (word)"/private/var/probe", 0, 0, 0, 0, 0);
    long dir = call(5, (word)"/var", 0, 0, 0, 0, 0);
    // A directory opened read-only can confirm Class D. No class changes.
    if (dir < 0 || call(92, dir, set_class, class_d, 0, 0, 0) ||
        call(92, dir, set_class, 1, 0, 0, 0) != -45 ||
        call(92, dir, set_class, 0x100000004UL, 0, 0, 0) != -45 ||
        call(406, dir, get_class, 0, 0, 0, 0) != class_d) return 106;
    unsigned probe_stat[36];
    if (call(467, dir, (word)"probe", 0644, 0x20, 0, 0) ||
        call(339, fd, (word)probe_stat, 0, 0, 0, 0) || (probe_stat[1] & 0777) != 0644 ||
        call(467, dir, (word)"probe", 0600, 0, 0, 0) ||
        call(467, dir, (word)"probe", 0644, 1, 0, 0) != -22 ||
        call(339, fd, (word)probe_stat, 0, 0, 0, 0) || (probe_stat[1] & 0777) != 0600 ||
        call(6, dir, 0, 0, 0, 0, 0)) return 93;
    // A private read-only MAP_RESILIENT_CODESIGN data mapping like logd's
    // timesync reader. It cannot be promoted to writable or executable.
    long view = call(197, 0, 4, 1, 0x42002, fd, 0);
    if (view < 0 || !equal((const char *)view, "data") ||
        call(74, view, 4, 3, 0, 0, 0) != -13 || call(74, view, 4, 5, 0, 0, 0) != -13 ||
        call(73, view, 4, 0, 0, 0, 0) || call(197, 0, 4, 5, 0x2002, fd, 0) != -1 ||
        call(197, 0, 4, 1, 0x3002, -1, 0) != -22 ||
        call(197, 0, 4, 1, 0x2002, fd, 0x4000) != -22) return 94;
    if (fd < 0 || call(3, fd, (word)bytes, 4, 0, 0, 0) != 4 || !equal(bytes, "data") ||
        call(6, fd, 0, 0, 0, 0, 0) || output(1, bytes, 4) != 4) return 67;
    return 0;
}

static int boot_files(long executable) {
    if (call(398, (word)"/dev/oslog", 2, 0, 0, 0, 0) != -2 ||
        call(5, (word)"/dev/missing", 0x202, 0600, 0, 0, 0) != -30) return 95;
    long root = call(5, (word)"/", 0, 0, 0, 0, 0);
    if (call(123, root, 501, 501, 0, 0, 0) != -30 || call(123, 1, 501, 501, 0, 0, 0) != -45)
        return 102;
    long directory = call(463, -2, (word)"/sbin", 0, 0, 0, 0);
    char byte;
    if (directory < 0 || call(3, directory, (word)&byte, 1, 0, 0, 0) != -21) return 91;
    long relative = call(463, directory, (word)"launchd", 0, 0, 0, 0);
    if (relative < 0 || call(6, relative, 0, 0, 0, 0, 0) ||
        call(6, directory, 0, 0, 0, 0, 0)) return 92;
    word flags = ~0UL;
    if (root < 0 || call(242, (word)"/", 0x40084a6a, (word)&flags, 0, 0, 0) || flags ||
        call(245, root, ~0u, (word)&flags, 0, 0, 0) != -45) return 31;
    if (call(12, (word)"/sbin", 0, 0, 0, 0, 0) || call(13, executable, 0, 0, 0, 0, 0) != -20 ||
        call(5, (word)"launchd", 0, 0, 0, 0, 0) < 0 || call(13, root, 0, 0, 0, 0, 0) ||
        call(5, (word)"launchd", 0, 0, 0, 0, 0) != -2) return 32;
    long console = call(5, (word)"/dev/console", 1, 0, 0, 0, 0);
    if (console < 0 || call(90, console, console, 0, 0, 0, 0) != console ||
        call(90, console, -1, 0, 0, 0, 0) != -9 || call(90, console, root, 0, 0, 0, 0) != root ||
        call(6, console, 0, 0, 0, 0, 0) || output(root, "console", 7) != 7) return 33;
    return 0;
}

static int coalition_lifecycle(void) {
    word resource = 0, jetsam = 0, limit = 1024, n = sizeof limit;
    if (call(458, 1, (word)&resource, 0x400, 0, 0, 0) || resource <= 1 ||
        call(458, 1, (word)&jetsam, 0x410, 0, 0, 0) || !jetsam || jetsam == resource) return 72;
    if (call(532, 1, (word)&resource, (word)&limit, (word)&n, 0, 0) ||
        call(532, 1, (word)&jetsam, (word)&limit, (word)&n, 0, 0) != -22 ||
        call(459, 2, (word)&jetsam, (word)"testname", (word)&n, 0, 0)) return 73;
    limit = 0;
    if (call(532, 1, (word)&resource, (word)&limit, (word)&n, 0, 0) != -22 ||
        call(458, 3, (word)&resource, 0, 0, 0, 0) != -16 ||
        call(458, 2, (word)&resource, 0, 0, 0, 0) ||
        call(458, 2, (word)&resource, 0, 0, 0, 0) != -37 ||
        call(458, 3, (word)&resource, 0, 0, 0, 0) ||
        call(458, 3, (word)&resource, 0, 0, 0, 0) != -3) return 74;
    return 0;
}

static int memory_profile(void) {
    const char product[] = "hw.jetsam_properties_product_type", key[] = "hw.mempath";
    const char path[] = "/test/policy";
    char buf[64];
    word n = sizeof buf;
    long found = call(274, (word)product, sizeof product - 1, (word)buf, (word)&n, 0, 0);
    if (!found) {
        if (!n || n > sizeof buf || buf[n - 1] || output(1, buf, n) != (long)n) return 68;
        if (call(274, (word)product, sizeof product - 1, 0, 0, (word)path, sizeof path) != -1) return 69;
    } else if (found != -2) return 70;
    n = sizeof buf;
    if (call(274, (word)key, sizeof key - 1, 0, 0, (word)path, sizeof path - 1) ||
        call(274, (word)key, sizeof key - 1, (word)buf, (word)&n, 0, 0) ||
        n != sizeof path || !equal(buf, path)) return 71;
    return 0;
}

int main(int argc, char **argv, char **envp, char **apple) {
    (void)envp;
    if (argc != 1 || !argv[0] || argv[1]) return 1;
    long pid = call(20, 0, 0, 0, 0, 0, 0);
    int init = pid == 1;
    if (pid < 1 || call(39, 0, 0, 0, 0, 0, 0) != !init) return 2;
    // PROC_SELFSET_THREADNAME accepts 63 bytes without a trailing NUL.
    const char name[] = "012345678901234567890123456789012345678901234567890123456789012";
    if (call(336, 5, pid, 2, 0, (word)name, sizeof name - 1) ||
        call(336, 5, pid, 2, 0, (word)name, sizeof name) != -63 ||
        call(336, 5, pid + 1, 2, 0, (word)name, 1) != -22 ||
        call(336, 5, pid, 2, 0, 0, 1) != -14 ||
        call(336, 5, pid, 2, 0, 0, 0)) return 76;
    unsigned uid = init ? 0 : 501;
    if (call(24, 0, 0, 0, 0, 0, 0) != uid || call(25, 0, 0, 0, 0, 0, 0) != uid ||
        call(47, 0, 0, 0, 0, 0, 0) != uid || call(43, 0, 0, 0, 0, 0, 0) != uid) return 3;

    // task_info(TASK_AUDIT_TOKEN) must report the same credentials as BSD.
    unsigned task = call(-28, 0, 0, 0, 0, 0, 0), reply = call(-26, 0, 0, 0, 0, 0, 0);
    unsigned audit[8];
    if (!task_audit_token(audit) || audit[5] != pid || !audit[7] ||
        (init && (audit[0] != ~0u || audit[6]))) return 4;
    for (int i = 1; i <= 4; ++i)
        if (audit[i] != uid) return 5;
    if (init) {
        unsigned receive = 0;
        if (call(-16, task, 1, (word)&receive, 0, 0, 0) ||
            call(-21, task, receive, receive, 20, 0, 0)) return 77;
        unsigned message[32] = {19, 24, receive, 0, 0, 996};
        if (call(-31, (word)message, 0x03000003, 24, sizeof message, receive, 0) ||
            message[5] != 996 || message[7] != 52) return 77;
        for (unsigned i = 0; i < 8; ++i)
            if (message[11 + i] != audit[i]) return 77;
        if (call(-25, task, receive, -1, 0, 0, 0)) return 77;
    }
    // Only an ordinary app inherits the host's bootstrap service.
    unsigned bootstrap = get_special(task, reply, task_bootstrap);
    if (bootstrap == ~0u || (bootstrap == 0) != init) return 6;
    int error = session(pid);
    if (error) return error;
    if (init && (error = special_ports(task, reply))) return error;
    if (init && (error = registered_ports(task, reply))) return error;

    char path[1024];
    if (call(336, 2, pid, 11, 0, (word)path, sizeof path) || !equal(path, argv[0])) return 7;
    if (!equal(*apple, init ? "executable_path=/sbin/launchd" : "executable_path=/App/launchd")) return 8;
    if (!equal(path, *apple + sizeof("executable_path=") - 1)) return 9;
    long fd = call(5, (word)path, 0, 0, 0, 0, 0);
    if (fd < 3 || call(92, fd, 50, (word)path, 0, 0, 0) || !equal(path, argv[0])) return 10;
    if (call(5, (word)path, 1, 0, 0, 0, 0) != -30) return 11;
    if (init && call(5, (word)"/App", 0, 0, 0, 0, 0) != -2) return 12;
    if (init && (error = memory_profile())) return error;
    if (init && (error = coalition_lifecycle())) return error;
    if (init && call(33, (word)path, 1, 0, 0, 0, 0)) return 75;
    if (init && (error = boot_volumes(fd))) return error;
    if (init && (error = boot_files(fd))) return error;
    return output(1, &pid, sizeof pid) == sizeof pid ? 0 : 13;
}
