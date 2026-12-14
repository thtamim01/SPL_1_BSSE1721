#include "scanner.hpp"
#include "protected_paths.hpp"

#include <array>
#include <fstream>
#include <limits>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace folderflow
{
std::uintmax_t countBufferedBytes(const BinaryBlockReader& read, std::error_code& error)
{
    error.clear();
    std::array<char, 64 * 1024> buffer;
    std::uintmax_t totalBytes = 0;
    while (true)
    {
        const auto bytesRead = read(buffer.data(), buffer.size(), error);
        if (error)
            return 0;
        if (bytesRead == 0)
            return totalBytes;
        if (bytesRead > std::numeric_limits<std::uintmax_t>::max() - totalBytes)
        {
            error = std::make_error_code(std::errc::value_too_large);
            return 0;
        }

        totalBytes += bytesRead;
    }
}

namespace
{
std::uintmax_t measureFileSizeByReading(const fs::path& path, std::error_code& error)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        error = std::make_error_code(std::errc::io_error);
        return 0;
    }
    return countBufferedBytes([&](char* buffer, std::size_t size, std::error_code& readError)
    {
        if (file.eof())
            return std::size_t{0};
        file.read(buffer, static_cast<std::streamsize>(size));
        if (file.bad() || (file.fail() && !file.eof()))
            readError = std::make_error_code(std::errc::io_error);
        return static_cast<std::size_t>(file.gcount());
    }, error);
}

void mergeEntries(std::vector<FileMetadata>& entries, std::vector<FileMetadata>& buffer,
                  std::size_t begin, std::size_t middle, std::size_t end)
{
    std::size_t left = begin;
    std::size_t right = middle;
    std::size_t destination = begin;
    while (left < middle && right < end)
    {
        // Take the left entry on equal paths to keep their original order.
        if (entries[right].relativePath.generic_u8string() <
            entries[left].relativePath.generic_u8string())
        {
            buffer[destination] = std::move(entries[right]);
            ++right;
        }
        else
        {
            buffer[destination] = std::move(entries[left]);
            ++left;
        }
        ++destination;
    }

    while (left < middle)
    {
        buffer[destination] = std::move(entries[left]);
        ++left;
        ++destination;
    }
    while (right < end)
    {
        buffer[destination] = std::move(entries[right]);
        ++right;
        ++destination;
    }

    for (std::size_t index = begin; index < end; ++index)
        entries[index] = std::move(buffer[index]);
}

void mergeSortEntries(std::vector<FileMetadata>& entries, std::vector<FileMetadata>& buffer,
                      std::size_t begin, std::size_t end)
{
    if (end - begin < 2)
        return;

    const std::size_t middle = begin + (end - begin) / 2;
    mergeSortEntries(entries, buffer, begin, middle);
    mergeSortEntries(entries, buffer, middle, end);
    mergeEntries(entries, buffer, begin, middle, end);
}

bool isLinkOrReparsePoint(const fs::path& path, fs::file_status status,
                          std::error_code& error)
{
    error.clear();
    if (fs::is_symlink(status)) { return true; }
#ifdef _WIN32
    // Junctions and other reparse points can redirect Windows traversal.
    // Conservatively skip all reparse points, including cloud placeholders.
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
        return false;
    }
    return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    (void)path;
    return false;
#endif
}
}

FileScanner::FileScanner(FileSizeReader sizeReader) : sizeReader_(std::move(sizeReader))
{
    if (!sizeReader_)
        sizeReader_ = measureFileSizeByReading;
}

ScanResult FileScanner::scan(const fs::path& selectedRoot) const
{
    ScanResult result;
    auto report = [&](const fs::path& relative, const std::string& operation,
                      const std::string& message)
    {
        result.issues.push_back({relative, operation, message});
    };
    if (selectedRoot.empty())
    {
        report(".", "root", "No directory path was supplied.");
        return result;
    }

    std::error_code error;
    result.root = fs::absolute(selectedRoot, error).lexically_normal();
    if (error)
    {
        report(".", "root", error.message());
        return result;
    }
    if (result.root != result.root.root_path() && result.root.filename().empty())
    {
        result.root = result.root.parent_path();
    }
    if (hasProtectedComponent(result.root))
    {
        report(".", "root", "Internal Git, quarantine, undo and version directories are excluded.");
        return result;
    }
    const auto rootStatus = fs::symlink_status(result.root, error);
    if (error || !fs::exists(rootStatus))
    {
        report(".", "root", error ? error.message() : "Directory does not exist.");
        return result;
    }
    const bool rootIsLink = isLinkOrReparsePoint(result.root, rootStatus, error);
    if (error || rootIsLink || !fs::is_directory(rootStatus))
    {
        report(".", "root", error ? error.message() :
               "Select an ordinary directory; link/reparse roots are not scanned.");
        return result;
    }
    const bool protectedRoot = isProtectedLocation(result.root, error);
    if (error || protectedRoot)
    {
        report(".", "root", error ? "Cannot verify the selected directory: " + error.message() :
               "The selected directory resolves inside protected data.");
        return result;
    }
    result.rootValid = true;

    // Iterative depth-first traversal. The vector acts as a stack of folders.
    // Opening folders individually lets a denied child be reported while other
    // pending folders can still be scanned.
    std::vector<fs::path> pending{result.root};
    while (!pending.empty())
    {
        const auto directory = pending.back();
        pending.pop_back();
        fs::directory_iterator iterator(directory, fs::directory_options::none, error);
        const fs::directory_iterator end;
        if (error)
        {
            report(directory.lexically_relative(result.root), "open directory", error.message());
            continue;
        }

        auto visit = [&](const fs::path& path)
        {
            const auto relative = path.lexically_relative(result.root);
            if (isProtectedName(path.filename()))
            {
                ++result.excludedEntries;
                return;
            }
            const auto status = fs::symlink_status(path, error);
            if (error || !fs::exists(status))
            {
                report(relative, "read entry type", error ? error.message() : "Entry disappeared.");
                return;
            }
            const bool isLink = isLinkOrReparsePoint(path, status, error);
            if (error)
            {
                report(relative, "read link attributes", error.message());
                return;
            }

            FileMetadata record;
            record.relativePath = relative;
            if (isLink)
            {
                record.kind = EntryKind::SkippedLink;
                ++result.skippedLinks;
            }
            else if (fs::is_directory(status))
            {
                record.kind = EntryKind::Directory;
                ++result.folders;
                pending.push_back(path);
            }
            else if (fs::is_regular_file(status))
            {
                record.kind = EntryKind::RegularFile;
                record.extension = path.extension().u8string();
                ++result.files;
                error.clear();
                const auto bytes = sizeReader_(path, error);
                if (error)
                {
                    report(relative, "read file size", error.message());
                }
                else
                {
                    record.sizeBytes = bytes;
                    if (bytes > std::numeric_limits<std::uintmax_t>::max() - result.totalBytes)
                    {
                        report(relative, "sum file sizes", "Total byte count would overflow.");
                    }
                    else { result.totalBytes += bytes; }
                }
            }
            else
            {
                record.kind = EntryKind::SkippedOther;
                ++result.skippedOther;
            }
            if (record.kind == EntryKind::Directory || record.kind == EntryKind::RegularFile)
            {
                error.clear();
                const auto time = fs::last_write_time(path, error);
                if (error) { report(relative, "read modification time", error.message()); }
                else { record.modifiedTime = time; }
            }
            result.entries.push_back(std::move(record));
        };

        while (iterator != end)
        {
            visit(iterator->path());
            iterator.increment(error);
            if (error)
            {
                report(directory.lexically_relative(result.root), "advance directory", error.message());
                break;
            }
        }
    }

    // Filesystem iteration order is unspecified. Reuse one buffer for every merge.
    if (result.entries.size() > 1)
    {
        std::vector<FileMetadata> buffer(result.entries.size());
        mergeSortEntries(result.entries, buffer, 0, result.entries.size());
    }
    return result;
}
}
