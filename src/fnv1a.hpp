#pragma once

#include <cstdint>
#include <string_view>

namespace folderflow
{
inline constexpr std::uint64_t fnv1aOffset = 14695981039346656037ULL;

inline std::uint64_t appendFnv1a(std::uint64_t hash, std::string_view bytes)
{
    for (unsigned char byte : bytes)
    {
        hash ^= byte;
        hash *= 1099511628211ULL;
    }
    return hash;
}
}
