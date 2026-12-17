#pragma once

#include <filesystem>
#include <system_error>

namespace folderflow
{
inline constexpr char undoDirectoryName[] = ".folderflow-undo";
inline constexpr char versionDirectoryName[] = ".folderflow-versions";
inline constexpr char restoreTemporaryPrefix[] = "._folderflow_restore_";
bool isUndoDirectoryName(const std::filesystem::path& name);
bool isVersionDirectoryName(const std::filesystem::path& name);
bool isRestoreTemporaryName(const std::filesystem::path& name);
bool isProtectedName(const std::filesystem::path& name);
bool hasProtectedComponent(const std::filesystem::path& path);
bool isOrdinaryPathComponent(const std::filesystem::path& component);
// The caller must refuse the path if its existing location cannot be resolved.
bool isProtectedLocation(const std::filesystem::path& path, std::error_code& error);
}
