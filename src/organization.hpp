#pragma once

#include <filesystem>
#include <iosfwd>
#include <vector>

namespace folderflow
{
struct OrganizationMove
{
    std::filesystem::path original;
    std::filesystem::path destination;
};

int organizeFiles(const std::filesystem::path& root,
                  const std::vector<OrganizationMove>& plannedMoves,
                  std::ostream& output, std::ostream& errors);
int undoOrganization(const std::filesystem::path& selected, std::ostream& output,
                     std::ostream& errors);
}
