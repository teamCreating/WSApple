// A small dynamically linked ARM64 editor. Only keystrokes cross the data
// volume. The document, undo positions and the original IPC handle stay here.
#include "../iNT/tests/guest/calls.h"

extern int getpid(void), usleep(unsigned);
extern int snprintf(char *, word, const char *, ...);
extern int strcmp(const char *, const char *), strncmp(const char *, const char *, word);
extern word strlen(const char *), mach_absolute_time(void);
extern void *memcpy(void *, const void *, word);

static int ready(void) {
    return output(1, "READY\n", 6) == 6;
}

#if defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
#define COMMAND_DIR "/Data"
extern unsigned bootstrap_port, mach_reply_port(void);
extern int bootstrap_look_up(unsigned, const char *, unsigned *);
extern int mach_msg(void *, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned);

typedef struct {
    unsigned bits, size, remote, local, voucher, id;
    word challenge, instance;
} Message;
typedef union {
    Message body;
    unsigned char receive[sizeof(Message) + 64]; // Header, payload and Mach trailer.
} Packet;
enum {
    send = 1, receive = 2, timeout = 0x100,
    copy_send = 19, make_send_once = 21, move_send_once = 18,
    request = 77, response = 78
};

// Use the launchd XPC listener check-in protocol supported by iNT. The
// legacy bootstrap_check_in API issues a different request on iOS 27.
static unsigned check_in(const char *name) {
    struct Request {
        unsigned bits, size, remote, local, voucher, id;
        unsigned magic, version, dictionary, bytes, count;
        struct { char key[8]; unsigned type, low, high; } options[3];
        char key[8];
        unsigned string, length;
        char name[128];
    };
    union { struct Request request; unsigned words[128]; } packet;
    word length = strlen(name) + 1;
    unsigned reply = mach_reply_port();
    if (!reply || length > sizeof packet.request.name) return 0;
    packet.request = (struct Request){
        copy_send | (make_send_once << 8), 0, bootstrap_port, reply, 0, 0x40000325,
        0x40585043, 5, 0xf000, 0, 4,
        {{"type", 0x4000, 6, 0}, {"handle", 0x4000, 0, 0}, {"flags", 0x4000, 0, 0}},
        "name", 0x9000, (unsigned)length, ""
    };
    memcpy(packet.request.name, name, length);
    packet.request.size = __builtin_offsetof(struct Request, name) + ((length + 3) & ~3ul);
    packet.request.bytes = packet.request.size - __builtin_offsetof(struct Request, count);
    if (mach_msg(&packet, send | receive | timeout, packet.request.size, sizeof packet, reply, 5000, 0))
        return 0;
    unsigned *m = packet.words;
    return m[1] >= 40 && m[3] == reply && m[6] == 1 && m[9] == (16u << 16) ? m[7] : 0;
}

static int echo(const char *name) {
    unsigned port = check_in(name);
    if (!port || !ready()) return 11;
    word instance = mach_absolute_time();
    for (;;) {
        Packet packet;
        if (mach_msg(&packet, receive, 0, sizeof packet, port, 0, 0)) return 12;
        Message *m = &packet.body;
        if (m->size != sizeof *m || m->id != request || !m->remote || m->local != port) return 13;
        *m = (Message){move_send_once, sizeof *m, m->remote, 0, 0, response, m->challenge + 1, instance};
        if (mach_msg(m, send, sizeof *m, 0, 0, 0, 0)) return 14;
    }
}

typedef struct {
    unsigned handle, reply;
    word instance;
} Connection;

static int connect(Connection *c, const char *name) {
    c->reply = mach_reply_port();
    return c->reply && !bootstrap_look_up(bootstrap_port, name, &c->handle) && c->handle;
}

static int exchange(Connection *c) {
    word value = mach_absolute_time();
    Packet packet = {{copy_send | (make_send_once << 8), sizeof(Message), c->handle, c->reply,
                      0, request, value, 0}};
    if (mach_msg(&packet, send | receive | timeout, sizeof(Message), sizeof packet, c->reply, 5000, 0))
        return 0;
    Message *m = &packet.body;
    if (m->size != sizeof *m || m->id != response || m->local != c->reply ||
        m->challenge != value + 1 || !m->instance) return 0;
    if (!c->instance) c->instance = m->instance;
    return m->instance == c->instance;
}

#else
#define COMMAND_DIR "/private/tmp"
extern unsigned notify_register_check(const char *, int *), notify_set_state(int, word);
extern unsigned notify_get_state(int, word *);

typedef struct {
    int handle;
    word previous;
} Connection;

static int connect(Connection *c, const char *name) {
    // The self.* prefix would only exercise an in-process notification.
    return strncmp(name, "self.", 5) && !notify_register_check(name, &c->handle);
}

static int exchange(Connection *c) {
    word state;
    if (c->previous && (notify_get_state(c->handle, &state) || state != c->previous)) return 0;
    c->previous = mach_absolute_time();
    return !notify_set_state(c->handle, c->previous) &&
           !notify_get_state(c->handle, &state) && state == c->previous;
}

// The second application and its service have separate notifyd registrations.
// The client posts an odd challenge. Only its service publishes the even reply.
static int serve(int token) {
    if (notify_set_state(token, 0) || !ready()) return 2;
    for (;;) {
        word state;
        if (notify_get_state(token, &state)) return 7;
        if ((state & 1) && notify_set_state(token, state + 1)) return 8;
        usleep(20000);
    }
}

static int request_reply(int token) {
    word challenge = mach_absolute_time() | 1;
    if (notify_set_state(token, challenge)) return 0;
    for (unsigned i = 0; i < 250; ++i) {
        word reply;
        if (notify_get_state(token, &reply)) return 0;
        if (reply == challenge + 1) return 1;
        usleep(20000);
    }
    return 0;
}
#endif

// Commands are published atomically by rename. Delete each input before
// applying it so a restarted guest cannot replay the editor history.
static int command(unsigned n, char *input, word capacity) {
    char path[64];
    snprintf(path, sizeof path, COMMAND_DIR "/edit-%u", n);
    long fd;
    while ((fd = call(5, (word)path, 0, 0, 0, 0, 0)) == -2) usleep(20000);
    if (fd < 0) return 0;
    long len = call(3, fd, (word)input, capacity, 0, 0, 0);
    if (call(6, fd, 0, 0, 0, 0, 0) || len <= 0 || (word)len >= capacity ||
        call(10, (word)path, 0, 0, 0, 0, 0)) return 0;
    while (len && (input[len - 1] == '\n' || input[len - 1] == '\r')) --len;
    input[len] = 0;
    return 1;
}

static int editor(Connection *c) {
    char text[1024] = "", input[1024], line[1200];
    word undo[64], length = 0;
    unsigned depth = 0;
    if (!exchange(c) || !ready()) return 21;
    for (unsigned round = 1; ; ++round) {
        if (!command(round, input, sizeof input)) return 22;
        if (!strcmp(input, "quit")) return 0;
        if (!strncmp(input, "append ", 7)) {
            word bytes = strlen(input + 7);
            if (!bytes || depth == sizeof undo / sizeof *undo || bytes >= sizeof text - length) return 23;
            undo[depth++] = length;
            memcpy(text + length, input + 7, bytes + 1);
            length += bytes;
        } else if (!strcmp(input, "undo")) {
            if (!depth) return 24;
            length = undo[--depth];
            text[length] = 0;
        } else if (strcmp(input, "check")) return 25;
        if (!exchange(c)) return 26;
        int size = snprintf(line, sizeof line, "pid=%d connection=%u round=%u depth=%u text=%s\n",
                            getpid(), (unsigned)c->handle, round, depth, text);
        if (size <= 0 || (word)size >= sizeof line || output(1, line, size) != size) return 27;
    }
}

int main(int argc, char **argv) {
    if (argc < 2) return 1;
    const char *mode = argv[1];
    if (!strcmp(mode, "crash")) __builtin_trap();
    if (!strcmp(mode, "stall")) for (;;) usleep(100000);
    Connection c = {0};
#if defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
    if (argc == 3 && !strcmp(mode, "echo")) return echo(argv[2]);
#endif
    if (!strcmp(mode, "ready")) {
#if !defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
        if (argc == 3) return connect(&c, argv[2]) ? serve(c.handle) : 2;
#endif
        if (!ready()) return 3;
        for (;;) usleep(100000);
    }
    if (argc != 3 || !connect(&c, argv[2])) return 4;
    if (!strcmp(mode, "editor")) return editor(&c);
    if (strcmp(mode, "client")) return 5;
#if defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
    return exchange(&c) ? 0 : 6;
#else
    return request_reply(c.handle) ? 0 : 6;
#endif
}
