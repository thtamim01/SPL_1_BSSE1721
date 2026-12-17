#include "snapshot_manifest.hpp"

#include "fnv1a.hpp"

#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace folderflow
{
namespace
{
constexpr std::string_view header = "FOLDERFLOW_SNAPSHOT 1";
constexpr std::string_view checksumField = "MANIFEST_FNV64 ";
constexpr std::size_t maxPathBytes = 4 * 32767;

bool number(std::string_view token, unsigned base, std::uint64_t& value)
{
    if (token.empty() || (base == 16 && token.size() != 16) ||
        (base == 10 && token.size() > 1 && token.front() == '0'))
        return false;
    value = 0;
    for (char ch : token)
    {
        unsigned digit;
        if (ch >= '0' && ch <= '9')
            digit = static_cast<unsigned>(ch - '0');
        else if (base == 16 && ch >= 'a' && ch <= 'f')
            digit = static_cast<unsigned>(ch - 'a' + 10);
        else
            return false;
        if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / base)
            return false;
        value = value * base + digit;
    }
    return true;
}

std::string hex(std::uint64_t value)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string result(16, '0');
    for (std::size_t index = result.size(); index > 0; --index)
    {
        result[index - 1] = digits[value & 15];
        value >>= 4;
    }
    return result;
}

std::string manifestHeader(const SnapshotManifest& manifest)
{
    std::size_t directories = 0;
    for (const auto& entry : manifest.entries)
        if (entry.directory)
            ++directories;
    return std::string(header) + "\nSNAPSHOT " + hex(manifest.id) + "\nCREATED_FILETIME " +
           std::to_string(manifest.created) + "\nDIRECTORIES " + std::to_string(directories) +
           "\nFILES " + std::to_string(manifest.entries.size() - directories) + '\n';
}

std::string_view field(std::string_view line, std::string_view prefix)
{
    return line.substr(0, prefix.size()) == prefix ? line.substr(prefix.size()) : std::string_view{};
}

std::string_view takeLine(std::string_view& remaining)
{
    const auto end = remaining.find('\n');
    if (end == remaining.npos)
        return {};
    const auto line = remaining.substr(0, end);
    remaining.remove_prefix(end + 1);
    return line;
}

bool parseEntry(std::string_view line, SnapshotEntry& entry)
{
    entry.directory = line.substr(0, 4) == "DIR ";
    const auto row = field(line, entry.directory ? "DIR \"" : "FILE \"");
    const auto quote = row.find('"');
    if (quote == row.npos || quote == 0 || quote > maxPathBytes)
        return false;
    entry.path = row.substr(0, quote);
    const auto ids = row.substr(quote + 1);
    if (entry.directory)
        return ids.empty();
    return ids.size() == 51 && ids[0] == ' ' && ids[17] == ' ' && ids[34] == ' ' &&
           number(ids.substr(1, 16), 16, entry.file) && entry.file != 0 &&
           number(ids.substr(18, 16), 16, entry.version) && entry.version != 0 &&
           number(ids.substr(35, 16), 16, entry.versionChecksum);
}

struct OrdinalPathLess
{
    bool operator()(const std::filesystem::path& left, const std::filesystem::path& right) const
    {
#ifdef _WIN32
        const int order = CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE);
        if (order == 0)
            throw std::runtime_error("Could not compare snapshot paths.");
        return order == CSTR_LESS_THAN;
#else
        return left.native() < right.native();
#endif
    }
};
}

bool snapshotPathLess(std::string_view left, std::string_view right)
{
    std::size_t i = 0;
    while (i < left.size() && i < right.size() && left[i] == right[i])
        ++i;
    if (i == left.size() || i == right.size())
        return left.size() < right.size();
    return static_cast<unsigned char>(left[i]) < static_cast<unsigned char>(right[i]);
}

bool validateSnapshotTree(const SnapshotManifest& manifest, SnapshotPathDecoder decodePath)
{
    std::map<std::filesystem::path, bool, OrdinalPathLess> paths;
    std::string_view previous;
    for (const auto& entry : manifest.entries)
    {
        if ((!previous.empty() && !snapshotPathLess(previous, entry.path)) ||
            entry.path.empty() || entry.path.size() > maxPathBytes)
            return false;
        const auto path = decodePath(entry.path);
        if (!path || path->generic_u8string() != entry.path)
            return false;
        const auto parent = path->parent_path();
        if (!parent.empty())
        {
            const auto found = paths.find(parent);
            if (found == paths.end() || !found->second || found->first.native() != parent.native())
                return false;
        }
        if (!paths.emplace(*path, entry.directory).second)
            return false;
        previous = entry.path;
    }
    return true;
}

bool snapshotManifestFits(const SnapshotManifest& manifest)
{
    if (manifest.entries.size() > snapshotMaxEntries)
        return false;
    std::size_t size = manifestHeader(manifest).size() + 4 + checksumField.size() + 17;
    for (const auto& entry : manifest.entries)
    {
        const auto rowSize = snapshotEntrySize(entry);
        if (entry.path.size() > maxPathBytes || rowSize > snapshotMaxBytes - size)
            return false;
        size += rowSize;
    }
    return true;
}

std::size_t snapshotEntrySize(const SnapshotEntry& entry)
{
    return entry.path.size() + (entry.directory ? 7U : 59U);
}

std::optional<std::string> serializeSnapshot(const SnapshotManifest& manifest, SnapshotPathDecoder decodePath)
{
    if (manifest.id == 0 || !snapshotManifestFits(manifest) || !validateSnapshotTree(manifest, decodePath))
        return {};
    std::string bytes = manifestHeader(manifest);
    for (const auto& entry : manifest.entries)
    {
        if (!entry.directory && (entry.file == 0 || entry.version == 0))
            return {};
        bytes += (entry.directory ? "DIR \"" : "FILE \"") + entry.path + '"';
        if (!entry.directory)
            bytes += ' ' + hex(entry.file) + ' ' + hex(entry.version) + ' ' + hex(entry.versionChecksum);
        bytes += '\n';
    }
    bytes += "END\n";
    bytes += std::string(checksumField) + hex(appendFnv1a(fnv1aOffset, bytes)) + '\n';
    return bytes;
}

std::optional<SnapshotManifest> parseSnapshot(std::string_view bytes, std::uint64_t expectedId,
                                              SnapshotPathDecoder decodePath)
{
    if (bytes.size() > snapshotMaxBytes)
        return {};
    auto rest = bytes;
    SnapshotManifest result;
    std::uint64_t directories = 0;
    std::uint64_t files = 0;
    if (takeLine(rest) != header || !number(field(takeLine(rest), "SNAPSHOT "), 16, result.id) ||
        result.id == 0 || result.id != expectedId ||
        !number(field(takeLine(rest), "CREATED_FILETIME "), 10, result.created) ||
        !number(field(takeLine(rest), "DIRECTORIES "), 10, directories) ||
        !number(field(takeLine(rest), "FILES "), 10, files) ||
        directories > snapshotMaxEntries || files > snapshotMaxEntries - directories)
        return {};
    std::uint64_t remainingDirs = directories;
    std::uint64_t remainingFiles = files;
    for (std::uint64_t index = 0; index < directories + files; ++index)
    {
        SnapshotEntry entry{};
        if (!parseEntry(takeLine(rest), entry))
            return {};
        auto& remaining = entry.directory ? remainingDirs : remainingFiles;
        if (remaining == 0)
            return {};
        --remaining;
        result.entries.push_back(std::move(entry));
    }
    if (takeLine(rest) != "END")
        return {};
    const auto body = bytes.substr(0, bytes.size() - rest.size());
    if (!number(field(takeLine(rest), checksumField), 16, result.checksum) || !rest.empty() ||
        result.checksum != appendFnv1a(fnv1aOffset, body) || !validateSnapshotTree(result, decodePath))
        return {};
    return result;
}
}
