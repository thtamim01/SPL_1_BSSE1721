#pragma once

#include <iosfwd>
#if defined(_WIN32) && defined(FOLDERFLOW_VERSION_TESTING)
#include <filesystem>
#endif

namespace folderflow
{
int runVersionCommand(int argc, const char* const argv[],
                      std::istream& input, std::ostream& output, std::ostream& errors);
#if defined(_WIN32) && defined(FOLDERFLOW_VERSION_TESTING)
int runVersionCommandWithCollidingBuckets(int argc, const char* const argv[],
                                          std::ostream& output, std::ostream& errors);
int runVersionCommandWithRestoreHook(int argc, const char* const argv[],
                                     void (*beforePublish)(const std::filesystem::path&),
                                     std::ostream& output, std::ostream& errors);
#endif
}
