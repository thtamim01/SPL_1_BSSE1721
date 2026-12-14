#pragma once

#include <iosfwd>

namespace folderflow
{
int runVersionCommand(int argc, const char* const argv[],
                      std::ostream& output, std::ostream& errors);
}
