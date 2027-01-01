#pragma once
#include "types.hpp"
#include <stdexcept>

namespace iuwp {
class Memory {
public:
    // Exclusive engine handoff while the loader prepares host-only state.
    // The owner must also join on exception before releasing guest memory.
    struct StartupTranslation {
        virtual void grant() = 0;
        virtual void finish() = 0;
        virtual ~StartupTranslation() = default;
    };
    virtual void map(uint64_t base, uint64_t length, unsigned prot, Bytes data) = 0;
    virtual void unmap(uint64_t base, uint64_t length) = 0;
    virtual void protect(uint64_t base, uint64_t length, unsigned prot) = 0;
    virtual void read(uint64_t base, void* data, size_t length) = 0;
    virtual void write(uint64_t base, const void* data, size_t length) = 0;
    virtual bool onStack(uint64_t, uint64_t) const { return false; }
    virtual bool hasThreadPointer() const { return false; }
    virtual bool canMapGuestCode() const { return false; }
    virtual bool canPageIn() const { return false; }
    // Requires a data fault callback before every first CPU access.
    virtual bool canFaultAnonymous() const { return false; }
    // Drop cached writable translations before returning a private page's
    // footprint credit. Backends without a translation cache need no work.
    virtual void rearmWrite(uint64_t) {}
    // Return true only when the backend installed this exact dyld page.
    virtual bool mapImmutableCachePage(uint64_t) { return false; }
    virtual bool supportsSharedFiles() const { return false; }
    virtual void mapShared(uint64_t, uint64_t, unsigned, void*) {
        throw std::runtime_error("shared file mapping unavailable");
    }
    virtual bool supportsPthreads() const { return false; }
    virtual bool threadState(size_t, ArmThreadState64&) { return false; }
    virtual bool supportsChildWait() const { return false; }
    virtual void threadPointer(uint64_t) { throw std::runtime_error("guest TLS unavailable"); }
    virtual ~Memory() = default;
};
}
