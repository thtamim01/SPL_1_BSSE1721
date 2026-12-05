#include "organization.hpp"
#include "protected_paths.hpp"

#include <ostream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <fcntl.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <memory>
#include <new>
#include <set>
#include <sstream>
#include <string>
#endif

namespace folderflow
{
#ifdef _WIN32
namespace
{
namespace fs = std::filesystem;
constexpr char journalHeader[] = "FOLDERFLOW_MOVE_JOURNAL_V1";
constexpr char activeName[] = "moves.log";

enum class PathKind { missing, directory, file, unsafe };

PathKind pathKind(const fs::path& path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        const DWORD error = GetLastError();
        return (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
                   ? PathKind::missing : PathKind::unsafe;
    }
    if (attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE))
        return PathKind::unsafe;
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) ? PathKind::directory : PathKind::file;
}

bool ordinaryDirectory(const fs::path& path)
{
    for (auto directory = path; !directory.empty(); directory = directory.parent_path())
    {
        if (pathKind(directory) != PathKind::directory)
            return false;
        if (directory == directory.parent_path())
            break;
    }
    std::error_code error;
    return !isProtectedLocation(path, error) && !error;
}

std::wstring foldedName(const fs::path& path)
{
    auto name = path.native();
    for (auto& character : name)
        if (character >= L'A' && character <= L'Z')
            character += L'a' - L'A';
    return name;
}

bool isArchiveName(const std::wstring& name)
{
    if (name.size() < 11 || name.compare(0, 6, L"moves-") != 0 ||
        name.compare(name.size() - 4, 4, L".log") != 0)
        return false;
    for (std::size_t i = 6; i < name.size() - 4; ++i)
        if (name[i] < L'0' || name[i] > L'9')
            return false;
    return true;
}

struct JournalArea
{
    fs::path directory;
    fs::path active;
    bool exists = false;
};

bool inspectJournalArea(const fs::path& root, JournalArea& area, std::ostream& errors)
{
    area.directory = root / undoDirectoryName;
    std::error_code error;
    const fs::directory_iterator end;
    for (fs::directory_iterator it(root, error); !error && it != end; it.increment(error))
    {
        if (!isUndoDirectoryName(it->path().filename()))
            continue;
        if (area.exists || pathKind(it->path()) != PathKind::directory)
        {
            errors << "The undo directory is unsafe or ambiguous. It was kept.\n";
            return false;
        }
        area.exists = true;
        area.directory = it->path();
    }
    if (!error && !area.exists)
        return true;

    if (!error)
    {
        for (fs::directory_iterator it(area.directory, error); !error && it != end; it.increment(error))
        {
            const auto name = foldedName(it->path().filename());
            if (pathKind(it->path()) == PathKind::file)
            {
                if (isArchiveName(name))
                    continue;
                if (name == L"moves.log" && area.active.empty())
                {
                    area.active = it->path();
                    continue;
                }
            }
            errors << "Unexpected or unsafe entry in the undo directory. Its contents were kept.\n";
            return false;
        }
    }
    if (error)
        errors << "Cannot inspect the undo area. Its contents were kept.\n";
    return !error;
}

// Keep the exclusive handle from open through the last write or rename.
class JournalFile
{
public:
    JournalFile() = default;
    JournalFile(const JournalFile&) = delete;
    JournalFile& operator=(const JournalFile&) = delete;
    ~JournalFile() { if (stream_) std::fclose(stream_); }

    bool open(const fs::path& path, bool create)
    {
        const DWORD access = GENERIC_READ | GENERIC_WRITE | (create ? 0 : DELETE);
        const HANDLE handle = CreateFileW(path.c_str(), access, 0, nullptr,
                                          create ? CREATE_NEW : OPEN_EXISTING,
                                          FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            return false;

        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(handle, &info) || GetFileType(handle) != FILE_TYPE_DISK ||
            info.nNumberOfLinks != 1 ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        {
            CloseHandle(handle);
            return false;
        }
        const int descriptor = _open_osfhandle(reinterpret_cast<std::intptr_t>(handle),
                                              _O_RDWR | _O_BINARY);
        if (descriptor == -1)
        {
            CloseHandle(handle);
            return false;
        }
        stream_ = _fdopen(descriptor, "r+b");
        if (!stream_)
        {
            _close(descriptor);
            return false;
        }
        handle_ = handle;
        return true;
    }

    bool isOpen() const { return stream_ != nullptr; }
    std::FILE* input() const { return stream_; }
    bool seekEnd() { return _fseeki64(stream_, 0, SEEK_END) == 0; }

    bool append(const std::string& record)
    {
        return std::fwrite(record.data(), 1, record.size(), stream_) == record.size() &&
               std::fflush(stream_) == 0;
    }

    DWORD renameWithoutOverwrite(const fs::path& target)
    {
        const auto& name = target.native();
        if (name.size() > 32767)
            return ERROR_FILENAME_EXCED_RANGE;
        const auto nameBytes = name.size() * sizeof(wchar_t);
        const auto capacity = sizeof(FILE_RENAME_INFO) + nameBytes;
        auto bytes = std::make_unique<unsigned char[]>(capacity);
        auto* rename = new (bytes.get()) FILE_RENAME_INFO{};
        rename->ReplaceIfExists = FALSE;
        rename->FileNameLength = static_cast<DWORD>(nameBytes);
        std::memcpy(bytes.get() + offsetof(FILE_RENAME_INFO, FileName), name.c_str(),
                    nameBytes + sizeof(wchar_t));
        if (SetFileInformationByHandle(handle_, FileRenameInfo, rename, static_cast<DWORD>(capacity)))
            return ERROR_SUCCESS;
        return GetLastError();
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    std::FILE* stream_ = nullptr;
};

enum class LineStatus { record, end, invalid };

LineStatus readLine(std::FILE* input, std::string& line)
{
    line.clear();
    for (int ch = std::fgetc(input); ch != EOF; ch = std::fgetc(input))
    {
        if (ch == '\n')
            return LineStatus::record;
        line += static_cast<char>(ch);
    }
    return line.empty() && std::feof(input) && !std::ferror(input)
               ? LineStatus::end : LineStatus::invalid;
}

bool safeRelativePath(const fs::path& path)
{
    if (path.empty() || path.has_root_path() || hasProtectedComponent(path))
        return false;
    for (const auto& component : path)
        if (!isOrdinaryPathComponent(component))
            return false;
    return true;
}

bool safeMove(const OrganizationMove& move)
{
    const auto folder = move.destination.parent_path();
    return safeRelativePath(move.original) && safeRelativePath(move.destination) &&
           !folder.empty() && !folder.has_parent_path() &&
           move.original.filename() == move.destination.filename() &&
           CompareStringOrdinal(move.original.c_str(), -1, move.destination.c_str(), -1, TRUE) != CSTR_EQUAL;
}

bool readQuoted(std::istringstream& record, std::string& value)
{
    return (record >> std::ws).peek() == '"' && static_cast<bool>(record >> std::quoted(value));
}

struct UndoJournal
{
    std::vector<OrganizationMove> outstanding;
    std::vector<OrganizationMove> restored;
    std::vector<fs::path> failedOriginals;
    std::vector<fs::path> createdFolders;
    bool cleanupRecorded = false;
};

bool parseJournal(std::FILE* input, UndoJournal& journal)
{
    std::string line;
    if (readLine(input, line) != LineStatus::record || line != journalHeader)
        return false;

    std::set<std::wstring> movedOriginals;
    std::set<std::wstring> movedDestinations;
    std::set<std::wstring> createdNames;
    bool awaitingMoveForFolder = false;
    for (auto status = readLine(input, line); status != LineStatus::end; status = readLine(input, line))
    {
        if (status != LineStatus::record || journal.cleanupRecorded)
            return false;
        if (!awaitingMoveForFolder && line == "CLEANUP" && journal.outstanding.empty() &&
            !journal.createdFolders.empty())
        {
            journal.cleanupRecorded = true;
            continue;
        }
        if (!awaitingMoveForFolder && line == "UNDONE" && !journal.outstanding.empty())
        {
            journal.restored.push_back(std::move(journal.outstanding.back()));
            journal.outstanding.pop_back();
            continue;
        }
        if (!journal.restored.empty())
            return false;

        std::istringstream record(line);
        std::string tag, original, destination, outcome;
        if (!(record >> tag) || !readQuoted(record, original))
            return false;
        if (tag == "CREATED")
        {
            const auto folder = fs::u8path(original);
            if (awaitingMoveForFolder || !(record >> std::ws).eof() ||
                !safeRelativePath(folder) || folder.has_parent_path() ||
                !createdNames.insert(foldedName(folder)).second)
                return false;
            journal.createdFolders.push_back(folder);
            awaitingMoveForFolder = true;
            continue;
        }
        if (tag != "PENDING" || !readQuoted(record, destination) || !(record >> std::ws).eof() ||
            readLine(input, outcome) != LineStatus::record || (outcome != "MOVED" && outcome != "FAILED"))
            return false;
        OrganizationMove move{fs::u8path(original), fs::u8path(destination)};
        if (!safeMove(move) ||
            (awaitingMoveForFolder && move.destination.parent_path() != journal.createdFolders.back()))
            return false;
        awaitingMoveForFolder = false;
        if (outcome == "MOVED")
        {
            // The organizer records each source and destination at most once.
            if (!movedOriginals.insert(foldedName(move.original.make_preferred())).second ||
                !movedDestinations.insert(foldedName(move.destination.make_preferred())).second)
                return false;
            journal.outstanding.push_back(std::move(move));
        }
        else
            journal.failedOriginals.push_back(std::move(move.original));
    }
    return !awaitingMoveForFolder;
}

bool verifyFailedMoves(const fs::path& root, const UndoJournal& journal, std::ostream& errors)
{
    for (const auto& original : journal.failedOriginals)
    {
        const auto source = root / original;
        if (!ordinaryDirectory(source.parent_path()) || pathKind(source) != PathKind::file)
        {
            errors << "The source of a recorded failed move is missing or unsafe at "
                   << original.generic_u8string() << ". The journal was kept.\n";
            return false;
        }
    }
    return true;
}

bool verifyRestored(const fs::path& root, const UndoJournal& journal, std::ostream& errors)
{
    for (const auto& move : journal.restored)
    {
        const auto original = root / move.original;
        const auto destination = root / move.destination;
        const auto parent = destination.parent_path();
        if (!ordinaryDirectory(original.parent_path()) || pathKind(original) != PathKind::file ||
            (pathKind(parent) != PathKind::missing && !ordinaryDirectory(parent)) ||
            pathKind(destination) != PathKind::missing)
        {
            errors << "Recorded restore is ambiguous at " << move.original.generic_u8string()
                   << ". The journal was kept.\n";
            return false;
        }
    }
    return true;
}

bool restoreMoves(const fs::path& root, UndoJournal& journal, JournalFile& file,
                  std::ostream& output, std::ostream& errors)
{
    while (!journal.outstanding.empty())
    {
        const auto& move = journal.outstanding.back();
        const auto original = root / move.original;
        const auto destination = root / move.destination;
        if (!ordinaryDirectory(original.parent_path()) || !ordinaryDirectory(destination.parent_path()) ||
            pathKind(destination) != PathKind::file)
        {
            errors << "Undo blocked: the moved file or one of its folders is missing or unsafe. "
                   << "The journal was kept.\n";
            return false;
        }
        if (pathKind(original) != PathKind::missing || !MoveFileExW(destination.c_str(), original.c_str(), 0))
        {
            errors << "Undo blocked at " << move.original.generic_u8string()
                   << ": the original path is occupied or the move failed. The journal was kept.\n";
            return false;
        }
        if (!file.append("UNDONE\n"))
        {
            errors << "A file was restored but its journal update failed. Inspect the paths before retrying.\n";
            return false;
        }
        output << "RESTORED: " << move.destination.generic_u8string()
               << " -> " << move.original.generic_u8string() << '\n';
        journal.restored.push_back(std::move(journal.outstanding.back()));
        journal.outstanding.pop_back();
    }
    return true;
}

bool cleanCreatedFolders(const fs::path& root, const UndoJournal& journal, JournalFile& file,
                         std::ostream& output, std::ostream& errors)
{
    if (journal.createdFolders.empty() || journal.cleanupRecorded)
        return true;
    if (!file.append("CLEANUP\n"))
    {
        errors << "Cannot record cleanup. The folders and journal were kept.\n";
        return false;
    }
    for (const auto& folder : journal.createdFolders)
    {
        const auto candidate = root / folder;
        // RemoveDirectoryW only removes an empty directory. Never remove recursively.
        if (ordinaryDirectory(candidate) && RemoveDirectoryW(candidate.c_str()))
            output << "REMOVED EMPTY FOLDER: " << folder.generic_u8string() << '\n';
        else
            output << "KEPT FOLDER: " << folder.generic_u8string() << '\n';
    }
    return true;
}

bool archiveJournal(const fs::path& directory, JournalFile& file,
                    std::ostream& output, std::ostream& errors)
{
    for (std::uintmax_t number = 1; number != 0; ++number)
    {
        const auto target = directory / ("moves-" + std::to_string(number) + ".log");
        const auto kind = pathKind(target);
        if (kind == PathKind::file)
            continue;
        if (kind != PathKind::missing)
            break;
        const DWORD error = file.renameWithoutOverwrite(target);
        if (error == ERROR_SUCCESS)
        {
            output << "Archived completed journal: " << target.filename().generic_u8string() << '\n';
            return true;
        }
        if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS)
            break;
    }
    errors << "Could not archive the completed journal. It remains active; retry undo before organizing.\n";
    return false;
}

bool startJournal(const JournalArea& area, JournalFile& journal, std::ostream& errors)
{
    if (journal.isOpen())
        return true;
    std::error_code error;
    if ((!area.exists && !fs::create_directory(area.directory, error)) ||
        pathKind(area.directory) != PathKind::directory)
    {
        errors << "Cannot safely prepare the undo directory. Organization stopped.\n";
        return false;
    }
    if (!journal.open(area.directory / activeName, true))
    {
        errors << "Could not create an exclusive active journal. Organization stopped.\n";
        return false;
    }
    if (!journal.append(std::string(journalHeader) + '\n'))
    {
        errors << "Could not write the journal header. The journal was kept.\n";
        return false;
    }
    return true;
}
}
#endif

int organizeFiles(const std::filesystem::path& root,
                  const std::vector<OrganizationMove>& plannedMoves,
                  std::ostream& output, std::ostream& errors)
{
#ifdef _WIN32
    if (!ordinaryDirectory(root))
    {
        errors << "Select an accessible folder outside protected data, with no linked parents.\n";
        return 1;
    }
    JournalArea area;
    if (!inspectJournalArea(root, area, errors))
        return 2;
    if (!area.active.empty())
    {
        errors << "Organization blocked by an active undo journal. Run undo or inspect the journal first.\n";
        return 2;
    }

    JournalFile journal;
    std::size_t movedCount = 0;
    bool failed = false;
    for (const auto& move : plannedMoves)
    {
        const auto source = root / move.original;
        const auto target = root / move.destination;
        const auto folder = target.parent_path();
        const auto folderKind = pathKind(folder);
        if (!safeMove(move) || !ordinaryDirectory(source.parent_path()) ||
            pathKind(source) != PathKind::file ||
            (folderKind != PathKind::missing && !ordinaryDirectory(folder)))
        {
            output << "SKIP: unsafe move to " << move.destination.generic_u8string() << '\n';
            continue;
        }
        if (pathKind(target) != PathKind::missing)
        {
            output << "SKIP: destination already exists or is inaccessible "
                   << move.destination.generic_u8string() << '\n';
            continue;
        }
        if (!startJournal(area, journal, errors))
            return 2;

        if (folderKind == PathKind::missing)
        {
            std::error_code error;
            if (fs::create_directory(folder, error))
            {
                std::ostringstream record;
                record << "CREATED " << std::quoted(move.destination.parent_path().generic_u8string()) << '\n';
                if (!journal.append(record.str()))
                {
                    errors << "Cannot record the new folder. The journal was kept.\n";
                    return 2;
                }
            }
            if (error || !ordinaryDirectory(folder))
            {
                errors << "Could not use destination folder " << move.destination.generic_u8string() << '\n';
                failed = true;
                continue;
            }
        }
        std::ostringstream record;
        record << "PENDING " << std::quoted(move.original.generic_u8string())
               << ' ' << std::quoted(move.destination.generic_u8string()) << '\n';
        if (!journal.append(record.str()))
        {
            errors << "Could not record the pending move. The file was kept at its original path.\n";
            return 2;
        }
        const bool moved = MoveFileExW(source.c_str(), target.c_str(), 0) != 0;
        const DWORD moveError = moved ? ERROR_SUCCESS : GetLastError();
        if (!journal.append(moved ? "MOVED\n" : "FAILED\n"))
        {
            errors << "Could not record the move result. The journal was kept; inspect the paths.\n";
            return 2;
        }
        if (moved)
        {
            ++movedCount;
            output << "MOVED: " << move.original.generic_u8string()
                   << " -> " << move.destination.generic_u8string() << '\n';
        }
        else
        {
            failed = true;
            errors << "Move failed for " << move.original.generic_u8string()
                   << " (Windows error " << moveError << ").\n";
        }
    }
    output << "Organization moved " << movedCount << " file(s).\n";
    if (journal.isOpen())
        output << "An active recovery journal is available. Run undo before organizing again.\n";
    return failed ? 2 : 0;
#else
    (void)root;
    (void)plannedMoves;
    (void)output;
    errors << "--organize is currently supported on Windows only.\n";
    return 1;
#endif
}

int undoOrganization(const std::filesystem::path& selected, std::ostream& output,
                     std::ostream& errors)
{
#ifdef _WIN32
    std::error_code error;
    auto root = fs::absolute(selected, error).lexically_normal();
    if (root != root.root_path() && root.filename().empty())
        root = root.parent_path();
    if (selected.empty() || error || !ordinaryDirectory(root))
    {
        errors << "Select an accessible folder outside protected data, with no linked parents.\n";
        return 1;
    }
    JournalArea area;
    if (!inspectJournalArea(root, area, errors))
        return 2;
    if (area.active.empty())
    {
        output << "Nothing to undo. There is no active journal.\n";
        return 0;
    }

    JournalFile file;
    if (!file.open(area.active, false))
    {
        errors << "Cannot open the active journal safely. It may be in use or inaccessible; it was kept.\n";
        return 2;
    }
    UndoJournal journal;
    bool valid = false;
    try
    {
        valid = parseJournal(file.input(), journal);
    }
    catch (const fs::filesystem_error&)
    {
        // Invalid path encoding is a malformed record.
    }
    if (!valid || !file.seekEnd())
    {
        errors << "The active journal is malformed, incomplete or unreadable. It was kept.\n";
        return 2;
    }
    if (!verifyFailedMoves(root, journal, errors) ||
        !verifyRestored(root, journal, errors) ||
        !restoreMoves(root, journal, file, output, errors) ||
        !verifyRestored(root, journal, errors) ||
        !cleanCreatedFolders(root, journal, file, output, errors) ||
        !archiveJournal(area.directory, file, output, errors))
        return 2;
    output << "Undo complete. No outstanding moves remain.\n";
    return 0;
#else
    (void)selected;
    (void)output;
    errors << "--undo is currently supported on Windows only.\n";
    return 1;
#endif
}
}
