#pragma once
#include "../loader/image.hpp"
#include "../runtime/mounts.hpp"

namespace iuwp {
// Decide before mapping executable pages or calling any guest initializer.
// A standalone Mach-O can use the native ABI even with a private data home.
inline const char* translationReason(const Image& image, const Mounts& paths) {
    if (image.viaDyld || image.cache || !paths.interpreter.empty() || !paths.cache.empty())
        return "dyld startup and shared caches require the translated backend";
    if (image.arm64e || image.auth || image.interpreterArm64e)
        return "ARM64e requires the translated backend";
    if (paths.systemMode() || paths.applicationChild || paths.supervised || !paths.sysroot.empty())
        return "system services require the translated backend";
    if (paths.instructionLimit || paths.timeoutMs || paths.execBudget)
        return "execution limits require the translated backend";
    if (paths.network != NetworkMode::off || !paths.spawnHelpers.empty())
        return "asynchronous services require the translated backend";
    if (paths.present || !paths.runtime.empty() || paths.interactive)
        return "window sessions require the translated backend";
    if (std::ranges::none_of(image.instructions, [&](auto code) {
        return image.entry >= code.base && code.size >= 4 && image.entry - code.base <= code.size - 4;
    })) return "native execution requires a declared code entry";
    return nullptr;
}
}
