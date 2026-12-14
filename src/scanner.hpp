#pragma once

#include "file_metadata.hpp"

#include <cstddef>
#include <functional>
#include <system_error>

namespace folderflow
{
// Tests can supply a reader to reproduce a size failure without changing
// production source or racing the operating system.
using FileSizeReader = std::function<std::uintmax_t(const fs::path&, std::error_code&)>;

// A block reader returns the bytes read, or zero at EOF. It reports failures in error.
using BinaryBlockReader = std::function<std::size_t(char*, std::size_t, std::error_code&)>;
std::uintmax_t countBufferedBytes(const BinaryBlockReader& read, std::error_code& error);

class FileScanner
{
public:
    explicit FileScanner(FileSizeReader sizeReader = {});
    ScanResult scan(const fs::path& selectedRoot) const;

private:
    FileSizeReader sizeReader_;
};
}
