#pragma once

#include <filesystem>
#include <iosfwd>

namespace folderflow
{
int writeSavedIndex(const std::filesystem::path& folder, const std::filesystem::path& indexPath,
                    bool refresh, std::istream& input, std::ostream& output, std::ostream& errors);
int compareSavedIndex(const std::filesystem::path& folder, const std::filesystem::path& indexPath,
                      std::ostream& output, std::ostream& errors);
}
