#include "protected_paths.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <memory>
#endif

namespace folderflow
{
namespace fs = std::filesystem;
namespace
{
fs::path::value_type foldNameCharacter(fs::path::value_type character)
{
#ifdef _WIN32
    if (character >= L'A' && character <= L'Z')
        character += L'a' - L'A';
#endif
    return character;
}

bool matchesName(const fs::path& name, const char* spelling)
{
#ifdef _WIN32
    const auto& native = name.native();
    for (const auto character : native)
    {
        if (*spelling == '\0' || foldNameCharacter(character) != *spelling)
            return false;
        ++spelling;
    }
    return *spelling == '\0';
#else
    return name == spelling;
#endif
}
}

bool isUndoDirectoryName(const fs::path& name)
{
    return matchesName(name, undoDirectoryName);
}

bool isVersionDirectoryName(const fs::path& name)
{
    return matchesName(name, versionDirectoryName);
}

bool isRestoreTemporaryName(const fs::path& name)
{
    constexpr std::size_t prefixLength = sizeof(restoreTemporaryPrefix) - 1;
    constexpr char suffix[] = ".tmp";
    const auto& spelling = name.native();
    if (spelling.size() != prefixLength + 32 + sizeof(suffix) - 1)
        return false;
    for (std::size_t i = 0; i < prefixLength; ++i)
        if (foldNameCharacter(spelling[i]) != restoreTemporaryPrefix[i])
            return false;
    for (std::size_t i = prefixLength; i < prefixLength + 32; ++i)
    {
        const auto digit = foldNameCharacter(spelling[i]);
        if (!(digit >= '0' && digit <= '9') && !(digit >= 'a' && digit <= 'f'))
            return false;
    }
    for (std::size_t i = 0; i < sizeof(suffix) - 1; ++i)
        if (foldNameCharacter(spelling[prefixLength + 32 + i]) != suffix[i])
            return false;
    return true;
}

bool isProtectedName(const fs::path& name)
{
    return isUndoDirectoryName(name) || isVersionDirectoryName(name) || matchesName(name, ".git") ||
           matchesName(name, ".folderflow-quarantine") || isRestoreTemporaryName(name);
}

bool hasProtectedComponent(const fs::path& path)
{
    for (const auto& component : path)
        if (isProtectedName(component))
            return true;
    return false;
}

bool isOrdinaryPathComponent(const fs::path& component)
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

bool isProtectedLocation(const fs::path& path, std::error_code& error)
{
    error.clear();
    if (hasProtectedComponent(path))
        return true;
#ifdef _WIN32
    const HANDLE opened = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (opened == INVALID_HANDLE_VALUE)
    {
        error = {static_cast<int>(GetLastError()), std::system_category()};
        return false;
    }
    const std::unique_ptr<void, decltype(&CloseHandle)> handle(opened, CloseHandle);
    constexpr DWORD flags = FILE_NAME_NORMALIZED | VOLUME_NAME_DOS;
    const DWORD capacity = GetFinalPathNameByHandleW(handle.get(), nullptr, 0, flags);
    if (!capacity)
    {
        error = {static_cast<int>(GetLastError()), std::system_category()};
        return false;
    }
    std::wstring resolved(capacity, L'\0');
    const DWORD length = GetFinalPathNameByHandleW(handle.get(), resolved.data(), capacity, flags);
    if (!length || length >= capacity)
    {
        error = !length ? std::error_code(static_cast<int>(GetLastError()), std::system_category())
                        : std::make_error_code(std::errc::filename_too_long);
        return false;
    }
    resolved.resize(length);
    return hasProtectedComponent(fs::path(resolved));
#else
    const auto resolved = fs::canonical(path, error);
    return !error && hasProtectedComponent(resolved);
#endif
}
}
