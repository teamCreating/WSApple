// SPDX-License-Identifier: GPL-3.0-or-later
// Output-only AudioComponent plug-in for the per-application presentation service.
#include "present.h"
#include <stdint.h>
#include <stddef.h>

extern void *calloc(size_t, size_t);
extern void free(void *);
extern void *memcpy(void *, const void *, size_t);
extern void *memset(void *, int, size_t);
extern int pthread_create(void **, const void *, void *(*)(void *), void *);
extern int pthread_join(void *, void **);
extern void *pthread_self(void);
extern int usleep(unsigned);
extern uint64_t mach_absolute_time(void);
extern long write(int, const void *, size_t);
extern int snprintf(char *, size_t, const char *, ...);

// AudioComponentPlugInInterface and AudioUnitProperties on Darwin LP64.
typedef struct { uint32_t type, subtype, manufacturer, flags, mask; } Description;
typedef void (*Method)(void);
typedef struct {
    int (*open)(void *, void *);
    int (*close)(void *);
    Method (*lookup)(int16_t);
    void *reserved;
} Interface;
extern void *AudioComponentRegister(const Description *, const void *, unsigned, void *(*)(const Description *));
typedef struct {
    double rate;
    uint32_t format, flags, packetBytes, packetFrames, frameBytes, channels, bits, reserved;
} Format;
typedef struct { uint32_t channels, bytes; void *data; } Buffer;
typedef struct { uint32_t count; Buffer buffers[2]; } BufferList;
typedef struct {
    double sample;
    uint64_t host;
    double scalar;
    uint64_t word;
    uint32_t smpte[6], flags, reserved;
} TimeStamp;
typedef struct {
    int (*render)(void *, unsigned *, const TimeStamp *, unsigned, unsigned, BufferList *);
    void *context;
} Callback;
_Static_assert(sizeof(Format) == 40 && sizeof(TimeStamp) == 64 && offsetof(TimeStamp, flags) == 56, "Core Audio ABI");

enum { global = 0, input = 1, output = 2, sampleRate = 2, streamFormat = 8, elementCount = 11,
       maxFrames = 14, renderCallback = 23, enableIO = 2003, isRunning = 2001 };
enum { floatPCM = 1, bigEndian = 2, signedInteger = 4, packed = 8, planar = 32, silence = 16 };
enum { paramErr = -50, invalidProperty = -10879, invalidElement = -10877, uninitialized = -10867,
       formatUnsupported = -10868, initializedErr = -10849, cannotDoNow = -10863, failedInit = -10875 };

typedef struct {
    Interface plugin;
    Format format;
    Callback callback;
    unsigned limit, capacity;
    _Bool initialized, enabled;
    _Atomic _Bool running;
    void *thread;
    float scratch[IUWP_AUDIO_MAX_FRAMES * 2];
    float stereo[IUWP_AUDIO_MAX_FRAMES * 2];
} Unit;
static _Atomic(Unit *) owner;
static _Bool diagnostics;
#define LOG(...) do { if (diagnostics) { char line[192]; int n = snprintf(line, sizeof line, "iUWPAudio " __VA_ARGS__); \
    if (n > 0 && (size_t)n < sizeof line) write(2, line, n); } } while (0)

static _Bool supported(Format f) {
    if (!(f.rate >= 8000 && f.rate <= 192000) || (unsigned)f.rate != f.rate || f.format != 'lpcm' ||
        !f.channels || f.channels > 2 || f.packetFrames != 1 || f.packetBytes != f.frameBytes ||
        f.flags & ~(floatPCM | signedInteger | packed | planar)) return 0;
    unsigned type = f.flags & (floatPCM | signedInteger);
    if (!((type == floatPCM && f.bits == 32) || (type == signedInteger && f.bits == 16))) return 0;
    return f.frameBytes == (f.bits / 8) * (f.flags & planar ? 1 : f.channels);
}

static int renderBlock(Unit *u, unsigned frames, uint64_t offset) {
    Format f = u->format;
    unsigned planes = f.flags & planar ? f.channels : 1;
    unsigned bytes = f.frameBytes * frames;
    BufferList list = {.count = planes};
    memset(u->scratch, 0, bytes * planes);
    for (unsigned p = 0; p < planes; ++p)
        list.buffers[p] = (Buffer){f.channels / planes, bytes, (uint8_t *)u->scratch + p * bytes};
    TimeStamp when = {.sample = (double)offset, .host = mach_absolute_time(), .flags = 3};
    unsigned flags = 0;
    int result = u->callback.render(u->callback.context, &flags, &when, 0, frames, &list);
    if (result) return result;
    if (flags & silence) {
        memset(u->stereo, 0, frames * 2 * sizeof(float));
        return 0;
    }
    if (list.count != planes) return paramErr;
    for (unsigned p = 0; p < planes; ++p) {
        Buffer b = list.buffers[p];
        if (b.channels != f.channels / planes || b.bytes < bytes || !b.data) return paramErr;
    }
    for (unsigned c = 0; c < 2; ++c) {
        unsigned channel = c % f.channels;
        Buffer b = list.buffers[channel % planes];
        for (unsigned i = 0; i < frames; ++i) {
            unsigned index = i * b.channels + channel / planes;
            u->stereo[i * 2 + c] = f.flags & floatPCM ? ((float *)b.data)[index]
                                                     : ((int16_t *)b.data)[index] / 32768.f;
        }
    }
    return 0;
}

static void *pump(void *context) {
    Unit *u = context;
    unsigned rate = (unsigned)u->format.rate;
    uint64_t sent = 0, nonzero = 0;
    unsigned calls = 0;
    int error = 0;
    while (u->running) {
        int room = iuwp_audio_output(0, 0, rate);
        if (room < 0) { error = failedInit; break; }
        if (!room) { usleep(2000); continue; }
        unsigned n = (unsigned)room < u->limit ? (unsigned)room : u->limit;
        error = renderBlock(u, n, sent);
        if (error) break;
        ++calls;
        for (unsigned at = 0; at < n;) {
            int wrote = iuwp_audio_output(u->stereo + 2 * at, n - at, rate);
            if (wrote < 0) { error = failedInit; break; }
            if (!wrote) { if (!u->running) break; usleep(2000); continue; }
            for (int i = 0; i < wrote; ++i) {
                unsigned k = 2 * (at + i);
                if (u->stereo[k] != 0 || u->stereo[k+1] != 0) ++nonzero;
            }
            at += wrote;
            sent += wrote;
        }
        if (error) break;
        if (calls == 1 || calls == 32)
            LOG("callbacks=%u submitted=%llu nonzero=%llu\n", calls, sent, nonzero);
    }
    LOG("stopped callbacks=%u submitted=%llu nonzero=%llu error=%d\n", calls, sent, nonzero, error);
    u->running = 0;
    return 0;
}
static int initialize(Unit *u) {
    if (u->initialized) return 0;
    if (!u->enabled || !u->callback.render) return failedInit;
    Unit *empty = 0;
    if (!__c11_atomic_compare_exchange_strong(&owner, &empty, u, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return cannotDoNow;
    int size = iuwp_audio_output(0, 0, (unsigned)u->format.rate);
    if (size <= 0) { owner = 0; return failedInit; }
    u->capacity = size;
    u->initialized = 1;
    LOG("initialized rate=%u channels=%u flags=%x bits=%u capacity=%u\n", (unsigned)u->format.rate,
        u->format.channels, u->format.flags, u->format.bits, u->capacity);
    return 0;
}
static int stop(Unit *u) {
    if (!u->thread) return 0;
    if (pthread_self() == u->thread) return cannotDoNow;
    u->running = 0;
    if (pthread_join(u->thread, 0)) return cannotDoNow;
    u->thread = 0;
    return 0;
}
static int uninitialize(Unit *u) {
    int rc = stop(u);
    if (rc || !u->initialized) return rc;
    u->initialized = 0;
    rc = iuwp_audio_output(0, 0, 0);
    owner = 0;
    return rc ? failedInit : 0;
}
static int start(Unit *u) {
    if (!u->initialized) return uninitialized;
    if (u->running) return 0;
    if (stop(u)) return cannotDoNow;
    u->running = 1;
    if (pthread_create(&u->thread, 0, pump, u)) { u->running = 0; u->thread = 0; return failedInit; }
    return 0;
}
static int openUnit(void *self, void *instance) {
    (void)instance;
    Unit *u = self;
    u->format = (Format){48000, 'lpcm', floatPCM | packed | planar, 4, 1, 4, 2, 32, 0};
    u->limit = IUWP_AUDIO_MAX_FRAMES;
    u->enabled = 1;
    LOG("opened\n");
    return 0;
}
static int closeUnit(void *self) {
    int rc = uninitialize(self);
    if (!rc) free(self);
    return rc;
}
static int propertyInfo(Unit *u, unsigned id, unsigned scope, unsigned bus, unsigned *size, unsigned char *writable) {
    (void)u;
    if (bus > 1) return invalidElement;
    unsigned bytes = sizeof(unsigned);
    _Bool set = 0;
    if (id == enableIO && ((scope == output && !bus) || (scope == input && bus))) set = 1;
    else if (bus) return invalidElement;
    else if (id == streamFormat && (scope == input || scope == output)) { bytes = sizeof(Format); set = scope == input; }
    else if (id == sampleRate) { bytes = sizeof(double); set = scope != output; }
    else if (id == renderCallback && (scope == input || scope == global)) { bytes = sizeof(Callback); set = 1; }
    else if (id == maxFrames && scope == global) set = 1;
    else if (id != isRunning && id != elementCount) return invalidProperty;
    if (size) *size = bytes;
    if (writable) *writable = set;
    return 0;
}
static int setProperty(Unit *u, unsigned id, unsigned scope, unsigned bus, const void *data, unsigned size) {
    LOG("set id=%u scope=%u bus=%u size=%u\n", id, scope, bus, size);
    unsigned bytes;
    unsigned char writable;
    int rc = propertyInfo(u, id, scope, bus, &bytes, &writable);
    if (rc) return rc;
    if (!writable) return -10865;
    if (!data || size != bytes) return paramErr;
    if (u->initialized) return initializedErr;
    if (id == renderCallback) memcpy(&u->callback, data, bytes);
    else if (id == streamFormat || id == sampleRate) {
        Format f = u->format;
        if (id == streamFormat) memcpy(&f, data, bytes);
        else memcpy(&f.rate, data, bytes);
        if (!supported(f)) return formatUnsupported;
        u->format = f;
    } else {
        unsigned value;
        memcpy(&value, data, bytes);
        if (id == maxFrames) {
            if (!value || value > IUWP_AUDIO_MAX_FRAMES) return paramErr;
            u->limit = value;
        } else if (id == enableIO) {
            if (value > 1 || (bus && value)) return paramErr;
            if (!bus) u->enabled = value;
        } else return invalidProperty;
    }
    return 0;
}
static int getProperty(Unit *u, unsigned id, unsigned scope, unsigned bus, void *data, unsigned *size) {
    LOG("get id=%u scope=%u bus=%u\n", id, scope, bus);
    unsigned bytes;
    int rc = propertyInfo(u, id, scope, bus, &bytes, 0);
    if (rc) return rc;
    if (!data || !size || *size < bytes) return paramErr;
    *size = bytes;
    if (id == streamFormat) memcpy(data, &u->format, bytes);
    else if (id == sampleRate) memcpy(data, &u->format.rate, bytes);
    else if (id == renderCallback) memcpy(data, &u->callback, bytes);
    else {
        unsigned value = id == isRunning ? u->running : id == maxFrames ? u->limit :
                         id == elementCount ? 2 : (!bus && u->enabled);
        memcpy(data, &value, bytes);
    }
    return 0;
}
static Method lookup(int16_t selector) {
    switch (selector) {
        case 1: return (Method)initialize;
        case 2: return (Method)uninitialize;
        case 3: return (Method)propertyInfo;
        case 4: return (Method)getProperty;
        case 5: return (Method)setProperty;
        case 0x201: return (Method)start;
        case 0x202: return (Method)stop;
        default: return 0;
    }
}
static void *factory(const Description *description) {
    (void)description;
    Unit *u = calloc(1, sizeof *u);
    if (u) u->plugin = (Interface){openUnit, closeUnit, lookup, 0};
    return u;
}
void iuwp_install_audio(_Bool trace) {
    diagnostics = trace;
    const Description remote = {'auou', 'rioc', 'appl', 0, 0};
    // Register in this process only. The system implementation stays enumerable.
    void *component = AudioComponentRegister(&remote, @"iNT: Windows Output", 0x20000, factory);
    LOG("registration=%d\n", component != 0);
}
