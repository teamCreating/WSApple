#pragma once
#include <cstdint>
#include <string_view>

namespace iuwp::mobile {
inline constexpr std::string_view mobileContainers = "/private/var/mobile/Containers/Data/Application/";
inline constexpr bool containerUuid(std::string_view path) {
    if (path.size() != 36) return false;
    for (std::size_t i = 0; i < path.size(); ++i) {
        auto c = path[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'F')) return false;
    }
    return true;
}

inline bool applicationContainer(std::string_view path) {
    return path.starts_with(mobileContainers) && containerUuid(path.substr(mobileContainers.size()));
}
inline constexpr std::string_view pluginContainers = "/private/var/mobile/Containers/Data/PluginKitPlugin/";
inline bool pluginContainer(std::string_view path) {
    return path.starts_with(pluginContainers) && containerUuid(path.substr(pluginContainers.size()));
}

// The original mobile account on this image is a member of these groups.
// Validate the supplied list only. Never synthesize supplementary groups.
inline bool mobileGroups(const auto& credentials) {
    if (!credentials.valid() || credentials.uid != 501 || credentials.gid != 501) return false;
    for (uint32_t i = 1; i < credentials.groupCount; ++i) {
        auto g = credentials.groups[i];
        if (g != 250 && g != 286 && g != 299) return false;
        for (uint32_t j = 1; j < i; ++j) if (credentials.groups[j] == g) return false;
    }
    return true;
}
} // namespace iuwp::mobile
