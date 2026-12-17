#include "version_store.hpp"

#include <istream>
#include <ostream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "fnv1a.hpp"
#include "protected_paths.hpp"
#include "scanner.hpp"
#include "snapshot_manifest.hpp"

#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <map>
#include <new>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#endif

namespace folderflow
{
#ifdef _WIN32
namespace
{
namespace fs = std::filesystem;
using Id = std::uint64_t;
using BucketFingerprint = std::uint64_t (*)(std::uint64_t);
using BeforeRestorePublish = void (*)(const fs::path&);
struct VersionOptions
{
    BucketFingerprint bucketFingerprint = [](std::uint64_t value) { return value; };
    BeforeRestorePublish beforeRestorePublish = nullptr;
};
constexpr std::string_view storeHeader = "FOLDERFLOW_VERSION_STORE 1\n";
constexpr std::string_view snapshotGuard = "FOLDERFLOW_SNAPSHOT_STORE 1\n";
constexpr std::string_view manifestHeader = "FOLDERFLOW_VERSION 1";
constexpr std::size_t chunkSize = 1024 * 1024;
constexpr std::uint64_t maxChunksPerVersion = 262144;
constexpr std::size_t manifestLimit = 32767 * 4 + 4096 + 48 * maxChunksPerVersion;

enum class PathKind { missing, directory, file, unsafe };

class Handle
{
public:
    explicit Handle(HANDLE value = INVALID_HANDLE_VALUE) : value_(value) {}
    ~Handle() { close(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept
        : value_(std::exchange(other.value_, INVALID_HANDLE_VALUE)) {}
    Handle& operator=(Handle&& other) noexcept
    {
        if (this != &other)
        {
            close();
            value_ = std::exchange(other.value_, INVALID_HANDLE_VALUE);
        }
        return *this;
    }

    explicit operator bool() const { return value_ != INVALID_HANDLE_VALUE; }
    HANDLE get() const { return value_; }
    bool close()
    {
        return !*this || CloseHandle(std::exchange(value_, INVALID_HANDLE_VALUE));
    }

private:
    HANDLE value_;
};

PathKind pathKind(const fs::path& path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        const DWORD error = GetLastError();
        return (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
                   ? PathKind::missing : PathKind::unsafe;
    }
    if (attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE))
        return PathKind::unsafe;
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) ? PathKind::directory : PathKind::file;
}

bool fileInformation(const Handle& handle, BY_HANDLE_FILE_INFORMATION& info, bool internal = false)
{
    return handle && GetFileType(handle.get()) == FILE_TYPE_DISK &&
           GetFileInformationByHandle(handle.get(), &info) &&
           !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT |
                                      FILE_ATTRIBUTE_DEVICE)) &&
           (!internal || info.nNumberOfLinks == 1);
}

fs::path finalPath(const Handle& handle, DWORD volumeFormat)
{
    const DWORD flags = FILE_NAME_NORMALIZED | volumeFormat;
    const DWORD capacity = GetFinalPathNameByHandleW(handle.get(), nullptr, 0, flags);
    if (capacity == 0)
        return {};
    std::wstring path(capacity, L'\0');
    const DWORD length = GetFinalPathNameByHandleW(handle.get(), path.data(), capacity, flags);
    if (length == 0 || length >= capacity)
        return {};
    path.resize(length);
    return fs::path(path);
}

std::optional<fs::path> utf8Path(std::string_view bytes)
{
    if (bytes.empty() || bytes.size() > INT_MAX || bytes.find('\0') != bytes.npos)
        return {};
    const auto length = static_cast<int>(bytes.size());
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(),
                                          length, nullptr, 0);
    if (count == 0)
        return {};
    std::wstring decoded(count, L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(),
                            length, decoded.data(), count) != count)
        return {};
    return fs::path(decoded);
}

enum class RelativePathUse { input, stored, lookup };

std::optional<fs::path> relativePath(std::string_view bytes, RelativePathUse use = RelativePathUse::input)
{
    if (bytes.empty() || (use == RelativePathUse::stored && bytes.find('\\') != bytes.npos))
        return {};
    fs::path relative;
    while (true)
    {
        const auto separator = bytes.find_first_of("/\\");
        const auto part = utf8Path(bytes.substr(0, separator));
        if (!part || part->has_root_path() || part->has_parent_path() ||
            !isOrdinaryPathComponent(*part))
            return {};
        // Old manifests can contain names that were reserved for restore only in 5.4.
        if (isProtectedName(*part) && (use == RelativePathUse::input || !isRestoreTemporaryName(*part)))
            return {};
        relative /= *part;
        if (separator == bytes.npos)
            return relative;
        bytes.remove_prefix(separator + 1);
    }
}

struct Root
{
    fs::path path;
    fs::path volumePath;
};

std::optional<Root> resolveRoot(const fs::path& input)
{
    if (input.empty() || (input.has_root_path() && !input.is_absolute()))
        return {};
    const auto absolute = input.is_absolute() ? input : fs::current_path() / input;
    auto directory = absolute.root_path();
    const auto drive = directory.root_name().native();
    if (drive.size() != 2 || drive[1] != L':' ||
        GetDriveTypeW(directory.c_str()) != DRIVE_FIXED || pathKind(directory) != PathKind::directory)
        return {};

    for (const auto& part : absolute.relative_path())
    {
        if (part.empty() || part == ".")
            continue;
        if (part == "..")
        {
            if (directory != absolute.root_path())
                directory = directory.parent_path();
            continue;
        }
        directory /= part;
        if (!isOrdinaryPathComponent(part) || isProtectedName(part) ||
            pathKind(directory) != PathKind::directory)
            return {};
    }
    const Handle handle(CreateFileW(directory.c_str(), FILE_READ_ATTRIBUTES,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING,
                                   FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    wchar_t system[16]{};
    if (!handle || !GetFileInformationByHandle(handle.get(), &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        !GetVolumeInformationByHandleW(handle.get(), nullptr, 0, nullptr, nullptr, nullptr, system, 16) ||
        std::wstring_view(system) != L"NTFS")
        return {};

    const auto resolved = finalPath(handle, VOLUME_NAME_DOS);
    auto volumePath = finalPath(handle, VOLUME_NAME_GUID);
    const auto& dos = resolved.native();
    if (dos.size() < 7 || dos.compare(0, 4, LR"(\\?\)") != 0 || dos[5] != L':' ||
        volumePath.empty() || hasProtectedComponent(resolved))
        return {};
    if (volumePath.has_relative_path() && volumePath.filename().empty())
        volumePath = volumePath.parent_path();
    return Root{fs::path(dos.substr(4)), volumePath};
}

std::optional<fs::path> sourcePath(const Root& root, const fs::path& relative)
{
    auto current = root.path;
    for (auto it = relative.begin(); it != relative.end(); ++it)
    {
        current /= *it;
        if (pathKind(current) != (std::next(it) == relative.end() ? PathKind::file : PathKind::directory))
            return {};
    }
    return current;
}

std::optional<fs::path> capturedPath(const Root& root, const Handle& source)
{
    const auto target = finalPath(source, VOLUME_NAME_GUID);
    if (target.empty() || hasProtectedComponent(target))
        return {};
    const auto match = std::mismatch(root.volumePath.begin(), root.volumePath.end(),
                                     target.begin(), target.end());
    if (match.first != root.volumePath.end() || match.second == target.end())
        return {};
    fs::path relative;
    for (auto part = match.second; part != target.end(); ++part)
        relative /= *part;
    return relativePath(relative.generic_u8string(), RelativePathUse::stored);
}

bool parseNumber(std::string_view token, unsigned base, std::uint64_t& result)
{
    if (token.empty() || (base == 16 && token.size() != 16))
        return false;
    result = 0;
    for (char ch : token)
    {
        unsigned digit;
        if (ch >= '0' && ch <= '9')
            digit = static_cast<unsigned>(ch - '0');
        else if (base == 16 && ch >= 'a' && ch <= 'f')
            digit = static_cast<unsigned>(ch - 'a' + 10);
        else
            return false;
        if (result > (std::numeric_limits<std::uint64_t>::max() - digit) / base)
            return false;
        result = result * base + digit;
    }
    return true;
}

std::optional<Id> parseId(std::string_view token)
{
    Id id = 0;
    if (!parseNumber(token, 16, id) || id == 0)
        return {};
    return id;
}

std::string hexId(Id id)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string hex(16, '0');
    for (auto it = hex.rbegin(); it != hex.rend(); ++it)
    {
        *it = digits[id & 15];
        id >>= 4;
    }
    return hex;
}

std::optional<Id> nextId(Id greatest)
{
    if (greatest == std::numeric_limits<Id>::max())
        return {};
    return greatest + 1;
}

struct Chunk
{
    Id id;
    std::uint64_t length;
    std::uint64_t fingerprint;
};

struct Content
{
    std::vector<Chunk> chunks;
    std::uint64_t fingerprint = fnv1aOffset;
};

struct Version
{
    Id file = 0;
    Id number = 0;
    fs::path path;
    std::uint64_t size = 0;
    std::uint64_t modified = 0;
    std::optional<Content> content;
    std::uint64_t manifestChecksum = 0;
};

struct ChunkReference
{
    Chunk chunk;
    std::uint64_t count = 0;
};

struct Catalog
{
    std::map<Id, std::map<Id, Version>> histories;
    std::map<Id, ChunkReference> references;
};

std::uint64_t chunkCount(std::uint64_t size)
{
    return size / chunkSize + (size % chunkSize != 0);
}

std::string serializeManifest(const Version& record)
{
    std::string body = std::string(manifestHeader) + "\nFILE " + hexId(record.file) +
        "\nVERSION " + hexId(record.number) + "\nPATH \"" + record.path.generic_u8string() +
        "\"\nNAME \"" + record.path.filename().generic_u8string() + "\"\nSIZE " +
        std::to_string(record.size) + "\nMTIME_FILETIME " + std::to_string(record.modified) +
        "\n";
    if (record.content)
    {
        body += "CONTENT CHUNKED\nCHUNK_SIZE 1048576\nCHUNKS " +
                std::to_string(record.content->chunks.size()) + '\n';
        for (const auto& chunk : record.content->chunks)
            body += "CHUNK " + hexId(chunk.id) + ' ' + std::to_string(chunk.length) +
                    ' ' + hexId(chunk.fingerprint) + '\n';
        body += "FILE_FNV64 " + hexId(record.content->fingerprint) + '\n';
    }
    else
        body += "CONTENT METADATA_ONLY\n";
    body += "END\n";
    return body + "MANIFEST_FNV64 " + hexId(appendFnv1a(fnv1aOffset, body)) + '\n';
}

class ManifestLines
{
public:
    explicit ManifestLines(std::string_view bytes) : remaining_(bytes) {}

    std::string_view line()
    {
        const auto end = remaining_.find('\n');
        if (end == remaining_.npos)
            return {};
        const auto result = remaining_.substr(0, end);
        remaining_.remove_prefix(end + 1);
        return result;
    }

    std::string_view field(std::string_view prefix)
    {
        const auto value = line();
        if (value.substr(0, prefix.size()) != prefix)
            return {};
        return value.substr(prefix.size());
    }

    std::string_view quoted(std::string_view prefix)
    {
        const auto value = field(prefix);
        if (value.size() < 3 || value.front() != '"' || value.back() != '"')
            return {};
        return value.substr(1, value.size() - 2);
    }

    std::size_t remaining() const { return remaining_.size(); }

private:
    std::string_view remaining_;
};

bool parseContent(ManifestLines& lines, Version& record)
{
    std::uint64_t count = 0;
    if (lines.line() != "CHUNK_SIZE 1048576" ||
        !parseNumber(lines.field("CHUNKS "), 10, count) ||
        count != chunkCount(record.size) || count > maxChunksPerVersion)
        return false;
    auto& content = record.content.emplace();
    std::uint64_t remaining = record.size;
    for (std::uint64_t index = 0; index < count; ++index)
    {
        const auto row = lines.field("CHUNK ");
        const auto lengthEnd = row.find(' ', 17);
        if (row.size() < 19 || row[16] != ' ' || lengthEnd == row.npos)
            return false;
        const auto id = parseId(row.substr(0, 16));
        Chunk chunk{};
        if (!id || !parseNumber(row.substr(17, lengthEnd - 17), 10, chunk.length) ||
            chunk.length != std::min<std::uint64_t>(remaining, chunkSize) ||
            !parseNumber(row.substr(lengthEnd + 1), 16, chunk.fingerprint))
            return false;
        chunk.id = *id;
        content.chunks.push_back(chunk);
        remaining -= chunk.length;
    }
    return remaining == 0 && parseNumber(lines.field("FILE_FNV64 "), 16, content.fingerprint) &&
           (count != 0 || content.fingerprint == fnv1aOffset);
}

std::optional<Version> parseManifest(std::string_view bytes, Id file, Id number)
{
    ManifestLines lines(bytes);
    if (lines.line() != manifestHeader || parseId(lines.field("FILE ")) != file ||
        parseId(lines.field("VERSION ")) != number)
        return {};

    const auto path = relativePath(lines.quoted("PATH "), RelativePathUse::stored);
    const auto name = lines.quoted("NAME ");
    Version record{};
    record.file = file;
    record.number = number;
    if (!path || path->filename().generic_u8string() != name ||
        !parseNumber(lines.field("SIZE "), 10, record.size) ||
        !parseNumber(lines.field("MTIME_FILETIME "), 10, record.modified))
        return {};
    const auto kind = lines.line();
    if ((kind == "CONTENT CHUNKED" ? !parseContent(lines, record) :
         kind != "CONTENT METADATA_ONLY") || lines.line() != "END")
        return {};

    const auto body = bytes.substr(0, bytes.size() - lines.remaining());
    std::uint64_t checksum = 0;
    if (!parseNumber(lines.field("MANIFEST_FNV64 "), 16, checksum) ||
        lines.remaining() != 0 || appendFnv1a(fnv1aOffset, body) != checksum)
        return {};
    record.path = *path;
    record.manifestChecksum = checksum;
    return record;
}

std::optional<std::string> readBoundedFile(const Handle& file, std::size_t limit)
{
    std::string bytes;
    std::array<char, 4096> block;
    for (;;)
    {
        DWORD read = 0;
        if (!ReadFile(file.get(), block.data(), static_cast<DWORD>(block.size()), &read, nullptr) ||
            read > limit - bytes.size())
            return {};
        if (read == 0)
            return bytes;
        bytes.append(block.data(), read);
    }
}

std::optional<std::string> readInternalFile(const fs::path& path, std::size_t limit)
{
    const Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                 OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!fileInformation(file, info, true))
        return {};
    return readBoundedFile(file, limit);
}

std::optional<std::string> readMetadataFile(const fs::path& path)
{
    return readInternalFile(path, manifestLimit);
}

bool isStagingName(std::string_view name)
{
    if (name.size() != 42 || name.substr(0, 6) != "stage-" || name.substr(38) != ".tmp")
        return false;
    std::uint64_t high, low;
    return parseNumber(name.substr(6, 16), 16, high) && parseNumber(name.substr(22, 16), 16, low);
}

std::string randomToken(std::random_device& random)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string token(32, '0');
    for (auto& digit : token)
        digit = digits[random() & 15];
    return token;
}

fs::path writeStagingFile(const fs::path& staging, std::string_view bytes)
{
    std::random_device random;
    for (int attempt = 0; attempt < 16; ++attempt)
    {
        const auto path = staging / ("stage-" + randomToken(random) + ".tmp");
        Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!file)
        {
            const auto error = GetLastError();
            if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS)
                continue;
            return {};
        }
        DWORD written = 0;
        if (!WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
            written != bytes.size() || !FlushFileBuffers(file.get()) || !file.close())
            return {};
        return path;
    }
    return {};
}

bool publishFile(const fs::path& temporary, const fs::path& destination)
{
    return MoveFileExW(temporary.c_str(), destination.c_str(), 0) != 0;
}

enum class StoreState { missing, ready, invalid };
enum class ChunkInspection { save, report };

std::uint64_t joinWords(DWORD high, DWORD low)
{
    return (static_cast<std::uint64_t>(high) << 32) | low;
}

bool checkedAdd(std::uint64_t& total, std::uint64_t value)
{
    if (value > std::numeric_limits<std::uint64_t>::max() - total)
        return false;
    total += value;
    return true;
}

struct ChunkInventory
{
    Id greatest = 0;
    std::uint64_t referenced = 0;
    std::uint64_t orphans = 0;
    std::uint64_t lengthMismatches = 0;
    std::uint64_t referencedBytes = 0;
    std::uint64_t orphanBytes = 0;
};

class Store
{
public:
    StoreState open(const Root& root, bool create, std::ostream& errors)
    {
        for (const auto& entry : fs::directory_iterator(root.path))
        {
            if (!isVersionDirectoryName(entry.path().filename()))
                continue;
            if (!path_.empty() || pathKind(entry.path()) != PathKind::directory)
            {
                errors << "The version storage directory is ambiguous or unsafe.\n";
                return StoreState::invalid;
            }
            path_ = entry.path();
        }

        const bool newStore = path_.empty();
        if (newStore)
        {
            if (!create)
                return StoreState::missing;
            path_ = root.path / versionDirectoryName;
            if (!CreateDirectoryW(path_.c_str(), nullptr))
            {
                errors << "Could not exclusively create the version store.\n";
                return StoreState::invalid;
            }
        }
        const auto lockPath = path_ / "store.lock";
        lock_ = Handle(CreateFileW(lockPath.c_str(), newStore ? GENERIC_WRITE : GENERIC_READ,
                                   0, nullptr, newStore ? CREATE_NEW : OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        const auto lockError = lock_ ? ERROR_SUCCESS : GetLastError();
        BY_HANDLE_FILE_INFORMATION info{};
        if (!fileInformation(lock_, info, true))
        {
            errors << (lockError == ERROR_SHARING_VIOLATION ? "The version store is busy.\n" :
                      "The version store lock is missing or unsafe.\n");
            return StoreState::invalid;
        }
        if ((newStore && !initialize()) || !validLayout())
        {
            errors << "The version store layout is invalid, incomplete or unsupported.\n";
            return StoreState::invalid;
        }
        return StoreState::ready;
    }

    bool loadCatalog(Catalog& catalog, std::ostream& errors) const
    {
        for (const auto& directory : fs::directory_iterator(files()))
        {
            const auto fileId = parseId(directory.path().filename().generic_u8string());
            if (!fileId || pathKind(directory.path()) != PathKind::directory)
            {
                errors << "Invalid history directory: " << directory.path().filename().generic_u8string() << '\n';
                return false;
            }
            auto& versions = catalog.histories[*fileId];
            for (const auto& entry : fs::directory_iterator(directory.path()))
            {
                const auto leaf = entry.path().filename();
                const auto id = leaf.extension() == ".ffv" ? parseId(leaf.stem().generic_u8string())
                                                           : std::nullopt;
                const auto contents = id ? readMetadataFile(entry.path()) : std::nullopt;
                auto record = contents ? parseManifest(*contents, *fileId, *id) : std::nullopt;
                if (!record || !registerReferences(*record, catalog) ||
                    !versions.emplace(*id, std::move(*record)).second)
                {
                    errors << "Invalid, unreadable or unsupported version manifest: "
                           << directory.path().filename().generic_u8string() << '/'
                           << leaf.generic_u8string() << '\n';
                    return false;
                }
            }
        }
        return true;
    }

    fs::path files() const { return path_ / "files"; }
    fs::path staging() const { return path_ / "staging"; }
    fs::path chunks() const { return path_ / "chunks"; }
    fs::path snapshots() const { return path_ / "snapshots"; }

    std::optional<bool> snapshotState() const
    {
        const auto directory = pathKind(snapshots());
        const auto guard = path_ / "snapshot.guard";
        if (directory == PathKind::missing && pathKind(guard) == PathKind::missing)
            return false;
        if (directory == PathKind::directory && readInternalFile(guard, snapshotGuard.size()) == snapshotGuard)
            return true;
        return {};
    }

    bool activateSnapshots() const
    {
        const auto active = snapshotState();
        if (!active)
            return false;
        if (*active)
            return true;
        if (!CreateDirectoryW(snapshots().c_str(), nullptr))
            return false;
        const auto pending = writeStagingFile(staging(), snapshotGuard);
        return !pending.empty() && readInternalFile(pending, snapshotGuard.size()) == snapshotGuard &&
               publishFile(pending, path_ / "snapshot.guard");
    }

    bool prepareChunks() const
    {
        return pathKind(chunks()) == PathKind::directory || CreateDirectoryW(chunks().c_str(), nullptr);
    }

    std::optional<ChunkInventory> inspectChunks(const Catalog& catalog, ChunkInspection purpose,
                                                std::ostream& errors) const
    {
        ChunkInventory inventory;
        if (!catalog.references.empty())
            inventory.greatest = catalog.references.rbegin()->first;
        const auto kind = pathKind(chunks());
        if (kind == PathKind::missing && catalog.references.empty())
            return inventory;
        if (kind != PathKind::directory)
        {
            errors << "The chunk directory is missing or unsafe.\n";
            return {};
        }

        const bool saving = purpose == ChunkInspection::save;
        const DWORD access = saving ? GENERIC_READ : FILE_READ_ATTRIBUTES;
        const DWORD sharing = saving ? FILE_SHARE_READ : FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        for (const auto& entry : fs::directory_iterator(chunks()))
        {
            const auto leaf = entry.path().filename();
            const auto id = leaf.extension() == ".bin" ? parseId(leaf.stem().generic_u8string())
                                                       : std::nullopt;
            const Handle file(CreateFileW(entry.path().c_str(), access, sharing,
                                          nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            BY_HANDLE_FILE_INFORMATION info{};
            if (!id || !fileInformation(file, info, true))
            {
                errors << "Invalid or unreadable chunk object: " << leaf.generic_u8string() << '\n';
                return {};
            }
            const auto length = joinWords(info.nFileSizeHigh, info.nFileSizeLow);
            if (saving && (length == 0 || length > chunkSize))
            {
                errors << "Invalid chunk object length: " << leaf.generic_u8string() << '\n';
                return {};
            }
            const auto reference = catalog.references.find(*id);
            const bool referenced = reference != catalog.references.end();
            auto& count = referenced ? inventory.referenced : inventory.orphans;
            auto& bytes = referenced ? inventory.referencedBytes : inventory.orphanBytes;
            ++count;
            if (!saving && !checkedAdd(bytes, length))
            {
                errors << "Chunk payload byte total is out of range.\n";
                return {};
            }
            if (referenced && reference->second.chunk.length != length)
            {
                if (saving)
                {
                    errors << "Stored chunk length differs from the manifest: " << hexId(*id) << '\n';
                    return {};
                }
                ++inventory.lengthMismatches;
            }
            inventory.greatest = std::max(inventory.greatest, *id);
        }
        if (saving && inventory.referenced != catalog.references.size())
        {
            errors << "One or more manifest chunk objects are missing.\n";
            return {};
        }
        return inventory;
    }

    bool registerReferences(const Version& record, Catalog& catalog) const
    {
        if (!record.content)
            return true;
        if (pathKind(chunks()) != PathKind::directory)
            return false;
        for (const auto& chunk : record.content->chunks)
        {
            const auto [entry, inserted] = catalog.references.try_emplace(chunk.id, ChunkReference{chunk});
            auto& reference = entry->second;
            if ((!inserted && (reference.chunk.length != chunk.length ||
                               reference.chunk.fingerprint != chunk.fingerprint)) ||
                reference.count == std::numeric_limits<std::uint64_t>::max())
                return false;
            ++reference.count;
        }
        return true;
    }

private:
    bool initialize() const
    {
        if (!CreateDirectoryW(files().c_str(), nullptr) || !CreateDirectoryW(staging().c_str(), nullptr))
            return false;
        const auto pending = writeStagingFile(staging(), storeHeader);
        return !pending.empty() && readMetadataFile(pending) == storeHeader &&
               publishFile(pending, path_ / "store.ffv");
    }

    bool validLayout() const
    {
        if (pathKind(files()) != PathKind::directory || pathKind(staging()) != PathKind::directory ||
            readMetadataFile(path_ / "store.ffv") != storeHeader)
            return false;
        const auto chunkKind = pathKind(chunks());
        if (chunkKind != PathKind::missing && chunkKind != PathKind::directory)
            return false;
        if (!snapshotState())
            return false;

        for (const auto& entry : fs::directory_iterator(path_))
        {
            const auto name = entry.path().filename();
            if (name != "files" && name != "staging" && name != "chunks" &&
                name != "store.ffv" && name != "store.lock" && name != "snapshots" && name != "snapshot.guard")
                return false;
        }
        for (const auto& entry : fs::directory_iterator(staging()))
        {
            if (!isStagingName(entry.path().filename().generic_u8string()))
                return false;
            const Handle pending(CreateFileW(entry.path().c_str(), FILE_READ_ATTRIBUTES,
                                             FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                             FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            BY_HANDLE_FILE_INFORMATION info{};
            if (!fileInformation(pending, info, true))
                return false;
        }
        return true;
    }

    fs::path path_;
    Handle lock_;
};

using SnapshotCatalog = std::map<Id, SnapshotManifest>;

std::optional<fs::path> snapshotPath(std::string_view text)
{
    auto path = relativePath(text, RelativePathUse::stored);
    if (!path || path->native().size() > 32767 || hasProtectedComponent(*path))
        return {};
    for (const auto& component : *path)
    {
        if (component.native().size() > 255)
            return {};
        for (const auto character : component.native())
            if (character >= 0x7f && character <= 0x9f)
                return {};
    }
    return path;
}

const Version* resolveSnapshotVersion(const SnapshotEntry& entry, const Catalog& catalog)
{
    const auto history = catalog.histories.find(entry.file);
    if (history == catalog.histories.end())
        return nullptr;
    const auto version = history->second.find(entry.version);
    if (version == history->second.end() || !version->second.content ||
        version->second.manifestChecksum != entry.versionChecksum ||
        version->second.path.generic_u8string() != entry.path)
        return nullptr;
    return &version->second;
}

bool validateSnapshotPins(const SnapshotManifest& snapshot, const Catalog& catalog, std::ostream& errors)
{
    for (const auto& entry : snapshot.entries)
    {
        if (!entry.directory && !resolveSnapshotVersion(entry, catalog))
        {
            errors << "Invalid snapshot pin in " << hexId(snapshot.id) << " for " << entry.path
                   << " (" << hexId(entry.file) << '/' << hexId(entry.version) << ").\n";
            return false;
        }
    }
    return true;
}

bool loadSnapshots(const Store& store, const Catalog& catalog, SnapshotCatalog& snapshots, std::ostream& errors)
{
    const auto active = store.snapshotState();
    if (!active)
    {
        errors << "Snapshot storage is incomplete or unsafe.\n";
        return false;
    }
    if (!*active)
        return true;
    for (const auto& slot : fs::directory_iterator(store.snapshots()))
    {
        const auto leaf = slot.path().filename();
        const auto id = parseId(leaf.generic_u8string());
        if (!id || pathKind(slot.path()) != PathKind::directory)
        {
            errors << "Invalid snapshot slot: " << leaf.generic_u8string() << ".\n";
            return false;
        }
        const auto final = slot.path() / "snapshot.ffs";
        for (const auto& entry : fs::directory_iterator(slot.path()))
        {
            if (entry.path().filename() != final.filename())
            {
                errors << "Unexpected object in snapshot slot " << hexId(*id) << ".\n";
                return false;
            }
        }
        const auto bytes = readInternalFile(final, snapshotMaxBytes);
        auto snapshot = bytes ? parseSnapshot(*bytes, *id, snapshotPath) : std::nullopt;
        if (!snapshot)
        {
            errors << "Invalid, unreadable or incomplete snapshot manifest in slot " << hexId(*id) << ".\n";
            return false;
        }
        if (!validateSnapshotPins(*snapshot, catalog, errors) ||
            !snapshots.emplace(*id, std::move(*snapshot)).second)
            return false;
    }
    Id previous = 0;
    for (const auto& entry : snapshots)
    {
        if (entry.first - previous != 1)
        {
            errors << "The snapshot catalog has a missing slot before " << hexId(entry.first) << ".\n";
            return false;
        }
        previous = entry.first;
    }
    return true;
}

struct CaptureSource
{
    Handle file;
    fs::path relative;
};

int openCaptureSource(const Root& root, const fs::path& requested, CaptureSource& source,
                      std::ostream& errors)
{
    const auto path = sourcePath(root, requested);
    if (!path)
    {
        errors << "Choose an existing ordinary file with no linked path components.\n";
        return 1;
    }
    source.file = Handle(CreateFileW(path->c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!fileInformation(source.file, info))
    {
        errors << "Could not open the selected file for a stable metadata capture.\n";
        return 2;
    }
    const auto relative = capturedPath(root, source.file);
    if (!relative)
    {
        errors << "The file resolves outside the selected root or inside protected data.\n";
        return 1;
    }
    source.relative = *relative;
    return 0;
}

bool storeChunk(const Store& store, const Chunk& chunk, std::string_view bytes)
{
    const auto pending = writeStagingFile(store.staging(), bytes);
    return !pending.empty() && readInternalFile(pending, bytes.size()) == bytes &&
           publishFile(pending, store.chunks() / (hexId(chunk.id) + ".bin"));
}

bool sameChunkBytes(std::string_view stored, std::string_view incoming)
{
    if (stored.size() != incoming.size())
        return false;
    for (std::size_t i = 0; i < stored.size(); ++i)
        if (stored[i] != incoming[i])
            return false;
    return true;
}

class ChunkPool
{
public:
    ChunkPool(const Store& store, const Catalog& catalog, Id greatest, BucketFingerprint bucketFingerprint)
        : store_(store), catalog_(catalog), greatest_(greatest), bucketFingerprint_(bucketFingerprint) {}

    bool prepare()
    {
        if (prepared_)
            return true;
        if (!store_.prepareChunks())
            return false;
        for (const auto& [id, reference] : catalog_.references)
            candidates_[keyFor(reference.chunk)].push_back(id);
        prepared_ = true;
        return true;
    }

    std::optional<Chunk> findOrStore(std::string_view bytes, std::ostream& errors)
    {
        Chunk incoming{0, bytes.size(), appendFnv1a(fnv1aOffset, bytes)};
        auto& bucket = candidates_[keyFor(incoming)];
        for (const auto id : bucket)
        {
            const auto committed = catalog_.references.find(id);
            const auto& candidate = committed != catalog_.references.end()
                ? committed->second.chunk : newChunks_.at(id);
            const auto stored = readInternalFile(store_.chunks() / (hexId(id) + ".bin"), bytes.size());
            if (!stored || stored->size() != candidate.length ||
                appendFnv1a(fnv1aOffset, *stored) != candidate.fingerprint)
            {
                errors << "Could not validate candidate chunk " << hexId(id) << ".\n";
                return {};
            }
            if (sameChunkBytes(*stored, bytes))
                return candidate;
        }

        const auto id = nextId(greatest_);
        if (!id)
        {
            errors << "Chunk identifier range exhausted.\n";
            return {};
        }
        incoming.id = *id;
        if (!storeChunk(store_, incoming, bytes))
        {
            errors << "Could not write, validate or publish chunk " << hexId(*id)
                   << " without replacement.\n";
            return {};
        }
        greatest_ = *id;
        newChunks_.emplace(*id, incoming);
        bucket.push_back(*id);
        return incoming;
    }

private:
    using Key = std::pair<std::uint64_t, std::uint64_t>;

    Key keyFor(const Chunk& chunk) const
    {
        return {chunk.length, bucketFingerprint_(chunk.fingerprint)};
    }

    const Store& store_;
    const Catalog& catalog_;
    Id greatest_;
    BucketFingerprint bucketFingerprint_;
    bool prepared_ = false;
    std::map<Key, std::vector<Id>> candidates_;
    std::map<Id, Chunk> newChunks_;
};

bool captureChunks(const Handle& file, std::uint64_t size, ChunkPool& pool,
                   Content& content, std::ostream& errors)
{
    if (chunkCount(size) > maxChunksPerVersion)
    {
        errors << "Chunk count limit exceeded.\n";
        return false;
    }
    if (!pool.prepare())
    {
        errors << "Could not create the chunk storage directory.\n";
        return false;
    }

    std::vector<char> buffer(chunkSize);
    std::uint64_t remaining = size;
    while (remaining != 0)
    {
        const auto target = static_cast<DWORD>(std::min<std::uint64_t>(remaining, chunkSize));
        DWORD filled = 0;
        while (filled < target)
        {
            DWORD read = 0;
            if (!ReadFile(file.get(), buffer.data() + filled, target - filled, &read, nullptr) ||
                read == 0)
            {
                errors << "Could not read all expected source bytes.\n";
                return false;
            }
            filled += read;
        }
        const std::string_view bytes(buffer.data(), filled);
        const auto chunk = pool.findOrStore(bytes, errors);
        if (!chunk)
            return false;
        content.fingerprint = appendFnv1a(content.fingerprint, bytes);
        content.chunks.push_back(*chunk);
        remaining -= filled;
    }
    DWORD extra = 0;
    if (!ReadFile(file.get(), buffer.data(), 1, &extra, nullptr) || extra != 0)
    {
        errors << "Could not confirm the end of the source file.\n";
        return false;
    }
    return true;
}

std::uintmax_t countSourceBytes(const Handle& file, std::uint64_t remaining, std::error_code& error)
{
    return countBufferedBytes([&](char* buffer, std::size_t capacity, std::error_code& readError)
    {
        DWORD read = 0;
        if (!ReadFile(file.get(), buffer, static_cast<DWORD>(capacity), &read, nullptr))
            readError = {static_cast<int>(GetLastError()), std::system_category()};
        else if (read > remaining)
            readError = std::make_error_code(std::errc::io_error);
        else
            remaining -= read;
        return static_cast<std::size_t>(read);
    }, error);
}

int captureVersion(const CaptureSource& source, ChunkPool& pool,
                   Version& version, std::ostream& errors)
{
    BY_HANDLE_FILE_INFORMATION before{};
    if (!fileInformation(source.file, before))
    {
        errors << "Could not read the selected file's metadata.\n";
        return 2;
    }
    const auto expectedSize = joinWords(before.nFileSizeHigh, before.nFileSizeLow);
    if (version.content)
    {
        if (!captureChunks(source.file, expectedSize, pool, *version.content, errors))
            return 2;
    }
    else
    {
        std::error_code error;
        if (countSourceBytes(source.file, expectedSize, error) != expectedSize || error)
        {
            errors << "Could not count the source bytes reliably.\n";
            return 2;
        }
    }

    BY_HANDLE_FILE_INFORMATION after{};
    if (!fileInformation(source.file, after) ||
        joinWords(after.nFileSizeHigh, after.nFileSizeLow) != expectedSize ||
        CompareFileTime(&before.ftLastWriteTime, &after.ftLastWriteTime) != 0)
    {
        errors << "Could not count the file bytes reliably or the file changed.\n";
        return 2;
    }
    version.path = source.relative;
    version.size = expectedSize;
    version.modified = joinWords(before.ftLastWriteTime.dwHighDateTime,
                                 before.ftLastWriteTime.dwLowDateTime);
    return 0;
}

void printVersion(const Version& record, std::ostream& output)
{
    output << "File ID: " << hexId(record.file)
           << "\nVersion: " << hexId(record.number)
           << "\nPath: " << record.path.generic_u8string()
           << "\nFilename: " << record.path.filename().generic_u8string()
           << "\nSize: " << record.size << " bytes"
           << "\nModified (Windows FILETIME): " << record.modified << '\n';
    if (!record.content)
    {
        output << "Content: METADATA_ONLY (metadata only, no stored bytes, non-restorable)\n";
        return;
    }
    output << "Content: CHUNKED (stored bytes, payload not checked by list/show)\n"
           << "Chunk size: " << chunkSize << " bytes\n"
           << "Chunks: " << record.content->chunks.size() << '\n';
    for (const auto& chunk : record.content->chunks)
        output << "Chunk: " << hexId(chunk.id) << ' ' << chunk.length << ' '
               << hexId(chunk.fingerprint) << '\n';
    output << "File FNV-1a: " << hexId(record.content->fingerprint) << '\n';
}

enum class Action { save, list, show, chunks, restore, cleanup, snapshotCreate, snapshotList, snapshotShow };

struct Request
{
    Action action = Action::list;
    fs::path root;
    std::optional<fs::path> path;
    std::optional<Id> file;
    std::optional<Id> number;
    bool metadataOnly = false;
    bool applyCleanup = false;
};

std::optional<Request> parseRequest(int argc, const char* const argv[])
{
    if (argc < 3)
        return {};
    const auto root = utf8Path(argv[2]);
    if (!root)
        return {};
    Request result;
    result.root = *root;
    const std::string_view command = argv[1];
    if ((command == "--snapshot-create" || command == "--snapshot-list") && argc == 3)
    {
        result.action = command == "--snapshot-create" ? Action::snapshotCreate : Action::snapshotList;
        return result;
    }
    if (command == "--snapshot-show" && argc == 4 && (result.number = parseId(argv[3])))
    {
        result.action = Action::snapshotShow;
        return result;
    }
    if (command == "--version-save")
    {
        if (argc > 5 && std::string_view(argv[argc - 1]) == "--metadata-only")
        {
            result.metadataOnly = true;
            --argc;
        }
        if (argc != 5 && argc != 6)
            return {};
        result.action = Action::save;
        result.path = relativePath(argv[3]);
        if (!result.path)
            return {};
        const std::string_view option = argv[4];
        if (argc == 5 && option == "--new")
            return result;
        if (argc == 6 && option == "--file-id" && (result.file = parseId(argv[5])))
            return result;
        return {};
    }
    if (command == "--version-list")
    {
        if (argc == 3)
            return result;
        if (argc != 5)
            return {};
        const std::string_view filter = argv[3];
        if (filter == "--file-id" && (result.file = parseId(argv[4])))
            return result;
        if (filter == "--path" && (result.path = relativePath(argv[4], RelativePathUse::lookup)))
            return result;
        return {};
    }
    if (command == "--version-show" && argc == 5)
    {
        result.action = Action::show;
        result.file = parseId(argv[3]);
        result.number = parseId(argv[4]);
        if (result.file && result.number)
            return result;
    }
    if (command == "--version-chunks" && argc == 3)
    {
        result.action = Action::chunks;
        return result;
    }
    if (command == "--version-restore" && (argc == 5 || argc == 7))
    {
        result.action = Action::restore;
        result.file = parseId(argv[3]);
        result.number = parseId(argv[4]);
        if (!result.file || !result.number ||
            (argc == 7 && (std::string_view(argv[5]) != "--to" || !(result.path = relativePath(argv[6])))))
            return {};
        return result;
    }
    if (command == "--version-cleanup" && (argc == 3 || (argc == 4 && std::string_view(argv[3]) == "--apply")))
    {
        result.action = Action::cleanup;
        result.applyCleanup = argc == 4;
        return result;
    }
    return {};
}

bool referenceCountsFit(const Content& content, const Catalog& catalog)
{
    std::map<Id, std::uint64_t> pending;
    for (const auto& chunk : content.chunks)
    {
        const auto committed = catalog.references.find(chunk.id);
        if (committed != catalog.references.end() &&
            ++pending[chunk.id] > std::numeric_limits<std::uint64_t>::max() - committed->second.count)
            return false;
    }
    return true;
}

bool commitCapturedVersion(const Store& store, const Catalog& catalog, Version& record,
                           bool newHistory, std::ostream& errors)
{
    if (record.content && !referenceCountsFit(*record.content, catalog))
    {
        errors << "Chunk reference count range exhausted.\n";
        return false;
    }
    const auto directory = store.files() / hexId(record.file);
    if (newHistory && !CreateDirectoryW(directory.c_str(), nullptr))
    {
        errors << "Could not exclusively reserve the new file ID.\n";
        return false;
    }
    const auto bytes = serializeManifest(record);
    const auto pending = writeStagingFile(store.staging(), bytes);
    const auto verified = pending.empty() ? std::nullopt : readMetadataFile(pending);
    const auto parsed = verified == bytes ? parseManifest(*verified, record.file, record.number) : std::nullopt;
    if (!parsed)
    {
        errors << "Could not write and verify a staging manifest.\n";
        return false;
    }
    if (!publishFile(pending, directory / (hexId(record.number) + ".ffv")))
    {
        errors << "Could not publish the version without replacement. The staged file was retained.\n";
        return false;
    }
    record.manifestChecksum = parsed->manifestChecksum;
    return true;
}

int saveVersion(const CaptureSource& source, const Store& store, const Catalog& catalog,
                const Request& request, BucketFingerprint bucketFingerprint,
                std::ostream& output, std::ostream& errors)
{
    const auto requestedId = request.file;
    const auto existing = requestedId ? catalog.histories.find(*requestedId) : catalog.histories.end();
    if (requestedId && (existing == catalog.histories.end() || existing->second.empty()))
    {
        errors << "The requested file history has no committed version.\n";
        return 1;
    }
    const auto file = requestedId ? requestedId :
        nextId(catalog.histories.empty() ? 0 : catalog.histories.rbegin()->first);
    const auto number = nextId(requestedId ? existing->second.rbegin()->first : 0);
    if (!file || !number)
    {
        errors << "Version store identifier range exhausted.\n";
        return 2;
    }
    const auto inventory = store.inspectChunks(catalog, ChunkInspection::save, errors);
    if (!inventory)
        return 2;
    Version record{};
    record.file = *file;
    record.number = *number;
    if (!request.metadataOnly)
        record.content.emplace();
    ChunkPool pool(store, catalog, inventory->greatest, bucketFingerprint);
    const int captureStatus = captureVersion(source, pool, record, errors);
    if (captureStatus != 0)
        return captureStatus;
    if (!commitCapturedVersion(store, catalog, record, !requestedId, errors))
        return 2;
    output << (record.content ? "Saved version content.\n" : "Saved version metadata.\n");
    printVersion(record, output);
    return 0;
}

void listVersions(const Catalog& catalog, const Request& request, std::ostream& output)
{
    bool any = false;
    for (const auto& [file, versions] : catalog.histories)
    {
        if (request.file && *request.file != file)
            continue;
        for (const auto& entry : versions)
        {
            const auto& record = entry.second;
            if (request.path &&
                CompareStringOrdinal(request.path->c_str(), -1, record.path.c_str(), -1, TRUE) != CSTR_EQUAL)
                continue;
            if (any)
                output << '\n';
            printVersion(record, output);
            any = true;
        }
    }
    if (!any)
        output << "No matching versions.\n";
}

int reportChunks(const Store& store, const Catalog& catalog, std::ostream& output, std::ostream& errors)
{
    const auto inventory = store.inspectChunks(catalog, ChunkInspection::report, errors);
    if (!inventory)
        return 2;
    std::uint64_t logical = 0;
    for (const auto& entry : catalog.references)
    {
        if (!checkedAdd(logical, entry.second.count))
        {
            errors << "Logical chunk reference total is out of range.\n";
            return 2;
        }
    }
    auto payloadBytes = inventory->referencedBytes;
    if (!checkedAdd(payloadBytes, inventory->orphanBytes))
    {
        errors << "Chunk payload byte total is out of range.\n";
        return 2;
    }
    output << "Committed chunk references (payloads not checked):\n";
    for (const auto& [id, reference] : catalog.references)
        output << "Chunk: " << hexId(id) << " | Bytes: " << reference.chunk.length
               << " | References: " << reference.count << '\n';
    output << "Logical chunk references: " << logical
           << "\nReferenced chunk IDs: " << catalog.references.size()
           << "\nReferenced chunk files present: " << inventory->referenced
           << "\nMissing referenced chunk files: " << catalog.references.size() - inventory->referenced
           << "\nReferenced chunk files with length mismatch: " << inventory->lengthMismatches
           << "\nOrphan chunk files: " << inventory->orphans
           << "\nReferenced payload bytes (file lengths): " << inventory->referencedBytes
           << "\nOrphan payload bytes (file lengths): " << inventory->orphanBytes
           << "\nTotal chunk payload bytes (file lengths): " << payloadBytes << '\n';
    return 0;
}

std::optional<std::string> readVersionChunk(const Store& store, const Chunk& chunk)
{
    auto bytes = readInternalFile(store.chunks() / (hexId(chunk.id) + ".bin"),
                                  static_cast<std::size_t>(chunk.length));
    if (!bytes || bytes->size() != chunk.length ||
        appendFnv1a(fnv1aOffset, *bytes) != chunk.fingerprint)
        return {};
    return bytes;
}

struct ObservedEntry
{
    SnapshotEntry row;
    DWORD volume;
    Id index;
    Id size;
    Id modified;
};

ObservedEntry observe(SnapshotEntry row, const BY_HANDLE_FILE_INFORMATION& info)
{
    const bool directory = row.directory;
    return {std::move(row), info.dwVolumeSerialNumber, joinWords(info.nFileIndexHigh, info.nFileIndexLow),
            directory ? 0 : joinWords(info.nFileSizeHigh, info.nFileSizeLow),
            directory ? 0 : joinWords(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime)};
}

bool sameObservation(const ObservedEntry& left, const ObservedEntry& right)
{
    return left.row.path == right.row.path && left.row.directory == right.row.directory &&
           left.volume == right.volume && left.index == right.index &&
           left.size == right.size && left.modified == right.modified;
}

void sortInventory(std::vector<ObservedEntry>& entries)
{
    std::vector<ObservedEntry> scratch(entries.size());
    for (std::size_t width = 1; width < entries.size(); width *= 2)
    {
        for (std::size_t start = 0; start < entries.size(); start += 2 * width)
        {
            const auto middle = std::min(start + width, entries.size());
            const auto end = std::min(middle + width, entries.size());
            auto left = start;
            auto right = middle;
            for (auto out = start; out < end; ++out)
            {
                if (right == end || (left < middle &&
                    !snapshotPathLess(entries[right].row.path, entries[left].row.path)))
                    scratch[out] = std::move(entries[left++]);
                else
                    scratch[out] = std::move(entries[right++]);
            }
        }
        entries.swap(scratch);
    }
}

struct FolderInventory
{
    ObservedEntry root{};
    std::vector<ObservedEntry> entries;
    std::size_t excluded = 0;
};

Handle openInventoryObject(const fs::path& path)
{
    return Handle(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
}

bool readInventoryInfo(const Handle& handle, BY_HANDLE_FILE_INFORMATION& info)
{
    return handle && GetFileType(handle.get()) == FILE_TYPE_DISK &&
           GetFileInformationByHandle(handle.get(), &info) &&
           !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) &&
           ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || info.nNumberOfLinks == 1);
}

std::optional<FolderInventory> inventoryFolder(const Root& root, std::ostream& errors)
{
    FolderInventory inventory;
    std::vector<fs::path> pending(1);
    std::size_t rowBytes = 0;
    while (!pending.empty())
    {
        auto relative = std::move(pending.back());
        pending.pop_back();
        const auto directory = relative.empty() ? root.path : root.path / relative;
        const auto expected = relative.empty() ? root.volumePath : root.volumePath / relative;
        const auto parent = openInventoryObject(directory);
        BY_HANDLE_FILE_INFORMATION parentInfo{};
        if (!readInventoryInfo(parent, parentInfo) ||
            !(parentInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            finalPath(parent, VOLUME_NAME_GUID) != expected)
        {
            errors << "Could not verify snapshot directory: " << directory.generic_u8string() << ".\n";
            return {};
        }
        if (relative.empty())
            inventory.root = observe({"", true}, parentInfo);
        for (const auto& child : fs::directory_iterator(directory))
        {
            const auto name = child.path().filename();
            if (isProtectedName(name))
            {
                ++inventory.excluded;
                continue;
            }
            const auto path = relative / name;
            const auto encoded = path.generic_u8string();
            // A DOS-path lookup can trim a trailing dot or space and open a different entry.
            if (!snapshotPath(encoded))
            {
                errors << "Invalid snapshot entry path: " << encoded << ".\n";
                return {};
            }
            const auto handle = openInventoryObject(child.path());
            BY_HANDLE_FILE_INFORMATION info{};
            const auto actual = handle ? finalPath(handle, VOLUME_NAME_GUID) : fs::path{};
            if (!actual.empty() && hasProtectedComponent(actual))
            {
                ++inventory.excluded;
                continue;
            }
            if (!readInventoryInfo(handle, info) || actual != root.volumePath / path)
            {
                errors << "Unreadable, unsupported or unsafe snapshot entry: " << encoded << ".\n";
                return {};
            }
            SnapshotEntry row{encoded, (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0};
            const auto rowSize = snapshotEntrySize(row);
            if (inventory.entries.size() == snapshotMaxEntries || rowSize > snapshotMaxBytes - rowBytes)
            {
                errors << "Snapshot entry or encoded size limit exceeded at " << encoded << ".\n";
                return {};
            }
            rowBytes += rowSize;
            if (row.directory)
                pending.push_back(path);
            inventory.entries.push_back(observe(std::move(row), info));
        }
    }
    sortInventory(inventory.entries);
    return inventory;
}

bool captureSnapshotFile(const Root& root, const Store& store, Catalog& catalog, ChunkPool& pool,
                         const ObservedEntry& observation, SnapshotEntry& row, std::ostream& errors)
{
    const auto file = nextId(catalog.histories.empty() ? 0 : catalog.histories.rbegin()->first);
    if (!file)
    {
        errors << "Version store file identifier range exhausted.\n";
        return false;
    }
    CaptureSource source;
    BY_HANDLE_FILE_INFORMATION info{};
    if (openCaptureSource(root, fs::u8path(row.path), source, errors) != 0 ||
        !fileInformation(source.file, info, true) || source.relative.generic_u8string() != row.path ||
        !sameObservation(observation, observe(row, info)))
        return false;
    Version record{};
    record.file = *file;
    record.number = 1;
    record.content.emplace();
    if (captureVersion(source, pool, record, errors) != 0 ||
        record.size != observation.size || record.modified != observation.modified ||
        !commitCapturedVersion(store, catalog, record, true, errors) ||
        !store.registerReferences(record, catalog))
        return false;
    row.file = record.file;
    row.version = record.number;
    row.versionChecksum = record.manifestChecksum;
    catalog.histories[record.file].emplace(record.number, std::move(record));
    return true;
}

bool verifySnapshotPayloads(const Store& store, const SnapshotManifest& snapshot,
                            const Catalog& catalog, std::ostream& errors)
{
    for (const auto& row : snapshot.entries)
    {
        if (row.directory)
            continue;
        const auto* version = resolveSnapshotVersion(row, catalog);
        const auto path = store.files() / hexId(row.file) / (hexId(row.version) + ".ffv");
        const auto bytes = readMetadataFile(path);
        const auto persisted = bytes ? parseManifest(*bytes, row.file, row.version) : std::nullopt;
        if (!version || !persisted || !persisted->content || persisted->path != version->path ||
            persisted->manifestChecksum != row.versionChecksum)
        {
            errors << "Could not revalidate the committed version for " << row.path << ".\n";
            return false;
        }
        Id size = 0;
        auto fingerprint = fnv1aOffset;
        for (const auto& chunk : persisted->content->chunks)
        {
            const auto payload = readVersionChunk(store, chunk);
            if (!payload || !checkedAdd(size, payload->size()))
            {
                errors << "Could not verify snapshot chunk " << hexId(chunk.id) << " for " << row.path << ".\n";
                return false;
            }
            fingerprint = appendFnv1a(fingerprint, *payload);
        }
        if (size != persisted->size || fingerprint != persisted->content->fingerprint)
        {
            errors << "Snapshot payload does not match the saved file: " << row.path << ".\n";
            return false;
        }
    }
    return true;
}

bool publishSnapshot(const Store& store, const SnapshotManifest& snapshot, const Catalog& catalog,
                     std::ostream& errors)
{
    const auto bytes = serializeSnapshot(snapshot, snapshotPath);
    if (!bytes || !store.activateSnapshots())
    {
        errors << "Could not encode or activate snapshot storage.\n";
        return false;
    }
    const auto pending = writeStagingFile(store.staging(), *bytes);
    const auto readBack = pending.empty() ? std::nullopt : readInternalFile(pending, snapshotMaxBytes);
    const auto verified = readBack == bytes ? parseSnapshot(*readBack, snapshot.id, snapshotPath) : std::nullopt;
    if (!verified || !validateSnapshotPins(*verified, catalog, errors))
    {
        errors << "Could not write and verify the staged snapshot.\n";
        return false;
    }
    const auto slot = store.snapshots() / hexId(snapshot.id);
    if (!CreateDirectoryW(slot.c_str(), nullptr) || !publishFile(pending, slot / "snapshot.ffs"))
    {
        errors << "Could not publish the snapshot without replacement. Inspect any incomplete slot.\n";
        return false;
    }
    return true;
}

void printSnapshot(const SnapshotManifest& snapshot, bool showRows, std::ostream& output)
{
    std::size_t directories = 0;
    for (const auto& row : snapshot.entries)
        directories += row.directory;
    output << "Snapshot ID: " << hexId(snapshot.id)
           << "\nCreated (Windows FILETIME): " << snapshot.created
           << "\nDirectories: " << directories << "\nFiles: " << snapshot.entries.size() - directories << '\n';
    if (showRows)
    {
        for (const auto& row : snapshot.entries)
        {
            output << (row.directory ? "DIR \"" : "FILE \"") << row.path << '"';
            if (!row.directory)
                output << ' ' << hexId(row.file) << ' ' << hexId(row.version) << ' ' << hexId(row.versionChecksum);
            output << '\n';
        }
    }
}

int createSnapshot(const Root& root, const Store& store, Catalog& catalog, const SnapshotCatalog& snapshots,
                   BucketFingerprint bucketFingerprint, std::ostream& output, std::ostream& errors)
{
    const auto id = nextId(snapshots.empty() ? 0 : snapshots.rbegin()->first);
    if (!id)
    {
        errors << "Snapshot identifier range exhausted.\n";
        return 2;
    }
    const auto initial = inventoryFolder(root, errors);
    if (!initial)
        return 2;
    SnapshotManifest snapshot;
    snapshot.id = *id;
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    snapshot.created = joinWords(now.dwHighDateTime, now.dwLowDateTime);
    for (const auto& entry : initial->entries)
        snapshot.entries.push_back(entry.row);
    if (!snapshotManifestFits(snapshot) || !validateSnapshotTree(snapshot, snapshotPath))
    {
        errors << "Snapshot manifest exceeds its limits or has an invalid path tree.\n";
        return 2;
    }
    const auto chunks = store.inspectChunks(catalog, ChunkInspection::save, errors);
    if (!chunks)
        return 2;
    ChunkPool pool(store, catalog, chunks->greatest, bucketFingerprint);
    for (std::size_t i = 0; i < snapshot.entries.size(); ++i)
    {
        auto& row = snapshot.entries[i];
        if (!row.directory && !captureSnapshotFile(root, store, catalog, pool, initial->entries[i], row, errors))
        {
            errors << "Snapshot capture stopped at " << row.path << ". No snapshot was published.\n";
            return 2;
        }
    }
    if (!verifySnapshotPayloads(store, snapshot, catalog, errors))
        return 2;
    const auto closing = inventoryFolder(root, errors);
    if (!closing || !sameObservation(initial->root, closing->root) ||
        !std::equal(initial->entries.begin(), initial->entries.end(),
                    closing->entries.begin(), closing->entries.end(), sameObservation))
    {
        errors << "The snapshot source tree changed or could not be checked again.\n";
        return 2;
    }
    GetSystemTimeAsFileTime(&now);
    snapshot.created = joinWords(now.dwHighDateTime, now.dwLowDateTime);
    if (!publishSnapshot(store, snapshot, catalog, errors))
        return 2;
    output << "Created folder snapshot.\n";
    printSnapshot(snapshot, false, output);
    output << "Excluded protected entries: " << initial->excluded << '\n';
    return 0;
}

struct CleanupObject
{
    std::uint64_t length;
    DWORD volume;
    std::uint64_t fileIndex;
    std::uint64_t modified;
    std::uint64_t fingerprint = 0;

    bool operator==(const CleanupObject& other) const
    {
        return length == other.length && volume == other.volume && fileIndex == other.fileIndex &&
               modified == other.modified && fingerprint == other.fingerprint;
    }
};

struct CleanupPlan
{
    std::map<Id, CleanupObject> orphans;
    std::map<Id, std::uint64_t> snapshotChecksums;
    std::uint64_t payloadBytes = 0;
};

struct CleanupInspection
{
    Catalog catalog;
    Handle chunkDirectory;
    fs::path chunkVolumePath;
    CleanupPlan plan;
};

bool cleanupHasCompleteSequences(const Catalog& catalog, std::ostream& errors)
{
    Id previousFile = 0;
    for (const auto& [file, versions] : catalog.histories)
    {
        if (file - previousFile != 1)
        {
            errors << "Cleanup found a gap before history " << hexId(file) << ".\n";
            return false;
        }
        previousFile = file;
        Id previousVersion = 0;
        for (const auto& entry : versions)
        {
            if (entry.first - previousVersion != 1)
            {
                errors << "Cleanup found a gap before manifest " << hexId(file)
                       << '/' << hexId(entry.first) << ".\n";
                return false;
            }
            previousVersion = entry.first;
        }
    }
    return true;
}

bool hasOnlyUnnamedDataStream(const Handle& file)
{
    alignas(FILE_STREAM_INFO) std::array<unsigned char, 1024> buffer{};
    if (!GetFileInformationByHandleEx(file.get(), FileStreamInfo, buffer.data(), buffer.size()))
        return false;

    FILE_STREAM_INFO stream{};
    std::memcpy(&stream, buffer.data(), sizeof(stream));
    constexpr wchar_t unnamed[] = L"::$DATA";
    constexpr auto nameBytes = sizeof(unnamed) - sizeof(wchar_t);
    return stream.NextEntryOffset == 0 && stream.StreamNameLength == nameBytes &&
           std::memcmp(buffer.data() + offsetof(FILE_STREAM_INFO, StreamName), unnamed, nameBytes) == 0;
}

std::optional<CleanupObject> inspectCleanupObject(const Handle& file, const fs::path& expectedPath)
{
    BY_HANDLE_FILE_INFORMATION info{};
    if (!fileInformation(file, info, true) || finalPath(file, VOLUME_NAME_GUID) != expectedPath ||
        !hasOnlyUnnamedDataStream(file))
        return {};
    const auto length = joinWords(info.nFileSizeHigh, info.nFileSizeLow);
    if (length == 0 || length > chunkSize)
        return {};
    return CleanupObject{length, info.dwVolumeSerialNumber, joinWords(info.nFileIndexHigh, info.nFileIndexLow),
                         joinWords(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime)};
}

bool fingerprintCleanupObject(const Handle& file, CleanupObject& object)
{
    const auto bytes = readBoundedFile(file, static_cast<std::size_t>(object.length));
    if (!bytes || bytes->size() != object.length)
        return false;
    object.fingerprint = appendFnv1a(fnv1aOffset, *bytes);
    return true;
}

bool validateCleanupPayloads(const Store& store, const Catalog& catalog, std::ostream& errors)
{
    for (const auto& history : catalog.histories)
    {
        for (const auto& entry : history.second)
        {
            const auto& record = entry.second;
            if (!record.content)
                continue;
            auto fingerprint = fnv1aOffset;
            for (const auto& chunk : record.content->chunks)
            {
                const auto bytes = readVersionChunk(store, chunk);
                if (!bytes)
                {
                    errors << "Cleanup could not validate live chunk " << hexId(chunk.id) << ".\n";
                    return false;
                }
                fingerprint = appendFnv1a(fingerprint, *bytes);
            }
            if (fingerprint != record.content->fingerprint)
            {
                errors << "Cleanup found an inconsistent file fingerprint for version "
                       << hexId(record.file) << '/' << hexId(record.number) << ".\n";
                return false;
            }
        }
    }
    return true;
}

bool buildCleanupPlan(const Root& root, const Store& store, CleanupInspection& inspection,
                      std::ostream& errors)
{
    auto& catalog = inspection.catalog;
    if (!store.loadCatalog(catalog, errors) || !cleanupHasCompleteSequences(catalog, errors))
        return false;
    SnapshotCatalog snapshots;
    if (!loadSnapshots(store, catalog, snapshots, errors))
        return false;
    for (const auto& entry : snapshots)
        inspection.plan.snapshotChecksums.emplace(entry.first, entry.second.checksum);
    const auto chunks = store.chunks();
    if (pathKind(chunks) == PathKind::missing && catalog.references.empty())
        return true;

    inspection.chunkDirectory = Handle(CreateFileW(chunks.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    inspection.chunkVolumePath = root.volumePath / chunks.parent_path().filename() / chunks.filename();
    BY_HANDLE_FILE_INFORMATION directoryInfo{};
    if (!inspection.chunkDirectory ||
        !GetFileInformationByHandle(inspection.chunkDirectory.get(), &directoryInfo) ||
        !(directoryInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (directoryInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        finalPath(inspection.chunkDirectory, VOLUME_NAME_GUID) != inspection.chunkVolumePath)
    {
        errors << "Cleanup could not verify the chunk directory.\n";
        return false;
    }

    std::size_t foundReferenced = 0;
    for (const auto& entry : fs::directory_iterator(chunks))
    {
        const auto leaf = entry.path().filename();
        const auto id = leaf.extension() == ".bin" ? parseId(leaf.stem().generic_u8string()) : std::nullopt;
        if (!id)
        {
            errors << "Unexpected chunk directory entry: " << leaf.generic_u8string() << ".\n";
            return false;
        }
        const Handle file(CreateFileW(entry.path().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        auto object = inspectCleanupObject(file, inspection.chunkVolumePath / leaf);
        if (!object)
        {
            errors << "Unsafe or unreadable cleanup chunk " << hexId(*id) << ".\n";
            return false;
        }
        if (catalog.references.find(*id) != catalog.references.end())
        {
            ++foundReferenced;
            continue;
        }
        if (!fingerprintCleanupObject(file, *object) ||
            !checkedAdd(inspection.plan.payloadBytes, object->length))
        {
            errors << "Cleanup could not validate or count orphan chunk " << hexId(*id) << ".\n";
            return false;
        }
        inspection.plan.orphans.emplace(*id, *object);
    }
    if (foundReferenced != catalog.references.size())
    {
        errors << "Cleanup found missing referenced chunks.\n";
        return false;
    }
    return validateCleanupPayloads(store, catalog, errors);
}

void printCleanupPlan(const CleanupPlan& plan, std::ostream& output)
{
    output << "Chunk cleanup preview\n";
    for (const auto& [id, object] : plan.orphans)
        output << "Orphan chunk " << hexId(id) << " (" << object.length << " payload bytes)\n";
    output << "Candidate chunks: " << plan.orphans.size()
           << "\nCandidate payload bytes: " << plan.payloadBytes << '\n';
}

bool deleteCleanupObject(const Store& store, const CleanupInspection& inspection,
                         Id id, const CleanupObject& approved, std::ostream& errors)
{
    if (inspection.catalog.references.find(id) != inspection.catalog.references.end())
    {
        errors << "Cleanup refused a referenced chunk " << hexId(id) << ".\n";
        return false;
    }
    const auto leaf = hexId(id) + ".bin";
    const auto path = store.chunks() / leaf;
    Handle file(CreateFileW(path.c_str(), GENERIC_READ | DELETE, 0, nullptr,
                            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    auto current = inspectCleanupObject(file, inspection.chunkVolumePath / leaf);
    if (!current || !fingerprintCleanupObject(file, *current) || !(*current == approved))
    {
        errors << "Could not recheck or open orphan chunk " << hexId(id) << " exclusively for deletion.\n";
        return false;
    }
    FILE_DISPOSITION_INFO remove{TRUE};
    if (!SetFileInformationByHandle(file.get(), FileDispositionInfo, &remove, sizeof(remove)) ||
        !file.close())
    {
        errors << "Could not delete orphan chunk " << hexId(id) << " (Windows error "
               << GetLastError() << ").\n";
        return false;
    }
    if (pathKind(path) != PathKind::missing)
    {
        errors << "Could not confirm removal of orphan chunk " << hexId(id) << ".\n";
        return false;
    }
    return true;
}

int applyCleanupPlan(const Store& store, const CleanupInspection& inspection,
                     std::ostream& output, std::ostream& errors)
{
    std::size_t deleted = 0;
    for (const auto& [id, object] : inspection.plan.orphans)
    {
        if (!deleteCleanupObject(store, inspection, id, object, errors))
            break;
        ++deleted;
        output << "Deleted orphan chunk " << hexId(id) << " (" << object.length << " payload bytes)\n";
    }
    const bool failed = deleted != inspection.plan.orphans.size();
    output << "Deleted chunks: " << deleted << "\nFailed deletions: " << (failed ? 1 : 0) << '\n';
    const auto remaining = store.inspectChunks(inspection.catalog, ChunkInspection::report, errors);
    if (remaining)
        output << "Remaining orphan chunks: " << remaining->orphans << '\n';
    else
        output << "Remaining orphan count unavailable.\n";
    return failed || !remaining ? 2 : 0;
}

int runChunkCleanup(const Root& root, bool apply, std::istream& input,
                    std::ostream& output, std::ostream& errors)
{
    CleanupPlan approved;
    {
        Store store;
        const auto state = store.open(root, false, errors);
        if (state == StoreState::missing)
        {
            output << "No version store exists for this root.\n";
            return 0;
        }
        CleanupInspection inspection;
        if (state != StoreState::ready || !buildCleanupPlan(root, store, inspection, errors))
            return 2;
        approved = std::move(inspection.plan);
    }
    printCleanupPlan(approved, output);
    if (!apply || approved.orphans.empty())
        return 0;

    output << "Type YES to delete the listed orphan chunks, or press Enter to cancel: " << std::flush;
    std::string answer;
    if (!std::getline(input, answer) || answer != "YES")
    {
        output << "Cleanup cancelled.\n";
        return 0;
    }

    const auto currentRoot = resolveRoot(root.path);
    if (!currentRoot || currentRoot->volumePath != root.volumePath)
    {
        errors << "The cleanup root changed. Run a new preview before applying cleanup.\n";
        return 2;
    }
    Store store;
    const auto state = store.open(*currentRoot, false, errors);
    if (state == StoreState::missing)
        errors << "The version store disappeared after preview.\n";
    CleanupInspection inspection;
    if (state != StoreState::ready || !buildCleanupPlan(*currentRoot, store, inspection, errors))
        return 2;
    if (inspection.plan.orphans != approved.orphans ||
        inspection.plan.snapshotChecksums != approved.snapshotChecksums)
    {
        errors << "The cleanup plan changed. Run cleanup again and confirm the new plan.\n";
        printCleanupPlan(inspection.plan, output);
        return 1;
    }
    return applyCleanupPlan(store, inspection, output, errors);
}

constexpr std::size_t maxRestoreNameLength = 255;

struct RestoreParent
{
    Handle directory;
    fs::path path;
    fs::path volumePath;
};

std::optional<RestoreParent> openRestoreParent(const Root& root, const fs::path& relative)
{
    if (relative.empty() || relative.has_root_path() || hasProtectedComponent(relative) ||
        relative.filename().native().size() > maxRestoreNameLength)
        return {};
    auto parent = root.path;
    for (const auto& part : relative.parent_path())
    {
        parent /= part;
        if (pathKind(parent) != PathKind::directory)
            return {};
    }
    Handle directory(CreateFileW(parent.c_str(), FILE_READ_ATTRIBUTES,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!directory || !GetFileInformationByHandle(directory.get(), &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return {};
    auto normalized = finalPath(directory, VOLUME_NAME_DOS);
    auto volumePath = finalPath(directory, VOLUME_NAME_GUID);
    if (volumePath.has_relative_path() && volumePath.filename().empty())
        volumePath = volumePath.parent_path();
    if (normalized.empty() || volumePath.empty() || hasProtectedComponent(volumePath) ||
        std::mismatch(root.volumePath.begin(), root.volumePath.end(),
                      volumePath.begin(), volumePath.end()).first != root.volumePath.end())
        return {};
    return RestoreParent{std::move(directory), std::move(normalized), std::move(volumePath)};
}

class RestoreTemporary
{
public:
    explicit RestoreTemporary(std::ostream& errors) : errors_(errors) {}

    ~RestoreTemporary()
    {
        if (file_ && !published_)
        {
            FILE_DISPOSITION_INFO remove{TRUE};
            if (!SetFileInformationByHandle(file_.get(), FileDispositionInfo, &remove, sizeof(remove)))
                errors_ << "Could not remove the owned restore temporary. Inspect "
                        << path_.generic_u8string() << ".\n";
        }
    }

    bool create(const RestoreParent& parent)
    {
        std::random_device random;
        for (int attempt = 0; attempt < 16; ++attempt)
        {
            path_ = parent.path / (restoreTemporaryPrefix + randomToken(random) + ".tmp");
            file_ = Handle(CreateFileW(path_.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE,
                                       0, nullptr, CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (file_)
            {
                const auto opened = finalPath(file_, VOLUME_NAME_GUID);
                return !opened.empty() && opened.parent_path() == parent.volumePath;
            }
            const auto error = GetLastError();
            if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS)
                return false;
        }
        return false;
    }

    const Handle& file() const { return file_; }

    DWORD publish(const fs::path& destination)
    {
        const auto& name = destination.native();
        const auto nameBytes = name.size() * sizeof(wchar_t);
        // FILE_RENAME_INFO ends with a variable-length UTF-16 name.
        constexpr auto offset = offsetof(FILE_RENAME_INFO, FileName);
        constexpr auto unit = sizeof(std::max_align_t);
        const auto size = offset + nameBytes + sizeof(wchar_t);
        std::vector<std::max_align_t> buffer((std::max(size, sizeof(FILE_RENAME_INFO)) + unit - 1) / unit);
        auto* storage = reinterpret_cast<unsigned char*>(buffer.data());
        auto* rename = ::new (storage) FILE_RENAME_INFO{};
        rename->ReplaceIfExists = FALSE;
        rename->RootDirectory = nullptr;
        rename->FileNameLength = static_cast<DWORD>(nameBytes);
        std::memcpy(storage + offset, name.c_str(), nameBytes + sizeof(wchar_t));
        if (!SetFileInformationByHandle(file_.get(), FileRenameInfo, rename,
                                        static_cast<DWORD>(size)))
            return GetLastError();
        published_ = true;
        return ERROR_SUCCESS;
    }

private:
    std::ostream& errors_;
    fs::path path_;
    Handle file_;
    bool published_ = false;
};

bool reconstructVersion(const Store& store, const Version& record, const Handle& output,
                        std::ostream& errors)
{
    std::uint64_t bytesWritten = 0;
    std::uint64_t fingerprint = fnv1aOffset;
    for (const auto& chunk : record.content->chunks)
    {
        const auto bytes = readVersionChunk(store, chunk);
        if (!bytes)
        {
            errors << "Could not read or validate restore chunk " << hexId(chunk.id) << ".\n";
            return false;
        }
        DWORD written = 0;
        if (!WriteFile(output.get(), bytes->data(), static_cast<DWORD>(bytes->size()), &written, nullptr) ||
            written != bytes->size() || !checkedAdd(bytesWritten, written))
        {
            errors << "Could not write the reconstructed file.\n";
            return false;
        }
        fingerprint = appendFnv1a(fingerprint, *bytes);
    }
    if (bytesWritten != record.size || fingerprint != record.content->fingerprint)
    {
        errors << "Reconstructed bytes do not match the version manifest.\n";
        return false;
    }
    return true;
}

bool verifyRestoreOutput(const Handle& file, const Version& record)
{
    if (!FlushFileBuffers(file.get()) || !SetFilePointerEx(file.get(), LARGE_INTEGER{}, nullptr, FILE_BEGIN))
        return false;
    std::array<char, 64 * 1024> buffer;
    std::uint64_t total = 0;
    std::uint64_t fingerprint = fnv1aOffset;
    for (;;)
    {
        DWORD read = 0;
        if (!ReadFile(file.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) ||
            !checkedAdd(total, read) || total > record.size)
            return false;
        if (read == 0)
            return total == record.size && fingerprint == record.content->fingerprint;
        fingerprint = appendFnv1a(fingerprint, {buffer.data(), read});
    }
}

int restoreVersion(const Root& root, const Store& store, const Version& record, const Request& request,
                   const VersionOptions& options, std::ostream& output, std::ostream& errors)
{
    if (!record.content)
    {
        errors << "This metadata-only version has no stored bytes to restore.\n";
        return 1;
    }
    const auto& relative = request.path ? *request.path : record.path;
    const auto parent = openRestoreParent(root, relative);
    if (!parent)
    {
        errors << "Choose a restore destination with an existing ordinary parent outside protected data.\n";
        return 1;
    }
    const auto destination = parent->path / relative.filename();
    if (pathKind(destination) != PathKind::missing)
    {
        errors << "Restore destination already exists or cannot be verified as free.\n";
        return 1;
    }
    RestoreTemporary temporary(errors);
    if (!temporary.create(*parent))
    {
        errors << "Could not create an owned restore temporary in the destination directory.\n";
        return 2;
    }
    if (!reconstructVersion(store, record, temporary.file(), errors))
        return 2;
    if (!verifyRestoreOutput(temporary.file(), record))
    {
        errors << "Could not flush or verify the reconstructed temporary file.\n";
        return 2;
    }
    const auto rechecked = openRestoreParent(root, relative);
    if (!rechecked || rechecked->volumePath != parent->volumePath)
    {
        errors << "The restore destination directory changed during reconstruction.\n";
        return 2;
    }
    if (options.beforeRestorePublish)
        options.beforeRestorePublish(destination);
    const auto result = temporary.publish(rechecked->path / relative.filename());
    if (result != ERROR_SUCCESS)
    {
        if (result == ERROR_FILE_EXISTS || result == ERROR_ALREADY_EXISTS ||
            GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            errors << "Restore destination already exists. The existing entry was preserved.\n";
            return 1;
        }
        errors << "Could not publish the verified restore without replacement (Windows error "
                << result << ").\n";
        return 2;
    }
    output << "Restored version " << hexId(record.file) << '/' << hexId(record.number)
           << " to " << relative.generic_u8string() << " (" << record.size << " bytes).\n";
    return 0;
}

int execute(const Request& request, const VersionOptions& options,
            std::istream& input, std::ostream& output, std::ostream& errors)
{
    const auto root = resolveRoot(request.root);
    if (!root)
    {
        errors << "Choose an ordinary local NTFS root outside protected data.\n";
        return 1;
    }
    if (request.action == Action::cleanup)
        return runChunkCleanup(*root, request.applyCleanup, input, output, errors);
    const bool saving = request.action == Action::save;
    const bool snapshotCreate = request.action == Action::snapshotCreate;
    const bool snapshotList = request.action == Action::snapshotList;
    const bool snapshotShow = request.action == Action::snapshotShow;
    CaptureSource source;
    if (saving)
    {
        const int status = openCaptureSource(*root, *request.path, source, errors);
        if (status != 0)
            return status;
    }
    Store store;
    const auto state = store.open(*root, (saving && !request.file) || snapshotCreate, errors);
    if (state == StoreState::invalid)
        return 2;
    if (state == StoreState::missing)
    {
        if (snapshotList)
        {
            output << "No folder snapshots.\n";
            return 0;
        }
        if (request.action == Action::list || request.action == Action::chunks)
        {
            output << "No version store exists for this root.\n";
            return 0;
        }
        errors << "No version store exists for this root.\n";
        return 1;
    }
    Catalog catalog;
    if (!store.loadCatalog(catalog, errors))
        return 2;
    SnapshotCatalog snapshots;
    if ((saving || snapshotCreate || snapshotList || snapshotShow) &&
        !loadSnapshots(store, catalog, snapshots, errors))
        return 2;
    if (snapshotCreate)
        return createSnapshot(*root, store, catalog, snapshots, options.bucketFingerprint, output, errors);
    if (snapshotList)
    {
        if (snapshots.empty())
            output << "No folder snapshots.\n";
        for (const auto& entry : snapshots)
            printSnapshot(entry.second, false, output);
        return 0;
    }
    if (snapshotShow)
    {
        const auto selected = snapshots.find(*request.number);
        if (selected == snapshots.end())
        {
            errors << "The requested snapshot does not exist.\n";
            return 1;
        }
        printSnapshot(selected->second, true, output);
        return 0;
    }
    if (saving)
        return saveVersion(source, store, catalog, request, options.bucketFingerprint, output, errors);
    if (request.action == Action::chunks)
        return reportChunks(store, catalog, output, errors);
    if (request.action == Action::list)
    {
        listVersions(catalog, request, output);
        return 0;
    }
    const auto history = catalog.histories.find(*request.file);
    if (history != catalog.histories.end())
    {
        const auto version = history->second.find(*request.number);
        if (version != history->second.end())
        {
            if (request.action == Action::restore)
                return restoreVersion(*root, store, version->second, request, options, output, errors);
            printVersion(version->second, output);
            return 0;
        }
    }
    errors << "The requested version does not exist.\n";
    return 1;
}
int runVersionCommandWithOptions(int argc, const char* const argv[], const VersionOptions& options,
                                 std::istream& input, std::ostream& output, std::ostream& errors)
{
    const auto request = parseRequest(argc, argv);
    if (!request)
    {
        errors << "Usage: folderflow --version-save <root> <relative-file> (--new | --file-id <id>) [--metadata-only]\n"
               << "       folderflow --version-list <root> [--file-id <id> | --path <relative-file>]\n"
               << "       folderflow --version-show <root> <file-id> <version-number>\n"
               << "       folderflow --version-chunks <root>\n"
               << "       folderflow --version-restore <root> <file-id> <version-number> [--to <relative-file>]\n"
               << "       folderflow --version-cleanup <root> [--apply]\n"
               << "       folderflow --snapshot-create <root>\n"
               << "       folderflow --snapshot-list <root>\n"
               << "       folderflow --snapshot-show <root> <snapshot-id>\n"
               << "Use positive IDs with exactly 16 lowercase hexadecimal digits.\n";
        return 1;
    }
    try
    {
        return execute(*request, options, input, output, errors);
    }
    catch (const std::runtime_error& error)
    {
        errors << "Version store operation stopped: " << error.what() << '\n';
        return 2;
    }
}
}

#ifdef FOLDERFLOW_VERSION_TESTING
int runVersionCommandWithCollidingBuckets(int argc, const char* const argv[],
                                          std::ostream& output, std::ostream& errors)
{
    VersionOptions options;
    options.bucketFingerprint = [](std::uint64_t) -> std::uint64_t { return 0; };
    std::istream input(nullptr);
    return runVersionCommandWithOptions(argc, argv, options, input, output, errors);
}

int runVersionCommandWithRestoreHook(int argc, const char* const argv[],
                                     void (*beforePublish)(const fs::path&),
                                     std::ostream& output, std::ostream& errors)
{
    VersionOptions options;
    options.beforeRestorePublish = beforePublish;
    std::istream input(nullptr);
    return runVersionCommandWithOptions(argc, argv, options, input, output, errors);
}
#endif
#endif

int runVersionCommand(int argc, const char* const argv[],
                      std::istream& input, std::ostream& output, std::ostream& errors)
{
#ifdef _WIN32
    return runVersionCommandWithOptions(argc, argv, {}, input, output, errors);
#else
    (void)argc;
    (void)argv;
    (void)input;
    (void)output;
    errors << "Version metadata commands require Windows with local NTFS storage.\n";
    return 1;
#endif
}
}
