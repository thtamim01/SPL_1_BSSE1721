#pragma once

#include <iosfwd>

namespace folderflow
{
int runVersionCommand(int argc, const char* const argv[],
                      std::ostream& output, std::ostream& errors);
#if defined(_WIN32) && defined(FOLDERFLOW_VERSION_TESTING)
int runVersionCommandWithCollidingBuckets(int argc, const char* const argv[],
                                          std::ostream& output, std::ostream& errors);
#endif
}
