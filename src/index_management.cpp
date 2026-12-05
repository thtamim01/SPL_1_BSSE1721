#include "index_management.hpp"

#include "file_index.hpp"
#include "scanner.hpp"

#include <istream>
#include <memory>
#include <optional>
#include <ostream>
#include <random>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace folderflow
{
namespace
{
bool safeComponent(const fs::path& component)
{
    const auto& name = component.native();
    if (name.empty() || component == "." || component == ".." ||
        name.find(fs::path::value_type{}) != fs::path::string_type::npos)
        return false;
#ifdef _WIN32
    if (name.back() == L'.' || name.back() == L' ' ||
        name.find_first_of(L"<>:\"/\\|?*") != std::wstring::npos)
        return false;
    for (const auto character : name)
        if (character < 32)
            return false;

    // Windows reserves device names even when followed by an extension.
    auto stem = name.substr(0, name.find(L'.'));
    while (!stem.empty() && stem.back() == L' ')
        stem.pop_back();
    for (auto& character : stem)
        if (character >= L'a' && character <= L'z')
            character -= L'a' - L'A';
    if (stem == L"CON" || stem == L"PRN" || stem == L"AUX" || stem == L"NUL" ||
        stem == L"CONIN$" || stem == L"CONOUT$")
        return false;
    if (stem.size() == 4 && (stem.compare(0, 3, L"COM") == 0 || stem.compare(0, 3, L"LPT") == 0))
        return std::wstring(L"123456789\u00b9\u00b2\u00b3").find(stem.back()) == std::wstring::npos;
#endif
    return true;
}

bool isPlainPath(const fs::path& path, bool directory)
{
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (error || (directory ? !fs::is_directory(status) : !fs::is_regular_file(status)))
        return false;
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    return true;
#endif
}

bool resolvePlainDirectory(fs::path supplied, fs::path& resolved)
{
    if (supplied.empty() || (supplied.has_root_path() && !supplied.is_absolute()))
        return false;
#ifdef _WIN32
    supplied.make_preferred();
    if (supplied.native().compare(0, 4, L"\\\\?\\") == 0 ||
        supplied.native().compare(0, 4, L"\\\\.\\") == 0)
        return false;
#endif
    std::error_code error;
    const fs::path absolute = supplied.is_absolute() ? supplied : fs::current_path(error) / supplied;
    if (error)
        return false;

    resolved = absolute.root_path();
    if (!isPlainPath(resolved, true))
        return false;
    for (const auto& component : absolute.relative_path())
    {
        if (component.empty() || component == ".")
            continue;
        if (component == "..")
        {
            if (resolved != resolved.root_path())
                resolved = resolved.parent_path();
            continue;
        }
        if (!safeComponent(component))
            return false;
        resolved /= component;
        if (!isPlainPath(resolved, true))
            return false;
    }
    return true;
}

#ifdef _WIN32
std::wstring localVolumePath(const fs::path& directory)
{
    const HANDLE opened = CreateFileW(directory.c_str(), FILE_READ_ATTRIBUTES,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (opened == INVALID_HANDLE_VALUE)
        return {};
    const std::unique_ptr<void, decltype(&CloseHandle)> handle(opened, CloseHandle);
    constexpr DWORD flags = FILE_NAME_NORMALIZED | VOLUME_NAME_GUID;
    const DWORD capacity = GetFinalPathNameByHandleW(handle.get(), nullptr, 0, flags);
    if (capacity == 0)
        return {};

    std::wstring result(capacity, L'\0');
    const DWORD length = GetFinalPathNameByHandleW(handle.get(), result.data(), capacity, flags);
    if (length == 0 || length >= capacity)
        return {};
    result.resize(length);
    return result;
}
#endif

bool outsideFolder(const fs::path& parent, const fs::path& source)
{
#ifdef _WIN32
    // Use final paths on the physical volume so case and short-name aliases agree.
    const auto sourceName = localVolumePath(source);
    const auto parentName = localVolumePath(parent);
    if (sourceName.empty() || parentName.empty())
        return false;
    if (parentName.size() < sourceName.size())
        return true;
    const auto prefixLength = static_cast<int>(sourceName.size());
    const int prefix = CompareStringOrdinal(parentName.data(), prefixLength,
                                            sourceName.data(), prefixLength, TRUE);
    if (prefix == 0)
        return false;
    return prefix != CSTR_EQUAL || (parentName.size() > sourceName.size() &&
           sourceName.back() != L'\\' && parentName[sourceName.size()] != L'\\');
#else
    auto directory = parent;
    while (true)
    {
        std::error_code error;
        if (fs::equivalent(directory, source, error) || error)
            return false;
        const auto next = directory.parent_path();
        if (next == directory)
            return true;
        directory = next;
    }
#endif
}

bool destinationIsFree(const fs::path& destination)
{
    std::error_code error;
    const auto status = fs::symlink_status(destination, error);
    return status.type() == fs::file_type::not_found &&
           (!error || error == std::errc::no_such_file_or_directory);
}

struct IndexStamp
{
    std::uintmax_t bytes;
    fs::file_time_type modified;
};

std::optional<IndexStamp> validatedIndexStamp(const fs::path& path)
{
    FileIndex saved;
    if (!isPlainPath(path, false) || !saved.loadFromFile(path))
        return {};
    std::error_code error;
    const auto bytes = fs::file_size(path, error);
    if (error)
        return {};
    const auto modified = fs::last_write_time(path, error);
    if (error)
        return {};
    return IndexStamp{bytes, modified};
}

int scanIntoIndex(const fs::path& root, FileIndex& index, std::ostream& errors)
{
    const auto scan = FileScanner{}.scan(root);
    if (!scan.rootValid)
    {
        errors << "Invalid folder path.\n";
        return 1;
    }
    if (!scan.complete())
    {
        errors << "Scan incomplete. Index operation stopped.\n";
        return 2;
    }
    for (const auto& entry : scan.entries)
        if (entry.kind == EntryKind::RegularFile && !index.add(entry))
        {
            errors << "Could not index path: " << entry.relativePath.generic_u8string() << '\n';
            return 2;
        }
    return 0;
}

struct TemporaryIndex
{
    const fs::path& path;
    ~TemporaryIndex()
    {
        std::error_code ignored;
        fs::remove(path, ignored);
    }
};

bool publishIndex(const fs::path& temporary, const fs::path& destination, bool refresh,
                  std::error_code& error)
{
#ifdef _WIN32
    const DWORD flags = refresh ? MOVEFILE_REPLACE_EXISTING : 0;
    if (!MoveFileExW(temporary.c_str(), destination.c_str(), flags))
        error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
#else
    if (refresh)
        fs::rename(temporary, destination, error);
    else
        fs::create_hard_link(temporary, destination, error);
#endif
    return !error;
}
}

int writeSavedIndex(const fs::path& folder, const fs::path& indexPath, bool refresh,
                    std::istream& input, std::ostream& output, std::ostream& errors)
{
    fs::path source;
    if (!resolvePlainDirectory(folder, source))
    {
        errors << "Select an existing folder with no linked path components.\n";
        return 1;
    }

    fs::path parent;
    const auto name = indexPath.filename();
    const auto suppliedParent = indexPath.has_parent_path() ? indexPath.parent_path() : fs::path(".");
    if (!safeComponent(name) || (indexPath.has_root_path() && !indexPath.is_absolute()) ||
        !resolvePlainDirectory(suppliedParent, parent))
    {
        errors << "Choose a valid index filename with an existing, unlinked parent directory.\n";
        return 1;
    }
    if (!outsideFolder(parent, source))
    {
        errors << "Choose a path outside the scanned folder on a verifiable volume.\n";
        return 1;
    }
    const auto destination = parent / name;

    std::optional<IndexStamp> original;
    if (refresh)
    {
        original = validatedIndexStamp(destination);
        if (!original)
        {
            errors << "Refresh requires an existing, valid FolderFlow V1 index at an ordinary file path.\n";
            return 1;
        }
        output << "Index to replace: " << destination.generic_u8string() << '\n'
               << "Source folder: " << source.generic_u8string() << '\n'
               << "Type YES to refresh, or press Enter to cancel: " << std::flush;
        std::string answer;
        const bool readAnswer = static_cast<bool>(std::getline(input, answer));
        if (!answer.empty() && answer.back() == '\r')
            answer.pop_back();
        if (!readAnswer || answer != "YES")
        {
            output << "Cancelled.\n";
            return 0;
        }
    }
    else if (!destinationIsFree(destination))
    {
        errors << "Index destination is occupied or inaccessible. Choose a new path or use --refresh-index.\n";
        return 1;
    }

    FileIndex index;
    const int status = scanIntoIndex(source, index, errors);
    if (status != 0)
        return status;

    // Recheck the parent before creating anything, then again before publishing.
    fs::path checkedParent;
    if (!resolvePlainDirectory(parent, checkedParent) || !outsideFolder(checkedParent, source))
    {
        errors << "Index parent became unsafe or inaccessible.\n";
        return 1;
    }
    std::random_device random;
    const auto temporary = parent / (".folderflow-index-" + std::to_string(random()) +
                                     "-" + std::to_string(random()) + ".tmp");
    if (!index.saveToFile(temporary))
    {
        errors << "Could not write the temporary index.\n";
        return 1;
    }
    const TemporaryIndex cleanup{temporary};
    FileIndex verified;
    if (!isPlainPath(temporary, false) || !verified.loadFromFile(temporary) || verified.size() != index.size())
    {
        errors << "Could not validate the temporary index.\n";
        return 1;
    }
    if (!resolvePlainDirectory(parent, checkedParent) || !outsideFolder(checkedParent, source))
    {
        errors << "Index parent became unsafe or inaccessible.\n";
        return 1;
    }
    if (original)
    {
        const auto current = validatedIndexStamp(destination);
        if (!current || current->bytes != original->bytes || current->modified != original->modified)
        {
            errors << "The saved index changed or became inaccessible. Refresh cancelled.\n";
            return 1;
        }
    }

    std::error_code error;
    if (!publishIndex(temporary, destination, refresh, error))
    {
        errors << "Could not publish the index: " << error.message() << '\n';
        return 1;
    }
    output << (refresh ? "Refreshed " : "Saved ") << index.size() << " file(s).\n"
           << "Index path: " << destination.generic_u8string() << '\n';
    return 0;
}

int compareSavedIndex(const fs::path& folder, const fs::path& indexPath,
                      std::ostream& output, std::ostream& errors)
{
    FileIndex saved;
    if (!saved.loadFromFile(indexPath))
    {
        errors << "Could not load the index.\n";
        return 1;
    }
    FileIndex current;
    const int status = scanIntoIndex(folder, current, errors);
    if (status != 0)
        return status;

    std::size_t changed = 0;
    std::size_t missing = 0;
    std::size_t unchanged = 0;
    std::size_t added = 0;
    for (const auto& record : saved.allFiles())
    {
        const auto* now = current.findByPath(record.relativePath);
        if (!now)
        {
            output << "[MISSING] " << record.relativePath.generic_u8string() << '\n';
            ++missing;
        }
        else if (record.sizeBytes != now->sizeBytes || record.modifiedTime != now->modifiedTime)
        {
            output << "[CHANGED] " << record.relativePath.generic_u8string() << '\n';
            ++changed;
        }
        else
            ++unchanged;
    }
    for (const auto& record : current.allFiles())
        if (!saved.findByPath(record.relativePath))
        {
            output << "[ADDED] " << record.relativePath.generic_u8string() << '\n';
            ++added;
        }
    output << "Changed: " << changed << ", Missing: " << missing
           << ", Added: " << added << ", Unchanged: " << unchanged << '\n';
    return 0;
}
}
