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
// The control path owns endpoint transitions. Never hold this lock while
// calling into the framework, joining a thread or running a render callback.
extern void os_unfair_lock_lock(uint32_t *), os_unfair_lock_unlock(uint32_t *);
static uint32_t sessionLock;
// Either a RemoteIO unit or an AVAudioPlayer owns the output endpoint.
static void *owner;
static _Atomic unsigned preferredRate = 48000;
static _Atomic double preferredSeconds;
static unsigned sessionRate, sessionCapacity;
static _Atomic _Bool ambient;
static _Bool sessionActive;
static _Bool diagnostics;
static unsigned sliceFrames(unsigned hz, unsigned limit) {
    double request = preferredSeconds * hz;
    if (request <= 0 || request >= limit) return limit;
    return request < 1 ? 1 : (unsigned)(request + .5);
}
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
        unsigned limit = sliceFrames(rate, u->limit);
        if (!room || (preferredSeconds > 0 && limit > 0 && limit <= u->capacity / 2 && (unsigned)room < limit)) {
            usleep(2000);
            continue;
        }
        unsigned n = (unsigned)room < limit ? (unsigned)room : limit;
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
        // Pace real-time callbacks once at least a quarter of the ring buffer
        // is filled so startup/recovery fill immediately while steady-state
        // playback stays in lockstep with the producer mixer thread.
        unsigned remaining = (unsigned)room > n ? (unsigned)room - n : 0;
        if (preferredSeconds > 0 && u->running && remaining <= u->capacity - u->capacity / 4)
            usleep(1000);
    }
    LOG("stopped callbacks=%u submitted=%llu nonzero=%llu error=%d\n", calls, sent, nonzero, error);
    u->running = 0;
    return 0;
}
static _Bool releaseEndpoint(void) {
    if (sessionRate && iuwp_audio_output(0, 0, 0)) return 0;
    sessionRate = sessionCapacity = 0;
    return 1;
}
static _Bool openEndpoint(unsigned hz) {
    if (sessionRate == hz) return 1;
    if (owner || !releaseEndpoint()) return 0;
    int size = iuwp_audio_output(0, 0, hz);
    if (size <= 0) return 0;
    sessionRate = hz;
    sessionCapacity = size;
    return 1;
}
static int initialize(Unit *u) {
    if (!u->enabled || !u->callback.render) return failedInit;
    os_unfair_lock_lock(&sessionLock);
    if (owner || !openEndpoint((unsigned)u->format.rate)) {
        int status = owner == u ? 0 : owner ? cannotDoNow : failedInit;
        os_unfair_lock_unlock(&sessionLock);
        return status;
    }
    owner = u;
    u->capacity = sessionCapacity;
    u->initialized = 1;
    os_unfair_lock_unlock(&sessionLock);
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
    os_unfair_lock_lock(&sessionLock);
    u->initialized = 0;
    owner = 0;
    rc = !releaseEndpoint();
    os_unfair_lock_unlock(&sessionLock);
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
    u->format = (Format){preferredRate, 'lpcm', floatPCM | packed | planar, 4, 1, 4, 2, 32, 0};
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
        LOG("format rate=%.0f channels=%u flags=%x bits=%u bytes=%u\n", f.rate, f.channels, f.flags, f.bits, f.frameBytes);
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
extern Class objc_getClass(const char *);
extern void *class_getInstanceMethod(Class, SEL);
extern void *method_setImplementation(void *, void *);
@interface NSString
- (_Bool)isEqualToString:(id)other;
@end
static _Bool (*systemCategory)(id, SEL, id, unsigned long, id *);
static _Bool (*systemActive)(id, SEL, _Bool, id *);
static id (*systemGetCategory)(id, SEL);
static unsigned long (*systemOptions)(id, SEL);
static double (*systemRate)(id, SEL), (*systemDuration)(id, SEL);
static double (*systemPreferredDuration)(id, SEL);
static _Bool (*systemSetDuration)(id, SEL, double, id *);
static double (*systemPreferredRate)(id, SEL);
static _Bool (*systemSetRate)(id, SEL, double, id *);

// Shared WASAPI mixes output with other applications. Leave recording,
// exclusive categories and unsupported routing requests with AVFAudio.
static _Bool setCategory(id self, SEL cmd, id category, unsigned long options, id *error) {
    if (!(options & ~1ul) && [(NSString *)category isEqualToString:@"AVAudioSessionCategoryAmbient"]) {
        // Selecting a category does not activate the session or open hardware.
        ambient = 1;
        return 1;
    }
    _Bool ok = systemCategory(self, cmd, category, options, error);
    if (ok) {
        os_unfair_lock_lock(&sessionLock);
        ambient = sessionActive = 0;
        if (!owner) releaseEndpoint();
        os_unfair_lock_unlock(&sessionLock);
    }
    return ok;
}
static id getCategory(id self, SEL cmd) {
    return ambient ? @"AVAudioSessionCategoryAmbient" : systemGetCategory(self, cmd);
}
static unsigned long getOptions(id self, SEL cmd) {
    return ambient ? 1 : systemOptions(self, cmd);
}
static _Bool activate(id self, SEL cmd, _Bool active, id *error) {
    if (!ambient) return systemActive(self, cmd, active, error);
    os_unfair_lock_lock(&sessionLock);
    _Bool ok = active ? (owner || openEndpoint(preferredRate)) : (!owner && releaseEndpoint());
    if (ok) sessionActive = active;
    os_unfair_lock_unlock(&sessionLock);
    if (!ok) return systemActive(self, cmd, active, error);
    LOG("session active=%d\n", active);
    return 1;
}
static double rate(id self, SEL cmd) {
    os_unfair_lock_lock(&sessionLock);
    unsigned hz = sessionRate;
    os_unfair_lock_unlock(&sessionLock);
    return ambient && hz ? (double)hz : systemRate(self, cmd);
}
static double getPreferredRate(id self, SEL cmd) {
    return ambient ? (double)preferredRate : systemPreferredRate(self, cmd);
}
static _Bool setRate(id self, SEL cmd, double value, id *error) {
    if (!ambient || !(value >= 8000 && value <= 192000) || (unsigned)value != value)
        return systemSetRate(self, cmd, value, error);
    os_unfair_lock_lock(&sessionLock);
    // Inactive sessions and live units apply the preference on next open.
    unsigned previous = sessionRate;
    _Bool ok = !sessionActive || owner || openEndpoint((unsigned)value);
    if (ok) preferredRate = (unsigned)value;
    else if (previous) openEndpoint(previous);
    os_unfair_lock_unlock(&sessionLock);
    if (!ok) return systemSetRate(self, cmd, value, error);
    LOG("session preferred rate=%.0f\n", value);
    return 1;
}
static double duration(id self, SEL cmd) {
    os_unfair_lock_lock(&sessionLock);
    unsigned hz = sessionRate, capacity = sessionCapacity;
    os_unfair_lock_unlock(&sessionLock);
    return ambient && hz ? (double)sliceFrames(hz, capacity) / hz : systemDuration(self, cmd);
}
static double getPreferredDuration(id self, SEL cmd) {
    return ambient && preferredSeconds > 0 ? preferredSeconds : systemPreferredDuration(self, cmd);
}
static _Bool setDuration(id self, SEL cmd, double value, id *error) {
    if (!ambient || !(value > 0 && value <= 1.0)) return systemSetDuration(self, cmd, value, error);
    preferredSeconds = value;
    LOG("session preferred duration=%.6f\n", value);
    return 1;
}
static void installSession(void) {
    Class cls = objc_getClass("AVAudioSession");
    if (!cls || systemCategory) return;
    void *category = class_getInstanceMethod(cls, @selector(setCategory:withOptions:error:));
    void *active = class_getInstanceMethod(cls, @selector(setActive:error:));
    void *get = class_getInstanceMethod(cls, @selector(category));
    void *options = class_getInstanceMethod(cls, @selector(categoryOptions));
    void *sample = class_getInstanceMethod(cls, @selector(sampleRate));
    void *buffer = class_getInstanceMethod(cls, @selector(IOBufferDuration));
    void *preferred = class_getInstanceMethod(cls, @selector(preferredIOBufferDuration));
    void *setBuffer = class_getInstanceMethod(cls, @selector(setPreferredIOBufferDuration:error:));
    void *preferredHz = class_getInstanceMethod(cls, @selector(preferredSampleRate));
    void *setHz = class_getInstanceMethod(cls, @selector(setPreferredSampleRate:error:));
    if (!category || !active || !get || !options || !sample || !buffer || !preferred || !setBuffer ||
        !preferredHz || !setHz) return;
    systemPreferredRate = method_setImplementation(preferredHz, getPreferredRate);
    systemSetRate = method_setImplementation(setHz, setRate);
    systemPreferredDuration = method_setImplementation(preferred, getPreferredDuration);
    systemSetDuration = method_setImplementation(setBuffer, setDuration);
    systemGetCategory = method_setImplementation(get, getCategory);
    systemOptions = method_setImplementation(options, getOptions);
    systemRate = method_setImplementation(sample, rate);
    systemDuration = method_setImplementation(buffer, duration);
    systemActive = method_setImplementation(active, activate);
    systemCategory = method_setImplementation(category, setCategory);
}
#include "audio_player.h"

void iuwp_install_audio(_Bool trace) {
    diagnostics = trace;
    const Description remote = {'auou', 'rioc', 'appl', 0, 0};
    // Register in this process only. The system implementation stays enumerable.
    void *component = AudioComponentRegister(&remote, @"iNT: Windows Output", 0x20000, factory);
    LOG("registration=%d\n", component != 0);
    if (component) installSession();
    installPlayer();
}
