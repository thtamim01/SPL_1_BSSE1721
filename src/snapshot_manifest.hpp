#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace folderflow
{
inline constexpr std::size_t snapshotMaxEntries = 65536;
inline constexpr std::size_t snapshotMaxBytes = 16 * 1024 * 1024;
struct SnapshotEntry
{
    std::string path;
    bool directory = false;
    std::uint64_t file = 0;
    std::uint64_t version = 0;
    std::uint64_t versionChecksum = 0;
};

struct SnapshotManifest
{
    std::uint64_t id = 0;
    std::uint64_t created = 0;
    std::vector<SnapshotEntry> entries;
    std::uint64_t checksum = 0;
};

using SnapshotPathDecoder = std::optional<std::filesystem::path> (*)(std::string_view);
bool snapshotPathLess(std::string_view left, std::string_view right);
std::size_t snapshotEntrySize(const SnapshotEntry& entry);
bool validateSnapshotTree(const SnapshotManifest& manifest, SnapshotPathDecoder decodePath);
bool snapshotManifestFits(const SnapshotManifest& manifest);
std::optional<std::string> serializeSnapshot(const SnapshotManifest& manifest, SnapshotPathDecoder decodePath);
std::optional<SnapshotManifest> parseSnapshot(std::string_view bytes, std::uint64_t expectedId,
                                              SnapshotPathDecoder decodePath);
}
